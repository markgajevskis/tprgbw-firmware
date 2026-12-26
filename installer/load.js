import { PortBusyError, usbUnavailable, withLampPort } from "./usb.js";

const tool = document.querySelector("#load");
const get = id => tool.querySelector("#" + id);
const connect = get("read-load");
const start = get("start-load");
const stop = get("stop-load");
const save = get("save-load");
const changeLimit = get("change-limit");
const confirmLimit = get("confirm-limit");
const disableLimit = get("disable-limit");
const lab = get("lab-ready");
const cv = get("constant-voltage");
const amps = get("amps");
const aux = get("aux-amps");
const preview = get("load-preview");
const status = tool.querySelector("[role=status]");
const unavailable = usbUnavailable();
const entryFields = [amps, aux, cv, get("discard-load")];
let connected = false;
const errors = {
  VOLTAGE: "Check that AUX is supplying a steady 12 V. Discard readings if the voltage dropped.",
  DUTY: "A channel failed to reach full output. Discard the reading and check the lamp.",
  LIGHTS: "Turn both lights off before continuing.",
  BUSY: "The lamp is busy. Wait until updates and other operations finish.",
  STOPPED: "Test interrupted. Discard the reading. Check the supply, USB cable and other light controls.",
  BLOCKED: "Measurement unavailable. Check the voltage protection setting and firmware.",
  STORAGE: "Power settings unconfirmed. AUX output is off. Check the adapter and save its rating again.",
  EXPIRED: "Setup expired. Connect again to continue.",
  RETEST: "Run the full test again before saving a measurement.",
  RANGE: "Check both currents. Enter amps, using up to three decimal places.",
};

function report(text, error = false) {
  status.textContent = text;
  status.toggleAttribute("data-error", error);
}

function milliamps(field) {
  const value = field.value.trim().replace(",", ".");
  return /^\d{1,2}(?:\.\d{1,3})?$/.test(value) ? Math.round(Number(value) * 1000) : 0;
}

function display({ ma, rating, state, limit }) {
  get("load-record").hidden = false;
  const label = { ON: "On", OFF: "Off", HELD: "On · Off saved", UNCONFIRMED: "On · unverified", DEBUG: "Off · debug" };
  get("aux-limit").textContent = label[limit] || "Not reported";
  get("aux-limit").toggleAttribute("data-warning", limit !== "ON");
  const notes = {
    ON: state === "BLOCKED" ? "Restore voltage checks and use standard firmware to disable the AUX limit." :
      "The lamp scales output to the AUX rating when needed.",
    OFF: "AUX can run at full brightness regardless of the saved rating. USB PD stays limited.",
    HELD: "Off is saved. The lamp keeps limiting AUX while voltage checks are disabled.",
    UNCONFIRMED: "The lamp could not read the switch. Save On again before restarting.",
    DEBUG: "This development build bypasses limiting on both inputs.",
  };
  get("limit-note").textContent = notes[limit] || "Install firmware 0.1.3 or later to see and change the AUX limit.";
  changeLimit.hidden = !limit || limit === "DEBUG" || (limit === "ON" && ["BLOCKED", "UNKNOWN"].includes(state));
  changeLimit.textContent = limit === "ON" ? "Turn off AUX limit…" : "Turn on AUX limit";
  get("load-input").textContent = ma ? (ma / 1000).toFixed(3) + " A" : "Unmeasured";
  get("load-rating").textContent = rating ? (rating / 1000).toFixed(3) + " A" : "Off";
  get("reset-load").hidden = !ma;
  get("load-lab").hidden = state === "BLOCKED" || state === "UNKNOWN";
}

function stage(name) {
  connected = name !== "idle";
  for (const section of ["ready", "entry", "running", "disable"]) get("load-" + section).hidden = section !== name;
  connect.hidden = name === "running";
  connect.disabled = name === "busy" || !!unavailable;
  connect.classList.toggle("secondary", connected);
  connect.textContent = connected ? "Disconnect" : "Connect lamp";
  start.disabled = save.disabled = disableLimit.disabled = true;
  confirmLimit.checked = false;
  for (const field of entryFields) field.disabled = name !== "entry";
  lab.checked = cv.checked = false;
  amps.value = aux.value = preview.textContent = "";
}

