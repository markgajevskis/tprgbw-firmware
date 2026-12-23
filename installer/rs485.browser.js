import assert from "node:assert/strict";

export async function checkRs485(page, origin) {
  await page.addInitScript(() => {
    window.commands = [];
    window.port = {
      async open({ baudRate }) {
        if (baudRate !== 115200) throw new Error("Wrong USB speed");
        this.readable = new ReadableStream({ start(c) { window.rx = c; } });
        this.writable = new WritableStream({
          write(bytes) {
            const command = new TextDecoder().decode(bytes).trim();
            commands.push(command);
            const address = command.endsWith("GET") ? "7" : command.split(" ").at(-1);
            const result = window.failed ? "ERROR STORAGE" : "SAVED " + address;
            const data = new TextEncoder().encode("I (1) board: boot\r\nI (2) rail_usb: TPRGBW-RS485 " + result + "\r\n");
            rx.enqueue(data.slice(0, -4));
            rx.enqueue(data.slice(-4));
          },
        });
      },
      async close() {
        window.released = !this.readable.locked && !this.writable.locked;
      },
    };
  });
  await page.goto(origin + "rs485.html");
  const save = page.locator("#save-address");
  const address = page.locator("#address");
  assert.ok(await save.isDisabled());
  await page.locator("#read-address").click();
  await page.getByText("Address 7 saved.").waitFor();
  assert.equal(await address.inputValue(), "7");
  for (const invalid of ["0", "005", "1.5", "-1", "248", "   "]) {
    await address.fill(invalid);
    assert.ok(await save.isDisabled());
  }
  await address.fill("23");
  await save.click();
  await page.getByText(/Address 23 saved.*restart/).waitFor();
  await page.locator("#disable-bus").check();
  assert.ok(await address.isDisabled());
  await save.click();
  await page.getByText(/RS-485 disabled.*restart/).waitFor();
  assert.deepEqual(await page.evaluate(() => commands),
    ["TPRGBW-RS485 GET", "TPRGBW-RS485 SET 23", "TPRGBW-RS485 SET 0"]);
  await page.evaluate(() => { window.failed = true; });
  await save.click();
  await page.getByText(/Change unconfirmed/).waitFor();
  assert.ok(await page.evaluate(() => window.released));
}
