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
