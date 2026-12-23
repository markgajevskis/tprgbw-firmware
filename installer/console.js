import { PortBusyError, usbUnavailable, withLampPort } from "./usb.js";

const connection = document.querySelector("#connection");
const connect = document.querySelector("#connect");
const output = document.querySelector("#output");
const pause = document.querySelector("#pause");
const clear = document.querySelector("#clear");
const save = document.querySelector("#save");
const trimmed = document.querySelector("#trimmed");

const limit = 65536;
let log = "";
let paused = false;
let frame;
let session;

function status(message, state = "idle") {
  connection.textContent = message;
  connection.dataset.state = state;
  output.dataset.hint = state === "live" ? "Waiting for lamp messages…" : "Connect to view new lamp messages.";
  connect.textContent = state === "live" ? "Disconnect" : "Connect";
  connect.disabled = state === "pending" || state === "unavailable";
  pause.disabled = state !== "live";
}

function render() {
  frame = undefined;
  if (paused) return;
  // Treat all device output as plain text, including anything resembling HTML.
  output.textContent = log;
  output.scrollTop = output.scrollHeight;
}

function append(text) {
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
  output.textContent = "";
  trimmed.hidden = true;
  clear.disabled = save.disabled = true;
}

function setPaused(value) {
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
