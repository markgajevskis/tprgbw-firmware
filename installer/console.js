import { PortBusyError, usbUnavailable, withLampPort } from "./usb.js";
import { powerReader } from "./power.js";

const connection = document.querySelector("#connection");
const connect = document.querySelector("#connect");
const output = document.querySelector("#output");
const pause = document.querySelector("#pause");
const clear = document.querySelector("#clear");
const save = document.querySelector("#save");
const trimmed = document.querySelector("#trimmed");
const powerState = document.querySelector("#power-state");
const powerReading = document.querySelector("#power-reading");

const limit = 65536;
let log = "";
let paused = false;
let frame;
let session;
let readPower = powerReader();
let sample, displayed;

function showPower(force = false) {
  if (!force && displayed === sample) return;
  displayed = sample;
  const live = connection.dataset.state === "live";
  powerReading.hidden = !sample;
  powerState.removeAttribute("data-warning");
  if (!sample) {
    powerState.textContent = live ? "Waiting for a report…" : "Connect to check output";
    return;
  }
  const { mode, enabled, scale, override, requested, applied } = sample;
  const outputState = !enabled ? "Output inhibited" : mode === "BYPASSED" ? "Limiter bypassed" :
    mode === "ON" ? `Limited to ${scale.toFixed(1)}% of request` :
    applied.some(Boolean) ? "No reduction" : "Lights off";
  const label = paused ? "Paused" : live ? "Last report" : "Disconnected · last report";
  powerState.textContent = `${outputState} · ${label} ${sample.timeLabel}`;
  powerState.toggleAttribute("data-warning", !enabled || mode !== "OFF" || override);

  const watts = mw => `${(mw / 1000).toFixed(2)} W`;
  const limits = { ON: "On", OFF: "Off", HELD: "On · Off saved", DEBUG: "Off · debug build" };
  document.querySelector("#power-limit").textContent = limits[sample.auxLimit] || "Not reported";
  const source = sample.source === "USB" ? "USB" : enabled ? "AUX" : "AUX / Hi-Z";
  document.querySelector("#power-rail").textContent =
    source + (override || !sample.mv ? " · Unverified" : ` · ${(sample.mv / 1000).toFixed(2)}\u00a0V`);
  document.querySelector("#power-budget").textContent = mode === "BYPASSED" ? "Bypassed" : watts(sample.budget);
  document.querySelector("#power-demand").textContent = watts(sample.demand);
  document.querySelector("#power-output").textContent = watts(sample.estimate);
  // Keep the 100% label exclusive to the maximum PWM code.
  const duty = applied.map(value => value === 4095 ? "100%" : `${Math.min(99.9, 100 * value / 4095).toFixed(1)}%`);
  const values = [...requested, ...applied, ...duty];
  powerReading.querySelectorAll("td").forEach((cell, i) => { cell.textContent = values[i]; });
  document.querySelector("#power-note").textContent = [
    override && "Voltage checks are disabled.",
    sample.auxLimit === "OFF" && "The saved AUX rating is ignored. USB PD stays limited.",
    sample.auxLimit === "HELD" && "AUX limiting stays on while voltage checks are disabled.",
    mode === "BYPASSED" && sample.auxLimit !== "OFF" && "This firmware bypasses LED power limits.",
  ].filter(Boolean).join(" ");
}

function status(message, state = "idle") {
  connection.textContent = message;
  connection.dataset.state = state;
  output.dataset.hint = state === "live" ? "Waiting for lamp messages…" : "Connect to view new lamp messages.";
  connect.textContent = state === "live" ? "Disconnect" : "Connect";
  connect.disabled = state === "pending" || state === "unavailable";
  pause.disabled = state !== "live";
  showPower(true);
}

function render() {
  frame = undefined;
  if (paused) return;
  // Treat all device output as plain text, including anything resembling HTML.
  output.textContent = log;
  output.scrollTop = output.scrollHeight;
  showPower();
}

function append(text) {
  const measurement = readPower(text);
  if (measurement) sample = { ...measurement, timeLabel: new Date().toLocaleTimeString() };
  log += text.replaceAll("\r", "");
  if (log.length > limit) {
    // Drop partial lines on overflow, but also bound a stream without newlines.
    const start = log.length - limit;
    const newline = log.indexOf("\n", start - 1);
    log = log.slice(newline < 0 || newline === log.length - 1 ? start : newline + 1);
    trimmed.hidden = false;
  }
  clear.disabled = save.disabled = !log;
  if (!paused && frame === undefined) frame = requestAnimationFrame(render);
}

function clearLog() {
  log = "";
  sample = undefined;
  readPower = powerReader();
  showPower(true);
  output.textContent = "";
  trimmed.hidden = true;
  clear.disabled = save.disabled = true;
}

function setPaused(value) {
  if (value) render(); // Freeze the log and the power report at the same sample.
  paused = value;
  pause.textContent = paused ? "Resume" : "Pause";
  if (!paused) {
    cancelAnimationFrame(frame);
    render();
  }
}

async function monitor(port, signal) {
  if (signal.aborted) return;
  await port.open({ baudRate: 115200 });
  try {
    if (signal.aborted) return;
    const reader = port.readable.getReader();
    const decoder = new TextDecoder();
    let cancellation;
    function stop() {
      // Unblock a pending read even if the lamp is silent or has been unplugged.
      cancellation ??= reader.cancel().catch(() => {});
    }
    signal.addEventListener("abort", stop);
    port.addEventListener("disconnect", stop);
    clearLog();
    status("Connected", "live");
    try {
      while (!signal.aborted) {
        const { value, done } = await reader.read();
        if (done) break;
        append(decoder.decode(value, { stream: true }));
      }
    } catch {
      return "USB read interrupted. Reconnect to continue.";
    } finally {
      signal.removeEventListener("abort", stop);
      port.removeEventListener("disconnect", stop);
      await cancellation;
      reader.releaseLock();
      append(decoder.decode());
    }
  } finally {
    // Unplugging can close the device before the browser finishes cleanup.
    await port.close().catch(() => {});
  }
}

async function toggleConnection() {
  if (session) {
    status("Disconnecting…", "pending");
    session.abort();
    return;
  }

  session = new AbortController();
  status("Connecting…", "pending");
  try {
    const failure = await withLampPort(port => monitor(port, session.signal));
    if (session.signal.aborted) status("Disconnected");
    else status(failure || "Connection lost. Check the USB cable and reconnect.", "warning");
  } catch (error) {
    if (error instanceof PortBusyError) status(error.message, "warning");
    else if (error.name === "NotFoundError") status("No port selected");
    else status("Could not open the port. Close other serial tools and try again.", "warning");
  } finally {
    setPaused(false);
    session = undefined;
  }
}

function saveLog() {
  const link = document.createElement("a");
  link.href = URL.createObjectURL(new Blob([log], { type: "text/plain;charset=utf-8" }));
  link.download = `tprgbw-${new Date().toISOString().replaceAll(":", "-")}.log`;
  link.click();
  setTimeout(() => URL.revokeObjectURL(link.href), 1000);
}

const unavailable = usbUnavailable();
if (unavailable) {
  status(unavailable, "unavailable");
} else {
  status("Disconnected");
  connect.addEventListener("click", toggleConnection);
  pause.addEventListener("click", () => {
    setPaused(!paused);
    status(paused ? "Paused · still recording" : "Connected", "live");
  });
  clear.addEventListener("click", clearLog);
  save.addEventListener("click", saveLog);
  window.addEventListener("pagehide", () => session?.abort());
}
