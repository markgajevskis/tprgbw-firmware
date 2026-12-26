// J3 exposes the ESP32-C6's built-in USB Serial/JTAG interface.
const filters = [{ usbVendorId: 0x303a, usbProductId: 0x1001 }];

export function usbUnavailable() {
  if (!window.isSecureContext || location.protocol === "file:") {
    return "Open the guide over HTTPS or on localhost to use USB.";
  }
  if (!navigator.serial) return "Use Chrome or Edge on a computer with a USB port.";
}

export class PortBusyError extends Error {
  constructor() {
    super("USB is in use in another tab. Disconnect the other USB tool or wait for installation to finish.");
  }
}

export async function withLampPort(usePort) {
  // Open the chooser inside the click gesture. Hold the lock through port.close().
  const port = await navigator.serial.requestPort({ filters });
  if (!navigator.locks) return usePort(port);
  return navigator.locks.request("tprgbw-usb", { ifAvailable: true }, lock => {
    if (!lock) throw new PortBusyError();
    return usePort(port);
  });
}

// Keep one selected port and lock through the command and its readback.
export async function withLampCommands(use) {
  return withLampPort(port => session(port, use));
}

async function session(port, use) {
  await port.open({ baudRate: 115200 });
  let reader, writer, timeout;
  try {
    reader = port.readable.getReader();
    writer = port.writable.getWriter();
    timeout = setTimeout(() => {
      reader.cancel().catch(() => {});
      writer.abort().catch(() => {});
    }, 5000);
    return await use(async (command, parse) => {
      // CAN invalidates an unfinished line before the newline, even on older firmware.
      await writer.write(new TextEncoder().encode(`\x18\n${command}\n`));
      const decoder = new TextDecoder();
      let buffer = "";
      for (;;) {
        const chunk = await reader.read();
        if (chunk.done) throw new Error("Missing reply");
        const lines = (buffer + decoder.decode(chunk.value, { stream: true })).split("\n");
        buffer = lines.pop().slice(-256);
        for (const line of lines) {
          const result = parse(line.replace(/\x1b\[[0-9;]*m/g, "").trim());
          if (result !== undefined) return result;
        }
      }
    });
  } finally {
    clearTimeout(timeout);
    await reader?.cancel().catch(() => {});
    reader?.releaseLock();
    writer?.releaseLock();
    await port.close();
  }
}
