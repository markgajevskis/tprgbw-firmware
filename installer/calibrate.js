import { PortBusyError, usbUnavailable, withLampPort } from "./usb.js";

const panel = document.querySelector("#calibration");
const status = panel.querySelector("[role=status]");
const connect = panel.querySelector("#connect");
const read = panel.querySelector("#read");
const meter = panel.querySelector("#meter");
const preview = panel.querySelector("#preview");
const save = panel.querySelector("#save");
const restore = panel.querySelector("#restore");
const details = panel.querySelector("#adc-details");
const copy = panel.querySelector("#copy-readings");
const trim = panel.querySelector("#trim");
const warning = panel.querySelector("#guard-warning");
const options = panel.querySelector("#override-options");
const measured = panel.querySelector("#override-meter");
const confirmOverride = panel.querySelector("#confirm-override");
const override = panel.querySelector("#override");
const protect = panel.querySelector("#protect");
const errors = {
  AUX: "Power the lamp from 12 V AUX while USB is connected.",
  LIGHTS: "Turn off both lights in Home Assistant and read again.",
  ADC: "No voltage reading. Check the supply and the lamp log.",
  UNSTABLE: "The lamp couldn’t get a stable reading. Check the supply and review the ADC measurements.",
  STALE: "The lamp missed a sample. Wait a few seconds and read again.",
  CHANGED: "The voltage changed. Read again and check the meter.",
  RANGE: "Check the supply and meter reading. Correction is limited to ±5%.",
  BUSY: "The lamp is busy. Wait and read again.",
  EXPIRED: "This reading has expired. Read again before saving.",
  STORAGE: "Could not verify the setting. Restart the lamp and check the reading.",
  BLOCKED: "Turn both lights off, use 12 V AUX and read again before enabling the override.",
  ACTIVE: "Restore voltage checks before changing calibration.",
};

const volts = mv => `${(mv / 1000).toFixed(3)} V`;
const percent = ppm => `${ppm > 1000000 ? "+" : ""}${((ppm - 1000000) / 10000).toFixed(2)}%`;

if (navigator.clipboard) {
  copy.hidden = false;
  copy.addEventListener("click", async () => {
    const readings = Array.from(panel.querySelectorAll("dt"), label =>
      `${label.textContent}  ${label.nextElementSibling.textContent}`);
    if (!warning.hidden) readings.push(panel.querySelector("#guard-title").textContent);
    const mv = meterValue(measured) || meterValue(meter);
    if (mv) readings.push(`Meter  ${volts(mv)}`);
    try {
      await navigator.clipboard.writeText(readings.join("\n"));
      copy.textContent = "Copied";
    } catch {
      copy.textContent = "Select the readings to copy";
    }
    setTimeout(() => { copy.textContent = "Copy readings"; }, 2500);
  });
}

function report(message, error = false) {
  status.textContent = message;
  status.toggleAttribute("data-error", error);
}

function showReading(raw = 0, ppm = null) {
  panel.querySelector("#divider").textContent = raw ? volts(raw) : "—";
  panel.querySelector("#voltage").textContent = raw && ppm ? volts(Math.round(raw * ppm / 1000000)) : "—";
  panel.querySelector("#gain").textContent = ppm === null ? "—" : ppm ? percent(ppm) : "Invalid";
}

function showMeasurements({ low, high, average, code, check }, expand) {
  const pin = Math.round(average / 11);
  panel.querySelector("#rail-low").textContent = volts(low);
  panel.querySelector("#rail-high").textContent = volts(high);
  panel.querySelector("#rail-span").textContent = volts(high - low);
  panel.querySelector("#pin-main").textContent = volts(pin);
  panel.querySelector("#pin-check").textContent = check ? volts(check) : "—";
  panel.querySelector("#adc-code").textContent = String(code);
  details.hidden = false;
  details.open = expand;
}

function meterValue(input) {
  const value = input.value.trim().replace(",", ".");
  return /^\d{2}(\.\d{1,3})?$/.test(value) ? Math.round(Number(value) * 1000) : 0;
}

function checkCorrection(raw) {
  const mv = meterValue(meter);
  const ppm = raw ? Math.round(mv * 1000000 / raw) : 0;
  const inRange = mv >= 10800 && mv <= 13200;
  const valid = raw && inRange && ppm >= 950000 && ppm <= 1050000;
  save.disabled = !valid;
  preview.toggleAttribute("data-error", !!meter.value && !valid);
  if (meter.disabled) preview.textContent = "";
  else if (!inRange) preview.textContent = "Enter a value between 10.8 and 13.2 V.";
  else if (!valid) {
    preview.textContent = `This would need ${percent(ppm)}. The limit is ±5%. Check the voltage at the AUX input.`;
    if (!details.hidden) details.open = true;
  } else preview.textContent = `Proposed correction ${percent(ppm)}`;
  return valid ? mv : 0;
}

