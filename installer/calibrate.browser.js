import assert from "node:assert/strict";

function simulateMeter() {
  Object.defineProperty(navigator, "clipboard", { value: { writeText: async text => { window.copied = text; } } });
  window.commands = [];
  window.gain = 1000000;
  window.capture = [11858, 11880, 11902, 2150, 1082];
  window.port = new class extends EventTarget {
    async open(options) {
      if (options.baudRate !== 115200) throw new Error("Wrong baud rate");
      this.readable = new ReadableStream({
        start(controller) { window.stream = controller; },
      });
      this.writable = new WritableStream({
        write(bytes) {
          const line = new TextDecoder().decode(bytes);
          const [, id, op, mv] = line.match(/^\nTPRGBW-CAL (\d{8}) (READ|SAVE|RESET|OVERRIDE|PROTECT)(?: BOTH PERSIST)?(?: (\d{5}))?\n$/);
          commands.push(line.trim().slice("TPRGBW-CAL 12345678 ".length));
          if (window.silent) return;
          const change = op === "OVERRIDE" || op === "PROTECT";
          const state = (change ? window.policyFailure : window.failure) || "OK";
          const base = window.capture?.[1] ?? 11880;
          if (op === "SAVE" && state === "OK") gain = Math.round(Number(mv) * 1000000 / base);
          if (op === "RESET") gain = 1000000;
          if (change) window.guard = state !== "OK" ? "UNKNOWN" : op === "PROTECT" ? "NORMAL" : "ACTIVE";
          const policy = window.guard ? `TPRGBW-GUARD ${id} ${op} ${guard}\r\n` : "";
          const stats = window.capture && !change && op !== "RESET" ? `TPRGBW-ADC ${id} ${op} ${capture.join(" ")}\r\n` : "";
          const raw = change || (op === "READ" && state !== "OK") ? 0 : base;
          const text = `I (123) board: rail=11880mV\nI (124) rail_usb: ${stats}${policy}TPRGBW-CAL ${id} ${op} ${state} ${raw} ${gain}\r\n`;
          const data = new TextEncoder().encode(text);
          stream.enqueue(data.slice(0, 60));
          stream.enqueue(data.slice(60, -8));
          stream.enqueue(data.slice(-8));
        },
      });
    }
    async close() {
      window.closedCleanly = !this.readable.locked && !this.writable.locked;
    }
  }();
}

