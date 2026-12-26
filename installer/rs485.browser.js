import assert from "node:assert/strict";

export async function checkRs485(page, origin) {
  await page.addInitScript(() => {
    window.commands = [];
    window.saved = 4;
    window.active = 4;
    window.port = {
      async open({ baudRate }) {
        if (baudRate !== 115200) throw new Error("Wrong USB speed");
        this.readable = new ReadableStream({ start(c) { window.rx = c; } });
        this.writable = new WritableStream({
          write(bytes) {
            const line = new TextDecoder().decode(bytes);
            if (!line.startsWith("\x18\nTPRGBW-RS485 ") || !line.endsWith("\n")) throw new Error("Framing");
            const command = line.slice(2).trim();
            commands.push(command);
            const tagged = command.match(/^TPRGBW-RS485 (\d{8}) (GET|SET (\d+))!$/);
            let result;
            if (tagged && !window.legacy) {
              const [, id, op, address] = tagged;
              // Neither a stale console reply nor a previous transaction can confirm this request.
              const old = id === "12345678" ? "87654321" : "12345678";
              const stale = "TPRGBW-RS485 SAVED 8\r\nTPRGBW-RS485 " + old + " STATUS 8 8 RUNNING 19200 3 2 0 0 1\r\n";
              rx.enqueue(new TextEncoder().encode(stale));
              if (op !== "GET" && window.failed) {
                result = id + " ERROR STORAGE";
              } else {
                if (address) saved = Number(address);
                const state = window.stateOverride || (active ? "RUNNING" : "OFF");
                const rate = active ? 19200 : 0;
                result = id + " STATUS " + [saved, active, state, rate, 1002, 1001, 5, 1, 2].join(" ");
              }
            } else if (tagged) {
              result = "ERROR ADDRESS";
            } else {
              if (command.includes(" SET ") && !window.ignoreSave) saved = Number(command.split(" ").at(-1));
              result = "SAVED " + (command.includes(" SET ") ? command.split(" ").at(-1) : saved);
            }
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
  const read = page.locator("#read-address");
  const address = page.locator("#address");
  const field = id => page.locator("#" + id).textContent();
  const status = text => page.locator("#rs485 [role=status]").filter({ hasText: text }).waitFor();
  assert.ok(await save.isDisabled());
  await read.click();
  await status("saved address is active");
  assert.equal(await address.inputValue(), "4");
  assert.equal(await field("active-address"), "4");
  assert.equal(await field("bus-state"), "Running");
  await page.locator("#bus-details summary").click();
  assert.deepEqual(await page.locator("#bus-details dd").allTextContents(), ["19200", "1002", "1001", "5", "1", "2"]);
  for (const width of [1366, 800, 390, 320]) {
    await page.setViewportSize({ width, height: width === 800 ? 480 : 900 });
    assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth + 1));
  }
  for (const invalid of ["0", "005", "1.5", "-1", "248", "1234", "   "]) {
    await address.fill(invalid);
    assert.ok(await save.isDisabled());
  }
  await address.fill("8");
  await save.click();
  await status("Change pending");
  assert.equal(await field("saved-address"), "8");
  assert.equal(await field("active-address"), "4");
  await page.evaluate(() => { window.active = 8; });
  await read.click();
  await status("saved address is active");
  assert.equal(await field("active-address"), "8");
  await address.fill("4");
  await save.click();
  await status("Change pending");
  assert.equal(await field("saved-address"), "4");
  await page.evaluate(() => { window.active = 0; window.stateOverride = "UART"; });
  await read.click();
  await status("failed to start");
  assert.equal(await field("bus-state"), "UART error");
  await page.evaluate(() => { window.stateOverride = ""; window.active = 4; });
  await page.locator("#disable-bus").check();
  assert.ok(await address.isDisabled());
  await save.click();
  await status("Change pending");
  assert.equal(await field("saved-address"), "Off");
  assert.equal(await field("active-address"), "4");
  await page.evaluate(() => { window.active = 0; });
  await read.click();
  await status("RS-485 is disabled");
  await page.evaluate(() => { window.failed = true; });
  await page.locator("#disable-bus").uncheck();
  await address.fill("8");
  await save.click();
  await status("Change unconfirmed");
  assert.ok(await page.locator("#bus-record").isHidden());
  assert.ok(await page.evaluate(() => window.released));
  assert.ok(await page.evaluate(() => commands.every(c => /^TPRGBW-RS485 \d{8} (GET|SET \d+)!$/.test(c))));
  await page.evaluate(() => { window.legacy = true; window.saved = 7; });
  await read.click();
  await status("Firmware 0.1.4");
  assert.equal(await field("saved-address"), "7");
  assert.equal(await field("active-address"), "Unknown");
  assert.ok(await page.locator("#bus-details").isHidden());
  await address.fill("23");
  await save.click();
  await status("then restart");
  assert.deepEqual(await page.evaluate(() => commands.slice(-2)), ["TPRGBW-RS485 SET 23", "TPRGBW-RS485 GET"]);
  await page.evaluate(() => { window.ignoreSave = true; });
  await address.fill("9");
  await save.click();
  await status("Change unconfirmed");
  assert.ok(await page.evaluate(() => window.released));
}
