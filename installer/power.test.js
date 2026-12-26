import assert from "node:assert/strict";
import test from "node:test";
import { powerReader } from "./power.js";

const rail = "I (1200) board: rail=12001mV raw_rail=12001mV gain_ppm=1000000 gpio0=1091mV adc_code=2071 mux=AUX/HiZ PD=unavailable outputs=enabled\r\n";
const cap = "I (1200) board: LED cap=ON budget=22000mW requested=47900mW estimate=21991mW scale=45.9% temperature=2400 centi-C (invalid=-32768)\r\n";
const pwm = "I (1210) board: PWM requested=4095/4095/4095/4095 applied=1880/1880/1880/1880\r\n";

test("USB chunks, colour escapes and interleaved logs yield a single complete report", () => {
  const read = powerReader();
  const stream = "\x1b[0;32m" + rail.trimEnd() + "\x1b[0m\r\nI (1200) usb_pd: ready\n" + cap + pwm;
  for (const byte of stream.slice(0, -1)) assert.equal(read(byte), undefined);
  assert.deepEqual(read("\n"), {
    time: 1200, mv: 12001, source: "AUX/HiZ", enabled: true, override: false,
    mode: "ON", budget: 22000, demand: 47900, estimate: 21991, scale: 45.9, auxLimit: undefined,
    requested: [4095, 4095, 4095, 4095], applied: [1880, 1880, 1880, 1880],
  });
});

test("AUX switch is independent of whether the current output is reduced", () => {
  const read = powerReader();
  for (const limit of ["ON", "OFF", "HELD", "DEBUG"]) {
    const report = read(rail + cap.replace(" temperature", " aux_limit=" + limit + " temperature") + pwm);
    assert.equal(report.auxLimit, limit);
  }
});

test("drop partial, mixed, out-of-range and pre-reboot telemetry", () => {
  for (const lines of [
    cap + pwm, rail + pwm, rail + cap + rail + pwm,
    rail + cap + pwm.replace("1210", "12100"), rail + cap + pwm.replace("1210", "20"),
    rail + cap + pwm.replace("4095", "4096"), rail + cap + pwm.replace("4095", "1200"),
    rail + cap + pwm.replace("1880/", ""), rail + cap + pwm.trim(),
  ]) assert.equal(powerReader()(lines), undefined);
});

test("a debug bypass and a saved voltage override are distinct", () => {
  const legacy = "I (1200) board: rail=12001mV (voltage check disabled) mux=AUX/HiZ PD=unavailable outputs=enabled\n";
  const bypass = cap.replace("cap=ON", "cap=BYPASSED").replace("21991", "47900").replace("45.9", "100.0");
  const full = pwm.replaceAll("1880", "4095");
  const read = powerReader();
  const old = read(legacy + bypass + full);
  assert.equal(old.mode, "BYPASSED");
  assert(old.override);
  const current = read(rail.replace(" raw_rail", " (saved voltage override) raw_rail") + cap + pwm);
  assert.equal(current.mode, "ON");
  assert(current.override);
});
