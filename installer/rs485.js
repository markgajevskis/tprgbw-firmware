import { PortBusyError, usbUnavailable, withLampPort } from "./usb.js";

const tool = document.querySelector("#rs485");
const read = tool.querySelector("#read-address");
const save = tool.querySelector("#save-address");
const input = tool.querySelector("#address");
const disable = tool.querySelector("#disable-bus");
const status = tool.querySelector("[role=status]");
const unavailable = usbUnavailable();
let busy = false;

function update() {
  read.disabled = disable.disabled = busy || !!unavailable;
  input.disabled = read.disabled || disable.checked;
  save.disabled = read.disabled || (!disable.checked &&
    (!/^[1-9][0-9]{0,2}$/.test(input.value) || Number(input.value) > 247));
  save.textContent = disable.checked ? "Save and disable" : "Save address";
}

function report(message, error = false) {
  status.textContent = message;
  status.toggleAttribute("data-error", error);
}

async function exchange(port, value) {
  await port.open({ baudRate: 115200 });
  let reader, writer, timeout;
  try {
    reader = port.readable.getReader();
    writer = port.writable.getWriter();
    const decoder = new TextDecoder();
    const command = value === null ? "GET" : `SET ${value}`;
    timeout = setTimeout(() => {
      reader.cancel().catch(() => {});
      writer.abort().catch(() => {});
    }, 5000);
    await writer.write(new TextEncoder().encode(`\nTPRGBW-RS485 ${command}\n`));
    let buffer = "";
    for (;;) {
      const chunk = await reader.read();
      if (chunk.done) throw new Error("Missing reply");
      const lines = (buffer + decoder.decode(chunk.value, { stream: true })).split("\n");
      buffer = lines.pop().slice(-256);
      for (const line of lines) {
        const match = line.replace(/\x1b\[[0-9;]*m/g, "").trim()
          .match(/TPRGBW-RS485 (SAVED (\d{1,3})|ERROR (?:ADDRESS|STORAGE))$/);
        if (!match) continue;
        const saved = Number(match[2]);
        if (!Number.isInteger(saved) || saved > 247 || (value !== null && saved !== value))
          throw new Error("Address unconfirmed");
        return saved;
      }
    }
  } finally {
    clearTimeout(timeout);
    await reader?.cancel().catch(() => {});
    reader?.releaseLock();
    writer?.releaseLock();
    await port.close();
  }
}

async function configure(value) {
  busy = true;
  update();
  report("Select the lamp’s USB port.");
  try {
    const saved = await withLampPort(port => exchange(port, value));
    disable.checked = saved === 0;
    input.value = saved ? String(saved) : "";
    const result = saved ? `Address ${saved} saved.` : "RS-485 disabled in saved settings.";
    report(value === null ? result : result + " Disconnect all power, including USB, then restart.");
  } catch (error) {
    if (error.name === "NotFoundError") report("No port selected.");
    else if (error instanceof PortBusyError) report(error.message, true);
    else report(value === null ? "No valid reply. Check the cable and install firmware 0.1.0 or later." :
      "Change unconfirmed. Read the saved address before connecting the bus.", true);
  } finally {
    busy = false;
    update();
  }
}

input.addEventListener("input", update);
disable.addEventListener("change", update);
read.addEventListener("click", () => configure(null));
save.addEventListener("click", () => configure(disable.checked ? 0 : Number(input.value)));
report(unavailable || "Changes take effect on the next restart.", !!unavailable);
update();
