import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { readFile } from "node:fs/promises";
import test from "node:test";
import { inflateSync } from "node:zlib";
import { ESPLoader } from "esptool-js";
import { downloadRelease, program } from "./flash.js";

const site = new URL("../build/site/", import.meta.url);
const html = await readFile(new URL("install.html", site), "utf8");
const manifest = new URL(html.match(/data-manifest="([^"]+)"/)[1], site);
const hash = html.match(/data-hash="([^"]+)"/)[1];
const version = html.match(/data-version="([^"]+)"/)[1];

async function load(t, revision = "keep") {
  t.mock.method(globalThis, "fetch", async url => new Response(await readFile(url)));
  return downloadRelease(manifest, hash, version, revision);
}

// Exercise esptool's real write/compress/readback path. Replace only the
// communication with the chip. No serial port or network access is possible.
function device() {
  const loader = new ESPLoader({
    transport: { getInfo: () => "fake" }, baudrate: 115200,
    terminal: { clean() {}, write() {}, writeLine() {} },
  });
  const written = new Map();
  let active;
  Object.assign(loader, {
    written,
    chip: { CHIP_NAME: "ESP32-C6", BOOTLOADER_FLASH_OFFSET: 0 },
    detectChip() {},
    getSecurityInfo: () => ({ flashCryptCnt: 0, parsedFlags: {} }),
    runStub() { this.IS_STUB = true; },
    detectFlashSize: () => "4MB",
    eraseFlash: () => assert.fail("full erase requested"),
    flashDeflBegin(size, compressed, address) {
      active = { size, address, chunks: [] };
      return Math.ceil(compressed / this.FLASH_WRITE_SIZE);
    },
    flashDeflBlock(block, sequence) {
      assert.equal(sequence, active.chunks.length);
      active.chunks.push(block);
    },
    flashDeflFinish(reboot) {
      assert.equal(reboot, false);
      const data = inflateSync(Buffer.concat(active.chunks));
      assert.equal(data.length, active.size);
      written.set(active.address, data);
    },
    flashMd5sum(address, size) {
      const data = written.get(address);
      assert.equal(data.length, size);
      return createHash("md5").update(data).digest("hex");
    },
    after(mode) { this.reset = mode; },
  });
  return loader;
}

if (html.includes('href="ota-test.html"')) {
  test("the local test installer writes the previous signed build and leaves ZHA a newer one", async t => {
    const testPage = await readFile(new URL("ota-test.html", site), "utf8");
    const previous = testPage.match(/data-version="([^"]+)"/)[1];
    const index = JSON.parse(await readFile(new URL("ota/index.json", site), "utf8"));
    const number = Number(testPage.match(/data-counter="(\d+)"/)[1]);
    assert.ok(number < index.firmwares[0].file_version);
    const url = new URL(testPage.match(/data-manifest="([^"]+)"/)[1], site);
    const digest = testPage.match(/data-hash="([^"]+)"/)[1];
    t.mock.method(globalThis, "fetch", async file => new Response(await readFile(file)));
    const loader = device();
    await program(loader, await downloadRelease(url, digest, previous), () => {});
    assert.deepEqual(loader.written.get(0x20000),
      await readFile(new URL(`../releases/${number}/zigbee-lamp.bin`, import.meta.url)));
    assert.deepEqual([...loader.written.keys()], [0, 0x8000, 0xf000, 0x20000]);
  });
}

test("keep existing verifies all four files without writing the board or settings sectors", async t => {
  const loader = device();
  const parts = await load(t);
  await program(loader, parts, () => {});
  assert.deepEqual([...loader.written.keys()], [0, 0x8000, 0xf000, 0x20000]);
  assert.equal(loader.reset, "hard_reset");
  for (const { address, data } of parts) {
    assert.deepEqual(loader.written.get(address), Buffer.from(data));
    const end = address + Math.ceil(data.length / 4096) * 4096;
    assert.ok((end <= 0x9000 || address >= 0xf000) && end <= 0x10b000);
  }
});

for (const revision of ["v0.2", "v0.3"]) {
  test(`${revision} writes the verified record to its own sector`, async t => {
    const loader = device();
    const parts = await load(t, revision);
    await program(loader, parts, () => {});
    assert.deepEqual([...loader.written.keys()], [0, 0x8000, 0xf000, 0x20000, 0x12000]);
    const marker = Buffer.from(`TPRGBW-PCB-${revision}\n`);
    assert.deepEqual(loader.written.get(0x12000), Buffer.concat([marker, marker.map(x => x ^ 0xff)]));
    assert.equal(loader.reset, "hard_reset");
  });
}

test("invalid or swapped board selections cannot reach the writer", async t => {
  await assert.rejects(() => load(t, "v0.4"), /layout/);
  const value = JSON.parse(await readFile(manifest));
  const wrong = value.boards["v0.3"];
  const correct = value.boards["v0.2"];
  value.boards["v0.2"] = { ...wrong, name: correct.name };
  const bytes = JSON.stringify(value);
  const digest = createHash("sha256").update(bytes).digest("hex");
  t.mock.method(globalThis, "fetch", async url => {
    if (url.href === manifest.href) return new Response(bytes);
    if (url.href.endsWith(correct.name)) url = new URL(wrong.name, manifest);
    return new Response(await readFile(url));
  });
  await assert.rejects(() => downloadRelease(manifest, digest, version, "v0.2"), /layout/);
});

test("wrong chip, protected devices and unknown flash cannot start writing", async t => {
  const parts = await load(t);
  for (const overrides of [
    { chip: { CHIP_NAME: "ESP32-C3" } },
    { getSecurityInfo: () => ({ parsedFlags: { SECURE_BOOT_EN: true }, flashCryptCnt: 0 }) },
    { getSecurityInfo: () => ({ parsedFlags: {}, flashCryptCnt: 1 }) },
    { detectFlashSize: () => undefined },
    { detectFlashSize: () => "8MB" },
    { runStub() {} },
  ]) {
    const loader = Object.assign(device(), overrides);
    await assert.rejects(() => program(loader, parts, () => {}));
    assert.equal(loader.written.size, 0);
    assert.equal(loader.reset, undefined);
  }
});

test("readback mismatch stops at the first part without resetting", async t => {
  const loader = device();
  loader.flashMd5sum = () => "incorrect";
  const parts = await load(t);
  await assert.rejects(() => program(loader, parts, () => {}), /MD5/);
  assert.equal(loader.written.size, 1);
  assert.equal(loader.reset, undefined);
});

test("a manifest cannot write into NVS, even with a matching file hash", async t => {
  const value = JSON.parse(await readFile(manifest));
  value.parts[1].address = 0x9000;
  const bytes = JSON.stringify(value);
  const digest = createHash("sha256").update(bytes).digest("hex");
  t.mock.method(globalThis, "fetch", async url => new Response(
    url.href === manifest.href ? bytes : await readFile(url)));
  await assert.rejects(() => downloadRelease(manifest, digest, version), /layout/);
});