// Hold one port and one session through the test and both entries. A new
// connection always starts with READ. There is no automatic retry of START.
async function setup(port) {
  await port.open({ baudRate: 115200 });
  let reader, writer, timeout, poll, expiry, pending, closing, saved;
  const listeners = new AbortController();
  const listen = (element, event, fn) => element.addEventListener(event, fn, { signal: listeners.signal });
  const id = String(crypto.getRandomValues(new Uint32Array(1))[0] % 100000000).padStart(8, "0");

  function finish(message, error = false) {
    if (closing) return;
    clearTimeout(poll);
    clearTimeout(expiry);
    clearTimeout(timeout);
    listeners.abort();
    stage("busy");
    if (error) get("load-record").hidden = true;
    report(message, error);
    closing = Promise.allSettled([reader.cancel(), writer.abort()]);
  }

  function lost() {
    if (pending === "READ") finish("No reply. Check the cable and install firmware 0.1.2 or later.", true);
    else if (["SAVE", "AUX", "RESET", "LIMIT"].includes(pending)) finish("Change unconfirmed. Reconnect and check the settings.", true);
    else finish("USB connection lost. Discard any test reading and reconnect.", true);
  }

  function send(op, ...values) {
    if (closing || (pending && op !== "CANCEL")) return;
    clearTimeout(timeout);
    clearTimeout(poll);
    clearTimeout(expiry);
    pending = op;
    timeout = setTimeout(lost, op === "POLL" ? 1000 : 5000);
    const line = ["TPRGBW-POWER", id, op, ...values].join(" ");
    writer.write(new TextEncoder().encode("\n" + line + "\n")).catch(lost);
  }

  function ready(message, error = false) {
    stage("ready");
    display(saved);
    report(message, error);
  }

  function validate() {
    const measuring = !get("load-measurement").hidden;
    const ma = measuring ? milliamps(amps) : saved.ma;
    const rating = milliamps(aux);
    const validLoad = !measuring || (ma >= 1750 && ma < 3000);
    const validAux = rating >= 250 && rating <= 16666;
    save.disabled = !!pending || !validLoad || !validAux || (measuring && !cv.checked);
    preview.textContent = "";
    preview.removeAttribute("data-error");
    if (!validLoad && amps.value) {
      preview.textContent = "Expected 1.750 to 2.999 A. Discard a reading at the 3 A limit.";
    } else if (!validAux && aux.value) {
      preview.textContent = "Enter the 12 V rating in amps, from 0.25 to 16.666.";
    } else if (validLoad && validAux && ["OFF", "DEBUG"].includes(saved.limit)) {
      preview.textContent = "The AUX limit is off. Saving the rating leaves it off.";
    } else if (validLoad && validAux && ma && saved.state !== "BLOCKED") {
      const percent = Math.min(100, 100 * (12 * rating - 2000) / (12 * ma - 2000));
      preview.textContent = "All channels on AUX · " + percent.toFixed(1) + "% output";
    } else if (rating > 3000 && validAux) preview.textContent = "The lamp uses up to 3 A.";
    preview.toggleAttribute("data-error", !!preview.textContent && (!validLoad || !validAux));
  }

  function entry(measurement) {
    stage("entry");
    get("load-measurement").hidden = !measurement;
    report(measurement ? "Test complete. Enter both currents within two minutes." :
      "Enter the continuous current rating of the everyday 12 V adapter.");
    (measurement ? amps : aux).focus();
  }

  function cancel() {
    stop.disabled = true;
    report("Stopping test…");
    send("CANCEL");
  }

  function receive(line) {
    // Firmware 0.1.2 has the current readings but no limiter field.
    const match = line.match(/TPRGBW-POWER (\d{8}) ([A-Z]+) ([A-Z]+) (DEFAULT|ACTIVE|BLOCKED|UNKNOWN) (\d{1,4}) (\d{1,5}) (\d{1,5}) (\d{1,4})(?: (ON|OFF|HELD|UNCONFIRMED|DEBUG))?$/);
    if (!match || match[1] !== id || match[2] !== pending || closing) return;
    const [, , op, result, state] = match;
    const [ma, rating, mv, remaining] = match.slice(5, 9).map(Number);
    const limit = match[9];
    clearTimeout(timeout);
    pending = null;
    expiry = setTimeout(() => finish(errors.EXPIRED, true), 120000);
    if (result === "RUN" && (op === "START" || op === "POLL")) {
      get("load-timer").textContent = Math.ceil(remaining / 1000) + " s left · " + (mv / 1000).toFixed(2) + " V";
      get("load-running").querySelector("progress").value = 8000 - remaining;
      report("Full brightness. Read the current on the lab supply.");
      if (document.hidden) cancel();
      else poll = setTimeout(() => send("POLL"), 300);
    } else if (result === "DONE" && op === "POLL") {
      entry(true);
    } else if (result !== "OK" && !(op === "READ" && result === "STORAGE")) {
      if (op === "LIMIT" && result === "STORAGE") finish("Could not verify the AUX limit. Reconnect and save On again before restarting.", true);
      else if (["EXPIRED", "STORAGE"].includes(result)) finish(errors[result], true);
      else if (op === "SAVE" || op === "AUX") {
        report(errors[result] || errors.RETEST, true);
        connect.disabled = false;
        for (const field of entryFields) field.disabled = false;
        validate();
      } else ready(errors[result] || "Check the lamp and reconnect.", true);
    } else if (op === "READ") {
      saved = { ma, rating, state, limit };
      if (state === "BLOCKED" || state === "UNKNOWN") ready(errors[state === "UNKNOWN" ? "STORAGE" : state], true);
      else ready("Connected · " + (mv / 1000).toFixed(2) + " V at the lamp");
    } else if (op === "CANCEL") {
      ready("Test cancelled. No settings changed.");
    } else if (op === "LIMIT") {
      const expected = saved.limit === "ON" ? "OFF" : "ON";
      if (limit !== expected || rating !== saved.rating || ma !== saved.ma) {
        finish("Change unconfirmed. Reconnect and check the AUX limit.", true);
        return;
      }
      display({ ma, rating, state, limit });
      finish(limit === "OFF" ? "AUX power limit turned off. USB PD stays limited." : "AUX power limit turned on.");
    } else {
      const expected = op === "RESET" ? 0 : op === "AUX" ? saved.ma : milliamps(amps);
      if (ma !== expected || rating !== (op === "RESET" ? saved.rating : milliamps(aux)) ||
          state === "UNKNOWN" || (op === "SAVE" && state !== "ACTIVE")) {
        finish("Change unconfirmed. Reconnect and check the settings.", true);
        return;
      }
      display({ ma, rating, state, limit });
      finish(op === "RESET" ? "Measurement cleared. AUX rating kept." : "Power settings saved on this lamp.");
    }
  }

  try {
    reader = port.readable.getReader();
    writer = port.writable.getWriter();
    listen(connect, "click", () => finish("Disconnected."));
    listen(changeLimit, "click", () => {
      if (saved.limit === "ON") {
        stage("disable");
        report("Turn both lights off before changing the limit.");
      } else {
        stage("busy");
        report("Turning on the AUX limit…");
        send("LIMIT", "ON");
      }
    });
    listen(confirmLimit, "change", () => { disableLimit.disabled = !confirmLimit.checked; });
    listen(get("cancel-limit"), "click", () => ready("No settings changed."));
    listen(disableLimit, "click", () => {
      if (!confirmLimit.checked || saved.limit !== "ON") return;
      stage("busy");
      report("Saving to lamp…");
      send("LIMIT", "OFF");
    });
    listen(lab, "change", () => { start.disabled = !lab.checked; });
    listen(start, "click", () => {
      if (!lab.checked || document.hidden) return;
      stage("running");
      stop.disabled = false;
      get("load-timer").textContent = "";
      get("load-running").querySelector("progress").value = 0;
      report("Checking the lamp…");
      send("START");
    });
    listen(stop, "click", cancel);
    listen(document, "visibilitychange", () => {
      if (document.hidden && !get("load-running").hidden && !stop.disabled) cancel();
    });
    listen(window, "pagehide", () => finish("Disconnected."));
    listen(get("edit-aux"), "click", () => entry(false));
    listen(get("discard-load"), "click", () => { stage("busy"); send("CANCEL"); });
    listen(get("reset-load"), "click", () => { stage("busy"); send("RESET"); });
    for (const field of [amps, aux, cv]) listen(field, "input", validate);
    listen(save, "click", () => {
      if (save.disabled) return;
      save.disabled = connect.disabled = true;
      for (const field of entryFields) field.disabled = true;
      report("Saving to lamp…");
      if (get("load-measurement").hidden) send("AUX", milliamps(aux));
      else send("SAVE", milliamps(amps), milliamps(aux));
    });
    report("Reading power settings…");
    send("READ");
    const decoder = new TextDecoder();
    let buffer = "";
    while (!closing) {
      const chunk = await reader.read();
      if (chunk.done) break;
      const lines = (buffer + decoder.decode(chunk.value, { stream: true })).split("\n");
      buffer = lines.pop().slice(-256);
      for (const line of lines) receive(line.replace(/\x1b\[[0-9;]*m/g, "").trim());
    }
    if (!closing) lost();
  } finally {
    listeners.abort();
    clearTimeout(timeout);
    clearTimeout(poll);
    clearTimeout(expiry);
    await closing;
    reader?.releaseLock();
    writer?.releaseLock();
    await port.close();
  }
}

connect.addEventListener("click", async () => {
  if (connected) return;
  stage("busy");
  get("load-record").hidden = true;
  report("Select the lamp’s USB port.");
  try {
    await withLampPort(setup);
  } catch (error) {
    if (error instanceof PortBusyError) report(error.message, true);
    else if (error.name === "NotFoundError") report("No port selected.");
    else report("Connection lost. Discard the reading and reconnect to check the settings.", true);
  } finally {
    stage("idle");
  }
});

stage("idle");
report(unavailable || "Connect over USB to read this lamp’s settings.", !!unavailable);
