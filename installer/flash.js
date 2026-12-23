// The four firmware files and optional board record leave NVS and zb_fct untouched.
// Never accept offsets from the network without checking the recovery layout.
const layout = [
  ["bootloader.bin", 0x00000, 0x08000],
  ["partition-table.bin", 0x08000, 0x01000],
  ["ota_data_initial.bin", 0x0f000, 0x02000],
  ["zigbee-lamp.bin", 0x20000, 940 * 1024],
];

export class InstallError extends Error {}

async function download(url, hash) {
  const response = await fetch(url, { redirect: "error", signal: AbortSignal.timeout(30000) });
  if (!response.ok) throw new InstallError("Firmware unavailable. Reload the page and try again.");
  const bytes = new Uint8Array(await response.arrayBuffer());
  const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", bytes));
  const hex = Array.from(digest, b => b.toString(16).padStart(2, "0")).join("");
  if (hex !== hash) throw new InstallError("File check failed. Reload the page before trying again.");
  return bytes;
}

export async function downloadRelease(url, hash, version, revision = "keep") {
  const raw = await download(url, hash);
  const manifest = JSON.parse(new TextDecoder().decode(raw));
  const invalid = new InstallError("Unexpected release layout. Nothing was written.");
  if (manifest.version !== version || manifest.parts.length !== layout.length) throw invalid;

  async function loadPart(part, [name, address, limit]) {
    if (!part || part.name !== name || part.address !== address || part.size > limit ||
        !/^[0-9a-f]{32}$/.test(part.md5)) throw invalid;
    const data = await download(new URL(name, url), part.sha256);
    if (!data.length || data.length !== part.size || data.length % 4) throw invalid;
    return { address, data, md5: part.md5 };
  }
  const parts = await Promise.all(layout.map((range, i) => loadPart(manifest.parts[i], range)));
  if (revision !== "keep") {
    if (!["v0.2", "v0.3"].includes(revision)) throw invalid;
    const name = `board-${revision}.bin`;
    const board = await loadPart(manifest.boards?.[revision], [name, 0x12000, 32]);
    const marker = new TextEncoder().encode(`TPRGBW-PCB-${revision}\n`);
    if (board.data.length !== 32 || marker.some((b, i) =>
      board.data[i] !== b || board.data[i + 16] !== (b ^ 0xff))) throw invalid;
    parts.push(board);
  }
  return parts;
}

export async function program(loader, parts, report) {
  report("Checking the lamp…");
  await loader.detectChip();
  if (loader.chip?.CHIP_NAME !== "ESP32-C6") {
    throw new InstallError("This device is not an ESP32-C6. Check the selected USB port.");
  }
  const { parsedFlags, flashCryptCnt } = await loader.getSecurityInfo();
  if (parsedFlags.SECURE_BOOT_EN || parsedFlags.SECURE_DOWNLOAD_ENABLE || flashCryptCnt !== 0) {
    throw new InstallError("This device has additional flash protection. USB installation stopped.");
  }
  await loader.runStub();
  if (!loader.IS_STUB || await loader.detectFlashSize() !== "4MB") {
    throw new InstallError("Could not confirm 4 MB of flash. Check the board and USB cable.");
  }

  const total = parts.reduce((sum, part) => sum + part.data.length, 0);
  let done = 0;
  for (const { address, data, md5 } of parts) {
    const writing = fraction => report("Installing… Keep the lamp connected.", (done + fraction * data.length) / total);
    writing(0);
    await loader.writeFlash({
      fileArray: [{ address, data }],
      eraseAll: false, compress: true, flashMode: "keep", flashFreq: "keep", flashSize: "keep",
      reportProgress: (_index, written, size) => writing(written / size),
      // esptool compares the device's readback with the expected hash for each file.
      calculateMD5Hash: () => md5,
    });
    done += data.length;
  }
  report("Installation verified. Restarting…", 1);
  try {
    await loader.after("hard_reset");
  } catch {
    throw new InstallError("Installation verified. Reconnect USB to restart the lamp.");
  }
}
