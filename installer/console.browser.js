import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";

function simulatePort() {
  window.events = [];
  window.port = new class extends EventTarget {
    async open(options) {
      if (window.busy) throw new DOMException("Busy", "NetworkError");
      events.push(options);
      this.readable = new ReadableStream({
        start(controller) { window.stream = controller; },
        cancel() { events.push("cancelled"); },
      });
    }
    get writable() { events.push("write requested"); }
    setSignals() { events.push("signals changed"); }
    async close() {
      events.push(this.readable.locked ? "still locked" : "closed");
    }
  }();
  window.send = text => stream.enqueue(new TextEncoder().encode(text));
}

export async function checkConsole(page, origin, attemptInstall) {
  await page.addInitScript(simulatePort);
  await page.goto(origin + "console.html");
  const connect = page.locator("#connect");
  const pause = page.locator("#pause");
  const output = page.locator("#output");
  const save = page.locator("#save");
  const waitForLog = text => page.waitForFunction(
    expected => document.querySelector("#output").textContent === expected, text);
  const start = async () => {
    await connect.click();
    await page.getByText("Connected", { exact: true }).waitFor();
  };

  assert.equal(await page.evaluate(() => window.chooserCalls.length), 0);
  assert.ok(await save.isDisabled());
  await page.evaluate(() => { window.cancelPort = true; });
  await connect.click();
  await page.getByText("No port selected").waitFor();
  await page.evaluate(() => { window.cancelPort = false; window.busy = true; });
  await connect.click();
  await page.getByText(/Could not open the port/).waitFor();
  await page.evaluate(() => { window.busy = false; });
  await start();
  assert.deepEqual(await page.evaluate(() => chooserCalls.at(-1).filters),
    [{ usbVendorId: 0x303a, usbProductId: 0x1001 }]);
  await attemptInstall();

  // Split a multibyte character and a CRLF across reads. Treat markup as log text.
  const text = "Temperature 21 °C\n<b>test</b>";
  await page.evaluate(() => {
    send("Temperature 21 ");
    stream.enqueue(Uint8Array.of(0xc2));
    stream.enqueue(Uint8Array.of(0xb0, 0x43, 0x0d));
    send("\n<b>test</b>");
  });
  await waitForLog(text);
  assert.equal(await output.locator("*").count(), 0);
  await pause.click();
  await page.evaluate(() => send("\nCoordinator reachable\n"));
  const full = text + "\nCoordinator reachable\n";
  const download = page.waitForEvent("download");
  await save.click();
  const file = await download;
  assert.match(file.suggestedFilename(), /^tprgbw-.*\.log$/);
  assert.equal(await readFile(await file.path(), "utf8"), full);
  assert.equal(await output.textContent(), text);
  await pause.click();
  await waitForLog(full);

  // The pending read has no more data. Disconnect must still release the port.
  await connect.click();
  await page.getByText("Disconnected", { exact: true }).waitFor();
  assert.deepEqual(await page.evaluate(() => events), [{ baudRate: 115200 }, "cancelled", "closed"]);
  assert.equal(await output.textContent(), full);
  await start();
  await waitForLog("");
  const state = page.locator("#power-state");
  await page.locator("#power summary").click();
  const limited = [
    "I (1200) board: rail=12001mV raw_rail=12001mV gain_ppm=1000000 gpio0=1091mV adc_code=2071 mux=AUX/HiZ PD=unavailable outputs=enabled",
    "I (1200) board: LED cap=ON budget=22000mW requested=47900mW estimate=21991mW scale=45.9% aux_limit=ON temperature=2400 centi-C (invalid=-32768)",
    "I (1210) board: PWM requested=4095/4095/4095/4095 applied=1880/1880/1880/1880\n",
  ].join("\n");
  const inhibited = [
    "I (3200) board: rail=5050mV mux=USB PD=unavailable outputs=inhibited",
    "I (3200) board: LED cap=OFF budget=0mW requested=47900mW estimate=0mW scale=0.0% aux_limit=OFF temperature=2400 centi-C (invalid=-32768)",
    "I (3200) board: PWM requested=4095/4095/4095/4095 applied=0/0/0/0\n",
  ].join("\n");
  await page.evaluate(chunk => send(chunk), limited);
  await waitForLog(limited);
  assert.match(await state.textContent(), /Limited to 45.9% of request/);
  assert.equal(await page.locator("#power-budget").textContent(), "22.00 W");
  assert.equal(await page.locator("#power-limit").textContent(), "On");
  assert.equal(await page.locator("#power-output").textContent(), "21.99 W");
  assert.deepEqual(await page.locator("#power td").allTextContents(),
    ["4095", "1880", "45.9%"].flatMap(v => Array(4).fill(v)));
  await page.setViewportSize({ width: 320, height: 800 });
  assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
  await pause.click();
  await page.evaluate(chunk => send(chunk), inhibited);
  assert.match(await state.textContent(), /Limited.*Paused/);
  await pause.click();
  await waitForLog(limited + inhibited);
  assert.match(await state.textContent(), /Output inhibited/);
  assert.equal(await page.locator("#power-limit").textContent(), "Off");
  await page.locator("#clear").click();
  assert.ok(await page.locator("#power-reading").isHidden());
  await waitForLog("");

  await page.evaluate(() => send("x".repeat(70000)));
  await page.locator("#trimmed").waitFor();
  await waitForLog("x".repeat(65536));
  assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
  await page.locator("#clear").click();
  assert.ok(await save.isDisabled());
  await waitForLog("");
  await page.evaluate(() => send("Before unplug\n"));
  await waitForLog("Before unplug\n");
  await page.evaluate(() => port.dispatchEvent(new Event("disconnect")));
  await page.getByText(/Connection lost/).waitFor();
  assert.equal(await output.textContent(), "Before unplug\n");
  assert.ok(await save.isEnabled());

  await start();
  await page.evaluate(() => stream.error(new DOMException("Interrupted", "NetworkError")));
  await page.getByText(/USB read interrupted/).waitFor();
  assert.ok(await connect.isEnabled());
  assert.deepEqual(await page.evaluate(() => events.slice(3)), [
    { baudRate: 115200 }, "cancelled", "closed", { baudRate: 115200 }, "closed",
  ]);
}
