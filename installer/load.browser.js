import assert from "node:assert/strict";

export async function checkLoad(page, origin) {
  await page.addInitScript(() => {
    window.commands = [];
    let ma = 0, aux = 2000, polls = 0, limit = "ON";
    window.port = {
      async open({ baudRate }) {
        if (baudRate !== 115200) throw new Error("Wrong USB speed");
        window.released = false;
        this.readable = new ReadableStream({ start(c) { window.rx = c; } });
        this.writable = new WritableStream({
          write(bytes) {
            const command = new TextDecoder().decode(bytes).trim();
            const [prefix, id, op, ...args] = command.split(" ");
            if (prefix !== "TPRGBW-POWER" || !/^\d{8}$/.test(id)) throw new Error("Command");
            commands.push([id, [op, ...args].join(" ")]);
            if (window.legacy) {
              rx.enqueue(new TextEncoder().encode("I (10) board: boot\n"));
              rx.close();
              return;
            }
            let result = window.error || "OK", remaining = 0;
            if (!window.error) {
              if (op === "START") { polls = 0; result = "RUN"; remaining = 8000; }
              if (op === "POLL") {
                if (window.drop) { rx.close(); return; }
                if (window.hang) return;
                result = ++polls >= 2 ? "DONE" : "RUN";
                remaining = polls < 2 ? 7500 : 0;
              }
              if (op === "SAVE") [ma, aux] = args.map(Number);
              if (op === "AUX") aux = Number(args[0]);
              if (op === "RESET") ma = 0;
              if (op === "LIMIT" && !window.ignoreLimit) limit = args[0];
            }
            const wrong = id === "99999999" ? "99999998" : "99999999";
            const state = window.blocked ? "BLOCKED" : ma ? "ACTIVE" : "DEFAULT";
            const setting = window.older ? "" : " " + (window.blocked && limit === "OFF" ? "HELD" : limit);
            const response = `I (3) rail_usb: ${prefix} ${wrong} ${op} OK ACTIVE 2600 3000 12000 0\n` +
              `I (4) rail_usb: ${prefix} ${id} ${op} ${result} ${state} ${ma} ${aux} 12001 ${remaining}${setting}\r\n`;
            const data = new TextEncoder().encode(response);
            rx.enqueue(data.slice(0, -6));
            rx.enqueue(data.slice(-6));
          },
        });
      },
      async close() { window.released = !this.readable.locked && !this.writable.locked; },
    };
  });
  await page.goto(origin + "load.html");
  const read = page.locator("#read-load");
  const start = page.locator("#start-load");
  const lab = page.locator("#lab-ready");
  const input = page.locator("#amps");
  const aux = page.locator("#aux-amps");
  const save = page.locator("#save-load");
  const cv = page.locator("#constant-voltage");
  const limit = page.locator("#aux-limit");
  const change = page.locator("#change-limit");
  const disable = page.locator("#disable-limit");
  const launch = async () => { await lab.check(); await start.click(); };
  const closed = async () => {
    await page.waitForFunction(() => window.released);
    assert.equal(await read.textContent(), "Connect lamp");
  };
  assert.ok(await save.isHidden());
  await read.click();
  await lab.waitFor();
  assert.ok(await start.isDisabled());
  assert.equal(await limit.textContent(), "On");
  assert.equal(await page.locator("#load-rating").textContent(), "2.000 A");
  assert.deepEqual(await page.evaluate(() => commands.map(c => c[1])), ["READ"]);

  await page.evaluate(() => { window.error = "VOLTAGE"; });
  await launch();
  await page.getByText(/Check that AUX/).waitFor();
  assert.ok(await start.isDisabled());
  await page.evaluate(() => { window.error = ""; window.hang = true; });
  await launch();
  await page.waitForFunction(() => commands.at(-1)[1] === "POLL");
  await page.locator("#stop-load").click();
  await page.getByText(/Test cancelled/).waitFor();
  assert.ok(await input.isHidden());
  await page.evaluate(() => { window.hang = false; });
  await launch();
  await input.waitFor();
  assert.ok(await save.isDisabled());
  await aux.fill("2");
  await cv.check();
  for (const invalid of ["0", "-2", "2e3", "2.8A", "1.0,2", "3", "1.749"]) {
    await input.fill(invalid);
    assert.ok(await save.isDisabled());
  }
  await input.fill("2,800");
  for (const invalid of ["0", "0.1", "2000", "2A", "1.0,2"]) {
    await aux.fill(invalid);
    assert.ok(await save.isDisabled());
  }
  await aux.fill("3");
  assert.match(await page.locator("#load-preview").textContent(), /100.0%/);
  await aux.fill("2");
  assert.match(await page.locator("#load-preview").textContent(), /69.6%/);
  await cv.uncheck();
  assert.ok(await save.isDisabled());
  await cv.check();
  await page.evaluate(() => { window.error = "LIGHTS"; });
  await save.click();
  await page.getByText(/Turn both lights off before continuing/).waitFor();
  await page.evaluate(() => { window.error = ""; });
  await save.click();
  await page.getByText(/Power settings saved/).waitFor();
  await closed();
  assert.equal(await page.locator("#load-input").textContent(), "2.800 A");
  assert.equal(await page.evaluate(() => chooserCalls.length), 1);
  const commands = await page.evaluate(() => window.commands);
  assert.deepEqual(commands.map(c => c[1]), ["READ", "START", "START", "POLL", "CANCEL", "START",
    "POLL", "POLL", "SAVE 2800 2000", "SAVE 2800 2000"]);
  assert.ok(commands.every(c => c[0] === commands[0][0]));

  await read.click();
  await change.click();
  assert.ok(await disable.isDisabled());
  await page.locator("#cancel-limit").click();
  assert.equal(await page.evaluate(() => window.commands.at(-1)[1]), "READ");
  await change.click();
  await page.check("#confirm-limit");
  await disable.click();
  await page.getByText(/AUX power limit turned off/).waitFor();
  await closed();
  assert.equal(await limit.textContent(), "Off");
  assert.equal(await page.locator("#load-input").textContent(), "2.800 A");
  assert.equal(await page.evaluate(() => window.commands.at(-1)[1]), "LIMIT OFF");
  await read.click();
  await page.locator("#edit-aux").click();
  assert.ok(await input.isHidden());
  await aux.fill("1.5");
  assert.match(await page.locator("#load-preview").textContent(), /AUX limit is off/);
  await save.click();
  await closed();
  assert.equal(await limit.textContent(), "Off");
  assert.equal(await page.locator("#load-rating").textContent(), "1.500 A");
  assert.equal(await page.locator("#load-input").textContent(), "2.800 A");
  await read.click();
  await page.locator("#reset-load").click();
  await page.getByText(/Measurement cleared/).waitFor();
  await closed();
  assert.equal(await page.locator("#load-rating").textContent(), "1.500 A");
  assert.equal(await page.locator("#load-input").textContent(), "Unmeasured");
  await page.evaluate(() => { window.blocked = true; });
  await read.click();
  await page.getByText(/Measurement unavailable/).waitFor();
  assert.ok(await start.isHidden());
  assert.equal(await limit.textContent(), "On · Off saved");
  await change.click();
  await page.getByText(/AUX power limit turned on/).waitFor();
  await closed();
  assert.equal(await limit.textContent(), "On");
  assert.equal(await page.evaluate(() => window.commands.at(-1)[1]), "LIMIT ON");
  await read.click();
  await page.getByText(/Measurement unavailable/).waitFor();
  assert.ok(await change.isHidden());
  await read.click();
  await closed();
  await page.evaluate(() => { window.blocked = false; window.ignoreLimit = true; });
  await read.click();
  await change.click();
  await page.check("#confirm-limit");
  await disable.click();
  await page.getByText(/Change unconfirmed/).waitFor();
  await closed();
  assert.ok(await limit.isHidden());
  await page.evaluate(() => { window.older = true; });
  await read.click();
  await page.getByText(/Install firmware 0.1.3/).waitFor();
  assert.ok(await change.isHidden());
  assert.equal(await limit.textContent(), "Not reported");
  await read.click();
  await closed();
  await page.evaluate(() => { window.older = false; window.drop = true; });
  await read.click();
  await launch();
  await page.getByText(/USB connection lost/).waitFor();
  await closed();
  assert.ok(await input.isHidden());
  await page.evaluate(() => { window.legacy = true; });
  await read.click();
  await page.getByText(/No reply.*0.1.2/).waitFor();
  await closed();
  assert.ok(await save.isDisabled() && await start.isDisabled());
}