function checkOverride() {
  const mv = meterValue(measured);
  const valid = mv >= 10800 && mv <= 13200;
  const enabled = !options.hidden && !measured.disabled && valid && confirmOverride.checked;
  override.disabled = !enabled;
  panel.querySelector("#override-hint").textContent = measured.value && !valid ?
    "Outside 10.8–13.2 V. Leave voltage checks enabled." : "";
  return enabled ? mv : 0;
}

function showGuard(guard) {
  const active = guard === "ACTIVE";
  const unknown = guard === "UNKNOWN";
  warning.hidden = !(active || unknown);
  protect.disabled = warning.hidden;
  if (!warning.hidden) {
    trim.hidden = true;
    panel.querySelector("#guard-title").textContent = active ?
      "Voltage override saved" : "Stored setting unconfirmed";
    panel.querySelector("#guard-message").textContent = active ?
      "AUX and USB-C PD ignore the voltage sensor. This persists after restarts and updates." :
      "Voltage checks are on for now. Restore them again before restarting or changing supplies.";
  }
  if (guard === "READY") options.hidden = measured.disabled = confirmOverride.disabled = false;
}

function resetForm() {
  copy.textContent = "Copy readings";
  trim.hidden = false;
  warning.hidden = options.hidden = true;
  options.open = false;
  protect.disabled = measured.disabled = confirmOverride.disabled = true;
  measured.value = "";
  confirmOverride.checked = false;
  checkOverride();
  details.hidden = true;
  details.open = false;
  read.disabled = restore.disabled = meter.disabled = true;
  meter.value = "";
  checkCorrection(0);
  showReading();
}

