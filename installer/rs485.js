import { withLampCommands, PortBusyError, usbUnavailable } from "./usb.js";

const tool = document.querySelector("#rs485");
const read = tool.querySelector("#read-address");
const save = tool.querySelector("#save-address");
const input = tool.querySelector("#address");
const disable = tool.querySelector("#disable-bus");
const status = tool.querySelector("[role=status]");
const record = tool.querySelector("#bus-record");
const details = tool.querySelector("#bus-details");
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

const states = {
  OFF: "Off", RUNNING: "Running", ADDRESS: "Storage error", PIN: "Pin error",
  UART: "UART error", TASK: "Task error",
};

function request(send, command) {
  const id = String(crypto.getRandomValues(new Uint32Array(1))[0] % 100000000).padStart(8, "0");
  return send(`TPRGBW-RS485 ${id} ${command}!`, line => {
    // Older lamps reject the tagged read. Never retry a timed-out write.
    if (command === "GET" && line.endsWith("TPRGBW-RS485 ERROR ADDRESS")) return null;
    const match = line.match(/TPRGBW-RS485 (\d{8}) (.*)$/);
    if (!match || match[1] !== id) return;
    const [kind, value, unit, state, ...numbers] = match[2].split(" ");
    const saved = value === "-" ? null : Number(value);
    const active = Number(unit);
    const [baud, requests, replies, errors, resyncs, attempts] = numbers.map(Number);
    if (kind !== "STATUS" || !Object.hasOwn(states, state) ||
        (value !== "-" && (!/^\d{1,3}$/.test(value) || saved > 247)) ||
        !/^\d{1,3}$/.test(unit) || active > 247 || numbers.length !== 6 ||
        numbers.some(n => !/^\d{1,10}$/.test(n) || Number(n) > 0xffffffff) ||
        (state === "RUNNING" ? !active || !baud : active || baud))
      throw new Error("Invalid lamp status");
    return { saved, active, state, baud, requests, replies, errors, resyncs, attempts };
  });
}

function legacy(send, command) {
  return send(`TPRGBW-RS485 ${command}`, line => {
    const match = line.match(/TPRGBW-RS485 (SAVED (\d{1,3})|ERROR (?:ADDRESS|STORAGE))$/);
    if (!match) return;
    if (!match[2] || Number(match[2]) > 247) throw new Error("Address unconfirmed");
    return Number(match[2]);
  });
}

function exchange(value) {
  return withLampCommands(async send => {
    const current = await request(send, "GET");
    if (current) return value === null ? current : request(send, `SET ${value}`);
    if (value !== null && await legacy(send, `SET ${value}`) !== value)
      throw new Error("Address unconfirmed");
    return { saved: await legacy(send, "GET") };
  });
}

function show(info, changed) {
  const { saved, active, state } = info;
  const field = (id, value) => { tool.querySelector("#" + id).textContent = String(value); };
  field("saved-address", saved === null ? "Unreadable" : saved || "Off");
  field("active-address", state ? active || "Off" : "Unknown");
  field("bus-state", states[state] || "Unknown");
  const failed = state && state !== "OFF" && state !== "RUNNING";
  tool.querySelector("#bus-state").toggleAttribute("data-error", !!failed);
  details.hidden = !state;
  if (state) {
    for (const key of ["baud", "requests", "replies", "errors", "resyncs", "attempts"])
      field("bus-" + key, key === "baud" && !info.baud ? "—" : info[key]);
  }
  record.hidden = false;
  disable.checked = saved === 0;
  input.value = saved ? String(saved) : "";
  const restart = "Disconnect all power, including USB, then restart.";
  if (saved === null) report("Cannot read the saved address. Check the lamp before changing it.", true);
  else if (failed) report(`RS-485 failed to start. ${restart}`, true);
  else if (!state) report((changed ? restart + " " : "") + "Firmware 0.1.4 or later shows bus diagnostics.");
  else if (saved !== active) report(`Change pending. ${restart}`);
  else report(saved ? "The saved address is active." : "RS-485 is disabled.");
}

async function configure(value) {
  busy = true;
  update();
  record.hidden = true;
  report("Select the lamp’s USB port.");
  try {
    const info = await exchange(value);
    if (value !== null && info.saved !== value) throw new Error("Address unconfirmed");
    show(info, value !== null);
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
