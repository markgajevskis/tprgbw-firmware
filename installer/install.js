import { ESPLoader, Transport } from "esptool-js";
import { downloadRelease, InstallError, program } from "./flash.js";
import { PortBusyError, usbUnavailable, withLampPort } from "./usb.js";

const panel = document.querySelector("#installer");
const revision = panel.querySelector("#board-revision");
const confirm = panel.querySelector("input");
const install = panel.querySelector("button");
const status = panel.querySelector("[role=status]");
const progress = panel.querySelector("progress");
const { manifest, hash, version } = panel.dataset;

function report(message, fraction) {
  status.textContent = message;
  progress.hidden = fraction === undefined;
  if (!progress.hidden) progress.value = fraction;
}

function preventExit(event) {
  event.preventDefault();
  event.returnValue = true;
}

async function installOnPort(port, selected) {
  let transport;
  let failure = "Could not download the firmware. Check the connection and reload the page.";
  try {
    report("Checking the firmware files…");
    const parts = await downloadRelease(new URL(manifest, document.baseURI), hash, version, selected);

    failure = "Could not connect. Close other serial tools and reconnect the USB data cable.";
    transport = new Transport(port);
    const loader = new ESPLoader({ transport, baudrate: 115200, romBaudrate: 115200,
      terminal: { clean() {}, write() {}, writeLine() {} } });
    window.addEventListener("beforeunload", preventExit);
    await program(loader, parts, (message, fraction) => {
      if (fraction !== undefined) failure = "Installation interrupted. Reconnect USB and repeat the full installation.";
      report(message, fraction);
    });
    const board = selected === "keep" ? "Board revision unchanged." : `Board revision ${selected} saved.`;
    report(`Installed ${version}. ${board} Connect the normal supply and continue to pairing.`);
  } catch (error) {
    report(error instanceof InstallError ? error.message : failure);
  } finally {
    window.removeEventListener("beforeunload", preventExit);
    // Reset can remove the USB port before Chrome has closed the stream.
    if (transport) await transport.disconnect().catch(() => {});
  }
}

async function start() {
  if (!revision.value || !confirm.checked || install.disabled) return;
  const selected = revision.value;
  install.disabled = true;
  confirm.disabled = true;
  revision.disabled = true;
  try {
    await withLampPort(port => installOnPort(port, selected));
  } catch (error) {
    if (error instanceof PortBusyError) report(error.message);
    else if (error.name === "NotFoundError") report("No port selected. Nothing was written.");
    else report("Could not open the port. Close serial monitors and reconnect USB.");
  } finally {
    revision.value = "";
    revision.disabled = false;
    confirm.checked = false;
    confirm.disabled = false;
    install.disabled = true;
  }
}

const unavailable = usbUnavailable();
if (unavailable) {
  report(unavailable);
} else {
  report("Choose the lamp’s port when prompted. It may appear as USB JTAG/serial.");
  revision.disabled = false;
  confirm.disabled = false;
  const updateButton = () => { install.disabled = !confirm.checked || !revision.value; };
  confirm.addEventListener("change", updateButton);
  revision.addEventListener("change", updateButton);
  install.addEventListener("click", start);
}