async function calibrate(port) {
  await port.open({ baudRate: 115200 });
  let reader, writer, token, pending, timeout, expiry, closing;
  let raw = 0, measurements, guard;
  const listeners = new AbortController();
  const listen = (element, event, fn) => element.addEventListener(event, fn, { signal: listeners.signal });

  function stop(message = "Disconnected", error = false) {
    if (closing) return;
    report(message, error);
    connect.disabled = true;
    closing = Promise.allSettled([reader.cancel(), writer.abort()]);
  }

  function lost() {
    stop(pending && pending !== "READ" ? "Change unconfirmed. Reconnect and read again." :
      "Connection lost. Check the USB cable and reconnect.", true);
  }

  function request(op, mv = 0) {
    if (closing || pending) return;
    clearTimeout(expiry);
    pending = op;
    measurements = null;
    guard = null;
    protect.disabled = override.disabled = measured.disabled = confirmOverride.disabled = true;
    copy.disabled = true;
    if (op === "READ") token = String(crypto.getRandomValues(new Uint32Array(1))[0] % 100000000).padStart(8, "0");
    read.disabled = save.disabled = restore.disabled = meter.disabled = true;
    connect.disabled = op !== "READ";
    report(op === "READ" ? "Measuring the rail…" : "Checking and saving…");
    timeout = setTimeout(() => {
      if (op === "READ") stop("No reply. Check the USB port and install the latest firmware.", true);
      else lost();
    }, 5000);
    const command = op === "OVERRIDE" ? "OVERRIDE BOTH PERSIST" : op;
    const line = `\nTPRGBW-CAL ${token} ${command}${mv ? " " + mv : ""}\n`;
    writer.write(new TextEncoder().encode(line)).catch(lost);
  }

  function receive(line) {
    // The device also emits normal ESP-IDF logs. Accept only this request's reply.
    if (!pending || closing) return;
    const policy = line.match(/TPRGBW-GUARD (\d{8}) (READ|SAVE|RESET|OVERRIDE|PROTECT) (ACTIVE|UNKNOWN|NORMAL|READY)$/);
    if (policy && policy[1] === token && policy[2] === pending) {
      guard = policy[3];
      return;
    }
    // beta5+5 sends a separate diagnostic line. It cannot authorize a write.
    const data = line.match(/TPRGBW-ADC (\d{8}) (READ|SAVE) (\d{1,5}) (\d{1,5}) (\d{1,5}) (\d{1,4}) (\d{1,4})$/);
    if (data && data[1] === token && data[2] === pending) {
      const [low, average, high, code, check] = data.slice(3).map(Number);
      if (low > 0 && low <= average && average <= high && high <= 20900 && code > 0 && code < 4095 && check <= 1300)
        measurements = { low, average, high, code, check };
      return;
    }
    const match = line.match(/TPRGBW-CAL (\d{8}) (READ|SAVE|RESET|OVERRIDE|PROTECT) ([A-Z]+) (\d{1,5}) (\d{1,7})$/);
    if (!match || match[1] !== token || match[2] !== pending) return;
    const [, , op, result, base, gain] = match;
    clearTimeout(timeout);
    pending = null;
    raw = Number(base);
    const ppm = Number(gain);
    const ok = result === "OK";
    if ((ppm && (ppm < 950000 || ppm > 1050000)) ||
        (ok && (op === "READ" || op === "SAVE") && (raw < 10000 || raw > 14000))) {
      stop("Unexpected reply. Check the lamp firmware.", true);
      return;
    }
    if (ok && ((op === "OVERRIDE" && guard !== "ACTIVE") || (op === "PROTECT" && guard !== "NORMAL"))) {
      stop("Change unconfirmed. Reconnect and read again.", true);
      return;
    }
    resetForm();
    connect.disabled = read.disabled = false;
    showGuard(guard);
    showReading(measurements?.average ?? (ok ? raw : 0), ppm);
    // The two calibrated ranges have specified errors of ±23 and ±12 mV.
    const difference = measurements?.check ? Math.abs(Math.round(measurements.average / 11) - measurements.check) : 0;
    if (measurements) {
      showMeasurements(measurements, !ok || difference > 35);
      copy.disabled = false;
    }
    // Each write consumes the preview. Require a new read for another change.
    restore.disabled = trim.hidden || op !== "READ" || ppm === 1000000;
    meter.disabled = trim.hidden || op !== "READ" || !ok || !ppm;
    if (op === "READ" && !ok && restore.disabled) trim.hidden = true;
    if (!meter.disabled) checkCorrection(raw);
    if (!restore.disabled || !meter.disabled || !options.hidden) {
      expiry = setTimeout(() => {
        resetForm();
        report(errors.EXPIRED, true);
      }, 120000);
    }
    if (guard === "UNKNOWN") report("Could not verify the saved override. Retry restoring voltage checks.", true);
    else if (guard === "ACTIVE") report(op === "OVERRIDE" && ok ?
      "Saved on this lamp. Start at low brightness in Home Assistant." : "Connected. Voltage checks are off.");
    else if (op === "PROTECT" && ok) report("Voltage checks restored. Read again to verify.");
    else if (op === "OVERRIDE" && !ok) report(result === "STORAGE" ?
      "Override not saved. Read again and check the lamp log." : errors[result] || errors.BLOCKED, true);
    else if (result === "UNSTABLE" && measurements) {
      report(`The rail reading varied by ${volts(measurements.high - measurements.low)}. The limit is 0.220 V. Check the readings below and retry.`, true);
    } else if (result === "RANGE" && op === "READ") {
      const variation = measurements ? ` It varied by ${volts(measurements.high - measurements.low)}.` : "";
      report(`Rail reading outside 10–14 V.${variation} Check the voltage at the AUX input.`, true);
    } else if (!ok) report(errors[result] || "Read again to check the lamp.", true);
    else if (!ppm) report("Invalid stored correction. Restore the default.", true);
    else if (op === "SAVE") report("Calibration saved. Read again to verify.");
    else if (op === "RESET") report("Default restored. Read again to verify.");
    else if (difference > 35) report(`The GPIO0 readings differ by ${volts(difference)}. Check the supply and copy the readings for troubleshooting.`, true);
    else report("Connected. Enter the meter reading within two minutes.");
  }

  try {
    reader = port.readable.getReader();
    writer = port.writable.getWriter();
    connect.textContent = "Disconnect";
    listen(connect, "click", () => stop(guard === "ACTIVE" ?
      "Disconnected. The saved voltage override remains active." : "Disconnected"));
    listen(port, "disconnect", lost);
    listen(window, "pagehide", () => stop());
    listen(read, "click", () => request("READ"));
    listen(meter, "input", () => checkCorrection(raw));
    listen(save, "click", () => {
      const mv = checkCorrection(raw);
      if (mv) request("SAVE", mv);
    });
    listen(restore, "click", () => request("RESET"));
    listen(measured, "input", () => {
      confirmOverride.checked = false;
      checkOverride();
    });
    listen(confirmOverride, "change", checkOverride);
    listen(override, "click", () => {
      const mv = checkOverride();
      if (mv && guard === "READY") request("OVERRIDE", mv);
    });
    listen(protect, "click", () => request("PROTECT"));
    request("READ");
    const decoder = new TextDecoder();
    let buffer = "";
    while (!closing) {
      const { value, done } = await reader.read();
      if (done) break;
      const lines = (buffer + decoder.decode(value, { stream: true })).split("\n");
      buffer = lines.pop().slice(-256);
      for (const line of lines) receive(line.trimEnd());
    }
    if (!closing) lost();
  } catch {
    if (reader && writer) lost();
    else report("Could not read the USB port. Close other serial tools.", true);
  } finally {
    clearTimeout(timeout);
    clearTimeout(expiry);
    listeners.abort();
    await closing;
    reader?.releaseLock();
    writer?.releaseLock();
    await port.close().catch(() => {});
  }
}

async function start() {
  connect.removeEventListener("click", start);
  resetForm();
  connect.disabled = true;
  report("Choose the lamp’s USB port.");
  try {
    await withLampPort(calibrate);
  } catch (error) {
    if (error instanceof PortBusyError) report(error.message, true);
    else if (error.name === "NotFoundError") report("No port selected.");
    else report("Could not open the port. Close other serial tools and reconnect USB.", true);
  } finally {
    resetForm();
    connect.textContent = "Connect";
    connect.disabled = false;
    connect.addEventListener("click", start);
  }
}

const unavailable = usbUnavailable();
report(unavailable || "Connect to read the current voltage and correction.");
if (!unavailable) {
  connect.disabled = false;
  connect.addEventListener("click", start);
}
