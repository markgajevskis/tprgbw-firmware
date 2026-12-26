// Read the three lines printed by one iteration of board_task. The console
// keeps its original log, including fragments and ANSI colours, for download.
export function powerReader() {
  let tail = "", rail, cap;

  function readLine(line) {
    const message = line.replace(/\x1b\[[\d;]*m/g, "").match(/^I \((\d+)\) board: (.*)$/);
    if (!message) return;
    const [, time, body] = message;
    if (body.startsWith("rail=")) {
      cap = undefined;
      const match = body.match(/^rail=(\d{1,5})mV\b.* mux=(AUX\/HiZ|USB) PD=\w+ outputs=(enabled|inhibited)$/);
      rail = match && {
        time: Number(time), mv: Number(match[1]), source: match[2], enabled: match[3] === "enabled",
        override: /voltage override|voltage check disabled/.test(body),
      };
      return;
    }
    // A partial USB read or a restart must never join two different reports.
    if (!rail || Number(time) < rail.time || Number(time) - rail.time > 100) {
      rail = undefined;
      return;
    }
    if (body.startsWith("LED cap=")) {
      cap = body.match(/^LED cap=(ON|OFF|BYPASSED) budget=(\d{1,6})mW requested=(\d{1,6})mW estimate=(\d{1,6})mW scale=(\d{1,3}\.\d)%(?: aux_limit=(ON|OFF|HELD|DEBUG)\b)?/);
      return;
    }
    if (!body.startsWith("PWM requested=")) return;
    const sample = rail;
    rail = undefined;
    const pwm = body.match(/^PWM requested=(\d{1,4}(?:\/\d{1,4}){3}) applied=(\d{1,4}(?:\/\d{1,4}){3})$/);
    if (!cap || !pwm) return;
    const requested = pwm[1].split("/").map(Number);
    const applied = pwm[2].split("/").map(Number);
    if (requested.some((v, i) => v > 4095 || applied[i] > v) || Number(cap[5]) > 100) return;
    return {
      ...sample, mode: cap[1], budget: Number(cap[2]), demand: Number(cap[3]),
      estimate: Number(cap[4]), scale: Number(cap[5]), auxLimit: cap[6], requested, applied,
    };
  }

  return function read(text) {
    const lines = (tail + text).split("\n");
    tail = lines.pop().slice(-512);
    let last;
    for (const line of lines) last = readLine(line.trimEnd()) ?? last;
    return last;
  };
}
