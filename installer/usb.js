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
