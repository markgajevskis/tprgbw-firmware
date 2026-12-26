// Load the exact site under a GitHub Pages project path, with all traffic
// routed to local files. The browser never has access to a physical port.
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import { pathToFileURL } from "node:url";
import { chromium } from "playwright-core";
import { checkConsole } from "./console.browser.js";
import { checkCalibration } from "./calibrate.browser.js";
import { checkRs485 } from "./rs485.browser.js";
import { checkLoad } from "./load.browser.js";

const origin = "https://markgajevskis.github.io/tprgbw-firmware/";
const site = process.argv[2] ? pathToFileURL(process.argv[2] + "/") : new URL("../build/site/", import.meta.url);
const browser = await chromium.launch({ executablePath: process.env.CHROME_BIN || "/usr/bin/chromium",
  chromiumSandbox: true });
try {
  const context = await browser.newContext();
  const errors = [];
  let corrupt = false;
  let usbRequests = 0;
  context.on("page", tab => tab.on("pageerror", e => errors.push(e.message)));
  await context.route("**/*", async route => {
    const url = route.request().url().split("?")[0];
    const file = url.slice(origin.length);
    if (!url.startsWith(origin) || file.includes("..")) {
      errors.push(url);
      return route.abort();
    }
    const path = new URL(file, site);
    if (file.startsWith("usb/")) usbRequests++;
    if (corrupt && file.endsWith("zigbee-lamp.bin")) return route.fulfill({ body: "corrupt" });
    return route.fulfill({ path: path.pathname });
  });
  const page = await context.newPage();
  const pages = ["index", "install", "pair", "updates", "console", "help", "calibrate", "load", "rs485"];
  const installer = await readFile(new URL("install.html", site), "utf8");
  const localTest = installer.includes('href="ota-test.html"');
  if (localTest) pages.push("ota-test");
  await context.addInitScript(() => {
    window.chooserCalls = [];
    Object.defineProperty(navigator, "serial", { value: {
      async requestPort(options) {
        window.chooserCalls.push(options);
        if (window.cancelPort) throw new DOMException("Cancelled", "NotFoundError");
        return window.port || {};
      },
    }, configurable: true });
  });
  for (const width of [1366, 800, 390, 320]) {
    await page.setViewportSize({ width, height: width === 800 ? 480 : 900 });
    for (const name of pages) {
      await page.goto(`${origin}${name}.html`);
      assert.equal(await page.locator("main h1").count(), 1);
      const overflow = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
      assert.ok(overflow <= 1, `${name} at ${width}px overflows by ${overflow}px`);
      if (name === "index") {
        for (const target of ["install", "pair", "updates", "rs485"]) {
          assert.ok(await page.locator(`main a[href="${target}.html"]`).first().isVisible());
        }
        const markings = await page.locator("main").innerText();
        for (const label of ["USB-C", "PAIR", "CONN", "STAT"]) assert.ok(markings.includes(label), label);
      }
      if (process.env.SCREENSHOTS) await page.screenshot({
        path: `${process.env.SCREENSHOTS}/${name}-${width}.png`, fullPage: true,
      });
    }
  }

  await page.goto(origin + "install.html");
  await page.locator('article a[href="help.html#pd-first-start"]').click();
  await page.waitForURL(origin + "help.html#pd-first-start");
  assert.equal(await page.locator("#pd-first-start").count(), 1);
  const [conn, stat] = await page.locator("#indicators ul").evaluateAll(lists =>
    lists.map(list => Array.from(list.querySelectorAll("i"), bar => getComputedStyle(bar).backgroundImage)));
  assert.ok(conn.some(fill => fill.includes("rgb(4, 100, 82)")));
  assert.equal(stat.length, 4);
  assert.ok(stat.every(fill => fill.includes("rgb(153, 69, 33)")));

  await page.goto(origin + "updates.html");
  const index = JSON.parse(await readFile(new URL("ota/index.json", site), "utf8"));
  const [release] = index.firmwares;
  assert.ok((await page.locator("aside").innerText()).includes(release.changelog));
  assert.equal(await page.getByRole("link", { name: /checksums/ }).getAttribute("href"), "SHA256SUMS");
  await page.evaluate(() => Object.defineProperty(navigator, "clipboard",
    { value: { writeText: async text => { window.snippet = text; } } }));
  await page.getByText("Copy YAML").click();
  const snippet = await readFile(new URL("../zigbee-lamp/home-assistant/github.yaml", import.meta.url), "utf8");
  assert.equal(await page.evaluate(() => window.snippet), snippet);

  if (localTest) {
    await page.goto(origin + "install.html");
    const current = await page.locator("#installer").getAttribute("data-version");
    const counter = await page.locator("#installer").getAttribute("data-counter");
    await page.getByRole("link", { name: /Test a ZHA update/ }).click();
    await page.waitForURL(origin + "ota-test.html");
    const start = await page.locator("#installer").getAttribute("data-counter");
    assert.ok(Number(start) > 0 && Number(start) < Number(counter));
    assert.equal(await page.locator("a[download]").getAttribute("href"), `tprgbw-${current}.zip`);
    assert.ok(await page.getByRole("button", { name: "Install via USB" }).isDisabled());
    await page.evaluate(() => Object.defineProperty(navigator, "clipboard",
      { value: { writeText: async text => { window.snippet = text; } } }));
    await page.getByText("Copy YAML").click();
    const local = await readFile(new URL("../zigbee-lamp/home-assistant/configuration.yaml", import.meta.url), "utf8");
    assert.equal(await page.evaluate(() => window.snippet), local.replace(/^#.*\n/, "").trim());
    assert.equal(await page.evaluate(() => chooserCalls.length), 0);
  }

  await page.goto(origin + "install.html");
  const button = page.getByRole("button", { name: "Install via USB" });
  const confirm = page.getByRole("checkbox");
  const revision = page.getByRole("combobox", { name: "Board revision" });
  assert.equal(await revision.inputValue(), "");
  assert.ok(await button.isDisabled());
  assert.equal(await page.evaluate(() => window.chooserCalls.length), 0);
  await page.evaluate(() => { window.cancelPort = true; });
  await confirm.check();
  assert.ok(await button.isDisabled());
  await revision.selectOption("v0.3");
  assert.ok(await button.isEnabled());
  await button.click();
  await page.getByText(/No port selected/).waitFor();
  assert.ok(await button.isDisabled());
  assert.equal(await revision.inputValue(), "");
  assert.deepEqual(await page.evaluate(() => window.chooserCalls[0].filters),
    [{ usbVendorId: 0x303a, usbProductId: 0x1001 }]);

  corrupt = true;
  await page.evaluate(() => { window.cancelPort = false; });
  const monitor = await context.newPage();
  await checkConsole(monitor, origin, async () => {
    await revision.selectOption("keep");
    await confirm.check();
    await button.click();
    await page.getByText(/USB is in use in another tab/).waitFor();
    assert.ok(await button.isDisabled());
  });
  await monitor.close();
  assert.equal(usbRequests, 0, "Reading logs must not download firmware");

  const calibration = await context.newPage();
  await checkCalibration(calibration, origin);
  await calibration.close();
  assert.equal(usbRequests, 0, "Calibration must not download firmware");

  const load = await context.newPage();
  await checkLoad(load, origin);
  await load.close();
  assert.equal(usbRequests, 0, "LED load calibration must not download firmware");

  const rs485 = await context.newPage();
  await checkRs485(rs485, origin);
  await rs485.close();
  assert.equal(usbRequests, 0, "RS-485 setup must not download firmware");

  // The installer can acquire the same lock again once the reader is closed.
  await revision.selectOption("v0.2");
  await confirm.check();
  await button.click();
  await page.getByText(/File check failed/).waitFor();
  assert.ok(await button.isDisabled());
  await page.addInitScript(() => Object.defineProperty(navigator, "serial", { value: undefined }));
  await page.reload();
  await page.getByText(/Use Chrome or Edge/).waitFor();
  assert.ok(await confirm.isDisabled());
  assert.ok(await revision.isDisabled());
  await page.goto(origin + "console.html");
  await page.getByText(/Use Chrome or Edge/).waitFor();
  assert.ok(await page.locator("#connect").isDisabled());
  await page.goto(origin + "calibrate.html");
  await page.getByText(/Use Chrome or Edge/).waitFor();
  assert.ok(await page.locator("#connect").isDisabled());
  await page.goto(origin + "load.html");
  await page.getByText(/Use Chrome or Edge/).waitFor();
  assert.ok(await page.locator("#read-load").isDisabled());
  await page.goto(origin + "rs485.html");
  await page.getByText(/Use Chrome or Edge/).waitFor();
  assert.ok(await page.locator("#save-address").isDisabled());
  assert.deepEqual(errors, []);
  console.log("Browser layout, YAML, USB installer, serial console, voltage and load calibration, RS-485 and fallback checks passed.");
} finally {
  await browser.close();
}