export async function checkCalibration(page, origin) {
  await page.addInitScript(simulateMeter);
  await page.goto(origin + "help.html");
  await page.getByRole("link", { name: /calibrate the rail voltage/i }).click();
  await page.waitForURL(origin + "calibrate.html");
  const connect = page.locator("#connect");
  const meter = page.locator("#meter");
  const save = page.locator("#save");
  const read = page.locator("#read");
  const restore = page.locator("#restore");
  const details = page.locator("#adc-details");
  const options = page.locator("#override-options");
  const measured = page.locator("#override-meter");
  const confirm = page.locator("#confirm-override");
  const override = page.locator("#override");
  const protect = page.locator("#protect");
  const wait = pattern => page.getByRole("status").filter({ hasText: pattern }).waitFor();
  assert.ok(await meter.isDisabled() && await save.isDisabled() && await restore.isDisabled());
  assert.equal(await page.evaluate(() => chooserCalls.length), 0);
  await connect.click();
  await wait(/Connected/);
  assert.equal(await page.locator("#divider").textContent(), "11.880 V");
  assert.ok(await options.isHidden() && await protect.isHidden());
  assert.ok(await details.isVisible());
  assert.equal(await page.locator("#rail-span").textContent(), "0.044 V");
  assert.equal(await page.locator("#pin-main").textContent(), "1.080 V");
  assert.equal(await page.locator("#pin-check").textContent(), "1.082 V");
  assert.ok(await restore.isDisabled());
  for (const invalid of ["12v", "5", "10.8", "13.2", "12e0", "12000"]) {
    await meter.fill(invalid);
    assert.ok(await save.isDisabled(), invalid);
  }
  await meter.fill("12,00");
  assert.match(await page.locator("#preview").textContent(), /\+1\.01%/);
  assert.deepEqual(await page.evaluate(() => commands), ["READ"]);
  if (process.env.SCREENSHOTS) await page.screenshot({
    path: `${process.env.SCREENSHOTS}/calibrate-preview.png`, fullPage: true,
  });
  await save.click();
  await wait(/Calibration saved/);
  assert.equal(await page.locator("#voltage").textContent(), "12.000 V");
  assert.ok(await save.isDisabled());
  await read.click();
  await wait(/Connected/);
  assert.equal(await page.locator("#gain").textContent(), "+1.01%");
  await restore.click();
  await wait(/Default restored/);
  assert.equal(await page.locator("#gain").textContent(), "0.00%");
  assert.deepEqual(await page.evaluate(() => commands), ["READ", "SAVE 12000", "READ", "RESET"]);

  await page.evaluate(() => { window.capture = [13486, 13497, 13508, 2454, 1090]; });
  await read.click();
  await wait(/GPIO0 readings differ by 0\.137 V/);
  await meter.fill("12.0");
  assert.ok(await save.isDisabled());
  assert.match(await page.locator("#preview").textContent(), /-11\.09%/);
  assert.ok(await page.locator("#pin-main").isVisible());
  assert.equal(await page.locator("#pin-main").textContent(), "1.227 V");
  assert.equal(await page.locator("#pin-check").textContent(), "1.090 V");
  assert.equal(await page.locator("#adc-code").textContent(), "2454");
  if (process.env.SCREENSHOTS) await page.screenshot({
    path: `${process.env.SCREENSHOTS}/calibrate-high.png`, fullPage: true,
  });
  await page.getByRole("button", { name: "Copy readings" }).click();
  const copied = await page.evaluate(() => window.copied);
  assert.match(copied, /GPIO0 at 6 dB  1\.227 V/);
  assert.match(copied, /GPIO0 at 2\.5 dB  1\.090 V/);
  assert.match(copied, /Meter  12\.000 V/);
  assert.deepEqual(await page.evaluate(() => commands.slice(4)), ["READ"]);
  await page.evaluate(() => {
    window.capture = [13332, 13497, 13662, 2454, 0];
    window.failure = "UNSTABLE";
  });
  await read.click();
  await wait(/varied by 0\.330 V/);
  assert.ok(await save.isDisabled() && await meter.isDisabled());
  assert.equal(await page.locator("#divider").textContent(), "13.497 V");
  assert.equal(await page.locator("#rail-low").textContent(), "13.332 V");
  assert.equal(await page.locator("#rail-high").textContent(), "13.662 V");
  assert.equal(await page.locator("#pin-check").textContent(), "—");
  for (const width of [320, 390, 800]) {
    await page.setViewportSize({ width, height: 720 });
    assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
  }
  await page.evaluate(() => { window.failure = "STALE"; window.capture = null; });
  await read.click();
  await wait(/missed a sample/);
  assert.ok(await details.isHidden() && await save.isDisabled());
  assert.equal(await page.locator("#divider").textContent(), "—");

  // Reproduce the failing lamp's exact capture. A rejected calibration may
  // offer a separate override, but no read can activate it automatically.
  await page.evaluate(() => {
    window.guard = "READY";
    window.failure = "RANGE";
    window.capture = [5467, 5872, 10362, 995, 318];
  });
  await read.click();
  await wait(/varied by 4\.895 V/);
  assert.equal(await page.locator("#pin-main").textContent(), "0.534 V");
  assert.equal(await page.locator("#pin-check").textContent(), "0.318 V");
  assert.ok(await save.isDisabled() && await options.isVisible());
  await options.locator("summary").click();
  assert.ok(await override.isDisabled() && !await confirm.isChecked());
  for (const invalid of ["5", "10.799", "13.201", "12e0", "12000"]) {
    await measured.fill(invalid);
    await confirm.check();
    assert.ok(await override.isDisabled());
  }
  await measured.fill("12.00");
  assert.ok(await override.isDisabled() && !await confirm.isChecked());
  await confirm.check();
  assert.ok(await override.isEnabled());
  assert.ok(await page.evaluate(() => commands.every(value => !value.startsWith("OVERRIDE"))));
  for (const width of [320, 800, 1366]) {
    await page.setViewportSize({ width, height: 900 });
    assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
    if (process.env.SCREENSHOTS) await page.screenshot({
      path: `${process.env.SCREENSHOTS}/override-${width}.png`, fullPage: true,
    });
  }
  await override.click();
  await wait(/Saved on this lamp/);
  assert.equal(await page.evaluate(() => commands.at(-1)), "OVERRIDE BOTH PERSIST 12000");
  assert.ok(await protect.isEnabled() && await options.isHidden() && await meter.isHidden());
  await connect.click();
  await page.waitForFunction(() => window.closedCleanly && !document.querySelector("#connect").disabled);
  await page.evaluate(() => { window.failure = "LIGHTS"; window.capture = null; });
  await connect.click();
  await wait(/Voltage checks are off/);
  assert.ok(await protect.isEnabled() && await save.isDisabled());
  if (process.env.SCREENSHOTS) await page.screenshot({
    path: `${process.env.SCREENSHOTS}/override-active.png`, fullPage: true,
  });
  await page.evaluate(() => { window.policyFailure = "STORAGE"; });
  await protect.click();
  await wait(/Could not verify the saved override/);
  assert.ok(await protect.isEnabled() && await options.isHidden());
  await page.evaluate(() => { window.policyFailure = null; });
  await protect.click();
  await wait(/Voltage checks restored/);
  assert.ok(await protect.isHidden() && await options.isHidden());
  assert.deepEqual(await page.evaluate(() => commands.slice(-4)),
    ["OVERRIDE BOTH PERSIST 12000", "READ", "PROTECT", "PROTECT"]);
  await page.evaluate(() => { window.guard = null; });
  // beta5+4 only supplies the original TPRGBW-CAL line.
  await page.evaluate(() => { window.failure = "AUX"; });
  await read.click();
  await wait(/12 V AUX/);
  assert.ok(await save.isDisabled() && await meter.isDisabled());
  await page.evaluate(() => { window.failure = null; });
  await read.click();
  await wait(/Connected/);
  assert.ok(await details.isHidden());
  await meter.fill("11.82");
  await page.evaluate(() => { window.failure = "CHANGED"; });
  await save.click();
  await wait(/voltage changed/);
  assert.ok(await save.isDisabled());
  await connect.click();
  await page.waitForFunction(() => window.closedCleanly && !document.querySelector("#connect").disabled);
  await page.evaluate(() => { window.silent = true; });
  await connect.click();
  await wait(/No reply/);
  assert.ok(await save.isDisabled());
  assert.equal(await page.evaluate(() => commands.at(-1)), "READ");
}
