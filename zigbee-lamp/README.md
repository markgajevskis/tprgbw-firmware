# TPRGBW firmware reference

The v0.2 and v0.3 controllers use the same **ESP32-C6** firmware and
4 MB flash layout. The v0.3 change is limited to the ESD diode wiring.
The reference board uses an ESP32-C6FH4, chip revision 0.0.
ESP32-C61 is not a supported target.

[Build and sign](OTA_DEVELOPMENT.md) · [Startup diagrams](STARTUP_FLOW.md)
· [USB recovery](OTA.md#one-time-usb-migration) · [Modbus RTU](MODBUS.md)
· [Release guide](../RELEASING.md)

## Home Assistant controls

One mains-powered Zigbee router exposes three endpoints. The manufacturer
is `TPRGBW`. From beta5+3, the Basic cluster reports the hardware revision
selected during USB installation on every endpoint.

| Board revision | Model identifier | HWVersion (`0x0003`) |
| --- | --- | --- |
| v0.3 (latest) | `TPRGBW HW v0.3` | 3 |
| v0.2 | `TPRGBW HW v0.2` | 2 |
| Missing or invalid record | `TPRGBW HW unknown` | 0 |

The original `TPRGBW v0.2` identifier was shared by both revisions and may
remain cached in ZHA. Use a Home Assistant device label for existing lamps.
The ESD change cannot be detected from the chip or firmware version.

| Endpoint | Standard HA device | Controls | Output |
| --- | --- | --- | --- |
| 10 | Color dimmable light (0x0102) | On/off, brightness, XY color | RGB |
| 11 | Dimmable light (0x0101) | On/off, brightness | White |
| 12 | Temperature sensor (0x0302) | Board temperature | TC1047A / GPIO1 |

Endpoint 10 also exposes the OTA Upgrade client (output cluster `0x0019`).
One Home Assistant update covers all endpoints on the board.

RGB and white operate independently. White is a single fixed-color channel;
there is no color-temperature slider. The RGB endpoint advertises XY support
explicitly. HA converts its color picker to XY. RGB uses Home Assistant's nominal Wide RGB D65
primaries. The attached LEDs have not been optically calibrated.

The application samples the stack's actual attributes every ~40–60 ms, so
level/color transitions and scene recalls reach PWM without depending on
per-step callbacks. Standard clusters handle commands, scenes, groups, and
coordinator-configured reporting. SDK 2.0.5 handles repeated
On commands directly. An attribute read error suppresses only the affected
light. A requested on-state can remain visible in HA while the physical output
is inhibited by the power checks.

## Pins and indicators

GPIO numbers below are ESP GPIO numbers, not module pad numbers.

| Function | GPIO / connection |
| --- | --- |
| Red | 20 / Q8 / J10 |
| Green | 21 / Q9 / J9 |
| Blue | 22 / Q10 / J8 |
| White | 23 / Q11 / J2 |
| STAT | 15 / D5, active high |
| CONN | 14 / D4, active high |
| PAIR | 6 / SW3, active low, external pull-up |
| RS-485 TX / RX / DE | 18 / 19 / 7, UART1, U3 half duplex, J4 pins 3 (A) and 4 (B) |
| PD I2C SDA / SCL | 3 / 4, address 0x28, 100 kHz |
| PD ALERT | 2, active low |
| Power-mux status | 5, high AUX/Hi-Z, low USB |
| Rail ADC | 0 / ADC1 channel 0, R9 100k + R10 10k divider |
| Temperature ADC | 1 / ADC1 channel 1, TC1047A via R40/C1 |

PWM is 4 kHz, 12-bit, active high for the four low-side MOSFETs. All outputs
are initialized off. GPIO8 is a pulled-up strap, not an addressable LED.

- **CONN solid:** coordinator recently answered a unicast probe. This checks the Zigbee path, not the HA application itself.
- **CONN briefly off twice every two seconds** indicates a connected lamp
  downloading, applying or confirming an update on beta5+7 or later.
- **CONN blinking at 2 Hz:** commissioning, checking reachability, or recovering the network.
- **CONN off:** startup, unpaired/idle, or no active neighbor links.
- **STAT brief flash every 2 seconds:** running, lamp power available.
- **STAT blinking at 2 Hz:** lamp power inhibited (including USB 5 V only).
- **STAT double flash every 2 seconds:** PD fault while USB is selected.
- **STAT four short flashes every 2 seconds** indicate a saved voltage override
  while the firmware allows LED output. This takes priority over USB events.
- **Both blinking at 5 Hz:** Zigbee Identify or a PAIR hold past five seconds.
- **STAT USB event (also on AUX), for 10 seconds:** rapid 5 Hz blinking while
  negotiating; three short flashes per two seconds for success; two longer
  flashes per two seconds for failure/no usable lamp contract. Then normal
  power status resumes. Identify and PAIR hold indications take priority.

PAIR is debounced for 40 ms. A short press starts or extends the 180-second
join window on a factory-new lamp. With a saved network it leaves the credentials
alone. Hold PAIR for five seconds to deliberately clear Zigbee pairing. A joined
lamp leaves using the stack's local reset procedure and starts pairing again.
If rejoin is failing before startup completes, or the local leave does not
complete within 15 seconds, the same hold requests a Zigbee dataset reset and
restart. This waits for any PD maintenance in progress. Ordinary reboots and
connectivity failures do not request a reset. After a normal network removal
from HA the lamp stays idle until PAIR or a factory-new boot.

## USB PD and power

Before any source offers are known, the firmware programs a volatile profile
with one fixed 5 V / 500 mA PDO and PPS disabled. The preferred lamp contract is **12 V / up to 3 A (36 W)**. The manager reads the
source PDOs and selects the highest usable voltage in 9–12 V, then the largest
power at that voltage, with a 3 A ceiling. It supports fixed PDOs and SPR PPS;
variable/battery/AVS offers are ignored. A lower-current 12 V offer is preferred
to 9 V. Higher source voltages are never deliberately selected: the strips are
connected directly to the supply and the mux OVP is designed for a 12 V rail.
At 9 V the strips may be dimmer or show color shifts. A source offering only
5 V plus 15/20 V powers the MCU at 5 V with the strips off.

The selected power is rounded down to the STUSB4531's representable PDP steps
(0.5 W through 10 W; 1 W above it). PPS current is also rounded down to 50 mA.
The LED budget uses the **actual accepted contract**, never the PSU nameplate.
For example, 12 V / 1.67 A selects a 20 W sink profile; the resulting contract
may be 1.66 A after current quantization.

Configure **TPRGBW power and temperature** with `idf.py menuconfig` and rebuild.
Check the active configuration before flashing. Local settings take precedence
over these defaults.

| Setting | Default | Meaning |
| --- | --- | --- |
| DISABLE_VOLTAGE_CHECK | Off | Ignore divider readings for AUX and USB PD LEDs during debugging |
| DISABLE_LED_LIMITS | Off | Bypass RGBW power scaling on both AUX and USB PD |
| LED_CAP_MW | 30000 | Combined LED cap before calibration |
| LAB_CALIBRATION | On | Timed full-duty test and measured power profile for the standard lamp |
| COMBINED_FULL_MW | 0 | Optional fixed full-duty bound. Leave at zero for per-lamp USB calibration |
| AUX_POWER_MW | 24000 | AUX PSU input rating (12 V / 2 A); board reserve is subtracted |
| BOARD_RESERVE_MW | 2000 | Reserve for MCU, regulator and other board loads |
| PD_UTILIZATION_PERCENT | 90 | Fraction of negotiated input power available before reserve |
| RED_MW / GREEN_MW / BLUE_MW / WHITE_MW | 9600 / 10200 / 9100 / 19000 | Provisional full-duty power bounds including calibration headroom |
| TEMP_OFFSET_CENTI_C | 0 | Temperature calibration offset in 0.01 °C |

For a different 12 V adapter, use **Change AUX rating only** in the
[USB power settings](../docs/load.rst). Turn both lights off first.
The firmware uses the saved continuous current rating in preference to
the older `lamp_settings/aux_power_mw` setting and the build default.
A damaged record inhibits AUX output. If NVS fails to initialize,
the board keeps PWM off and logs the error without erasing any data.

From 0.1.3, **AUX power limit** in the [USB power settings](../docs/load.rst)
defaults to **On**. Only turn it off with a 12 V supply verified for the
full load. Both lights must be off. The USB handler verifies a separate
`lamp_settings/aux_limit_v1` entry. A missing or unreadable entry keeps
limiting active. The switch survives restarts, calibration changes and
updates. It bypasses the LED cap and adapter rating on AUX only. A zero
budget, disabled channels, voltage checks, fault holds, maintenance
shutdown and the USB PD budget still apply. The voltage override suspends
the bypass until voltage checks resume.

The console reports the switch as `aux_limit=ON`, `OFF` or `HELD` (Off saved
with voltage checks disabled). The separate `LED cap` field reports the
current output, with `BYPASSED` for unscaled AUX operation.

For a development build that bypasses both sources, enable
**Disable LED power limiting on AUX and USB PD**
in the same menu, save, rebuild and flash. Logs show `LED cap=BYPASSED`
and the displayed budget is informational. The combined cap (even if set to
zero), AUX wattage, reserve and PD utilization no longer scale PWM. Zero
source or channel ratings still inhibit output. Voltage checks, PD negotiation
and maintenance shutdown remain active.

**Check the load before enabling this option.** The configured full-duty
RGBW estimates total 47.9 W at 12 V. This exceeds the firmware's maximum
36 W PD request. Bypassing PWM scaling does not increase the negotiated current.

Logs explicitly show `LED cap=ON/OFF`, the estimated requested/applied mW,
and the approximate common PWM scale. A separate line shows requested/applied
R/G/B/W duties. Logs appear on cap/output-state changes, at most twice per second
for changing demand/budget, and every ten seconds when steady. `outputs=inhibited`
with `cap=OFF scale=0.0%` means power gating, not active budget scaling. Compare
these entries with `rail=...mV` to distinguish software limiting from voltage sag.

The individual 100% supply-current readings were R=0.725 A, G=0.767 A,
B=0.687 A, W=1.4 A at approximately 11.75 V, with 0.03 A board baseline.
Beta4 subtracts the baseline, expresses the current at nominal 12 V, adds
15% headroom and rounds upward to 100 mW. This yields the defaults above.
These are **provisional estimates**, not precise measurements at 12 V: strip
current also changes with voltage and temperature. Verify at a stable 12 V
for final calibration; adjust per-channel ratings when changing strips.
The weighted per-channel total controls the power cap.

With the default ratings, RGB neutral white alone estimates about 28.9 W and
white alone 19 W. RGB plus white estimates about 47.9 W. All-four-full therefore
must be scaled even with a 12 V/3 A PD contract. Common scaling preserves hue
and RGB:white proportions. HA continues to display requested brightness.

### Per-lamp LED load

In the serial console, expand **LED power** to compare the requested and
applied PWM values. The maximum is 4095. A 100% setting in Home Assistant
can still produce lower duties. The console reads the existing log stream.

The [USB power tool](../docs/load.rst) introduced in 0.1.2 drives the original RGBW
assembly at full duty for eight seconds. Supply AUX from a regulated
12 V lab supply with a 3 A current limit. The lamp checks the rail and
PWM. Only the operator can verify constant voltage operation and read
the total input current.

The board requires 200 ms of stable AUX at 11.7–12.3 V. Maintenance,
updates, Identify, a voltage override and active light requests block
the test. A bad sample, a changed source, a light command, a failed
PWM readback or a 1.2 s gap in USB polls ends the test. The timer never
extends. The test leaves the Zigbee and Modbus light states untouched.

Enter the highest steady input reading and the everyday adapter rating
within two minutes. A reading at the 3 A current limit is ambiguous.
The lower bound of 1.750 A covers the 19 W white channel estimate plus
the 2 W board reserve. A single verified NVS write stores both currents
in `lamp_settings/led_load_v2`. Clearing the measurement keeps the
adapter rating. Repeat the test after replacing strips. Earlier firmware
ignores this record, so check the supply before a USB downgrade.

For a **2.800 A** measurement, total input is 33.6 W. Subtracting the
2 W board reserve leaves a 31.6 W LED estimate at full duty. The same
reserve comes out of the supply budget. For mixed levels the limiter
uses the smaller of the weighted channel sum and the highest duty
fraction times 31.6 W. All channels scale by the same factor.

| Source | LED budget after calibration | Default full RGBW | With 2.800 A measured |
| --- | ---: | ---: | ---: |
| 12 V / 1.5 A AUX | 16 W | 33.4% | 50.6% |
| 12 V / 2 A AUX | 22 W | 45.9% | 69.6% |
| 12 V / 3 A AUX | 34 W | 62.6% | 100% |
| 12 V / 3 A USB PD | 34 W | 62.6% | 100% |

The calibrated profile allows up to 36 W total input on AUX or on a
settled, fault-free 12 V / 3 A PD contract. Other PD contracts retain
90% utilization and the 30 W LED ceiling. The voltage override or a
rail above 12.3 V suspends the measured profile. With limiting enabled, the AUX rating still
applies. Custom channel ratings or a fixed combined bound disable the
lab test at build time.

### Colour and power scaling

For XY color, the firmware uses the inverse of Home Assistant's Wide RGB D65 matrix,
matching [HA's color conversion](https://github.com/home-assistant/core/blob/dev/homeassistant/util/color.py).
The previous sRGB matrix decoded HA neutral white as 100%/86.7%/86.7% before
power limiting. The corrected result is about 100%/99.77%/99.77%: HA rounds XY
to three decimals, followed by Zigbee quantization. HA RGB 255/254/254 gives
roughly 100%/99%/99%. PWM represents linear intensity; gamma-encoded RGB
components are not duty percentages. The color gamut is nominal for HA
interoperability, not an optical calibration of the strip primaries.

Without calibration, PD allows 90% of the negotiated input power less
the 2 W reserve, with a 30 W LED ceiling. A 20 W contract therefore
allows about 16 W for LEDs. The default 24 W AUX supply permits 22 W.
A zero AUX rating inhibits AUX output. Estimates conservatively use
12 V channel ratings at lower voltages. There is **no current sensor**: this
limits estimated average PWM power, not instantaneous PWM pulse current or
short-circuit current. Validate the settings with the actual strips and supply.

Output enable requires 200 ms on the same source and nominal voltage. A missing
sample for 100 ms restarts that interval. Default voltage limits are 10.8–13.2 V on
AUX, or within ±10% of an accepted 9–12 V PD contract. PD status must be under
500 ms old with no capability mismatch, thermal fault, or invalid VBUS/path.
At 5 V the MCU and programming interface operate while all strip outputs are
inhibited. ADC failure also inhibits outputs.

With voltage checks active, a reading outside the window while the strips
are lit cuts output immediately. From beta5+9, a voltage trip or the loss
of the selected input under load pauses use of that input for two seconds.
A second trip on the same input within ten seconds holds it off even if
the unloaded voltage recovers. The other input can still qualify in 200 ms.
Switch off both lights in Home Assistant to clear the hold. Check the cable
and supply before trying a lower brightness. Restarting or changing the
calibration or override also clears the hold. Power limits still apply.

### Rail voltage calibration

From beta5+4, open **Help → The voltage reading looks wrong** in the USB
guide. Turn both lights off, keep the regulated 12 V AUX supply connected
and use USB for data. Measure the DC voltage at the lamp's AUX input to
account for cable drop. With both lights off, the supply's low-voltage
output is also a useful reference.
Use **Read again** to check the result after saving. **Restore default**
removes the correction and also works on USB power alone with both lights off.

The board converts ADC1 channel 0 at 6 dB with ESP-IDF curve fitting, then
multiplies by 11 for R9/R10. The log shows the original code as `adc_code`,
the pin voltage as `gpio0`, the rail estimate as `raw_rail` and the corrected
value as `rail`. On a 12 V rail the expected pin voltage is 1.091 V.

From beta5+5, each USB measurement takes 32 distinct bursts of 16 conversions.
The first conversion after a range change is excluded from the burst average.
The board averages codes before curve fitting. A second curve at 2.5 dB
provides a comparison on the same pin. Only the 6 dB result enters the
correction calculation. Normal power checks continue to use individual
6 dB readings, including during calibration.

**ADC measurements** shows the range of the 32 uncorrected rail readings.
The lamp rejects variation above 220 mV, a sampling gap of 100 ms or more,
and drift above 60 mV between preview and save. With a steady meter reading,
compare the voltage across R10 with both pin estimates. A discrepancy on one
range points to a range-dependent conversion error. If both estimates differ
from the meter, check GPIO0, ground and noise at the pin before adjusting gain.

The correction is `meter_mV / raw_rail_mV`, stored as a multiplier in parts
per million in the `lamp_settings` NVS namespace under `rail_ppm_v1`.
The default is 1,000,000. The allowed range is 950,000 to 1,050,000.
The USB installer and signed OTA updates preserve this setting. If a stored
value is unreadable or out of range, the normal voltage check inhibits output
until the setting is restored.

PD controller maintenance additionally requires the uncorrected rail to pass
the AUX check. Calibration leaves power budgets and PD negotiation unchanged.

### Saved voltage override

Beta5+6 adds a per-lamp override for a faulty voltage sensor. It is off by
default. With the override on, the lamp cannot use GPIO0 to detect an
unsafe LED supply. A high TPS2121 status signal can mean either AUX or
[both inputs invalid](https://www.ti.com/lit/ds/symlink/tps2121.pdf#page=18).
Confirm steady 12 V at the lamp's AUX input with a meter before enabling it.
Repair any actual supply fluctuation first.

On the USB calibration page, turn off both lights, connect 12 V AUX and
choose **Read again**. Expand **Voltage check override**, enter the meter
reading, confirm both inputs and choose **Save override**. The meter value
is a confirmation only. Existing calibration stays intact. The board keeps
reporting the measured ADC values and marks the override in the console.

The override skips the LED voltage window for both AUX and USB-C PD.
USB requires a fresh, fault-free 9–12 V contract. Both sources retain
the 200 ms qualification interval, LED budget and maintenance shutdown.
The firmware blocks PD startup NVM repair and automatic port recovery
while the override is active.

Only the USB command handler can change `lamp_settings/rail_bypass_v1`.
It requires a fresh preview, an uninterrupted AUX selection and confirmed
PWM shutdown to enable. The setting survives power cycles, Zigbee resets,
USB installs and OTA updates. Old versions ignore the key. A subsequent
upgrade can apply it again. Choose **Restore voltage checks** before
changing supplies or handing over the lamp. This works even on computer
power with a failed sensor and does not erase the calibration.

### Divider debugging

For divider debugging, open `idf.py menuconfig` → **TPRGBW power and temperature**
→ **Disable PSU voltage checking (debug only)**, then rebuild and flash.
Verify the actual supply independently before enabling this option.
The boot warning and recurring rail logs flag the bypass. Missing or incorrect
divider readings no longer inhibit AUX or USB LEDs. USB still requires a valid
9–12 V PD contract. Power limit settings and temperature sensing are unchanged.
The one-time STUSB4531 startup profile repair waits until voltage checking is
restored and AUX power can be verified.

STUSB4531 VDD is fed from USB VBUS and may be absent on AUX. One task owns
I2C, verifies/reloads the volatile profile, and consumes read-to-clear events.
Logs include the pre-configuration RAM profile/contract (to diagnose cold start),
every source PDO, selected profile, contract, raw PE/Type-C state,
CC/VBUS/fault flags, STAT PD event selection, and LED power budget.

From beta5+9, if a usable higher voltage was offered but the contract
stays at 5 V, the controller retries Get_Source_Cap up to three times at
five-second intervals. This works on USB alone. It leaves VBUS connected.
After a 20-second stall, Type-C port recovery requires verified AUX power
and is limited to once per minute. Ordinary 5 V-only sources and hosts
without PDOs are left alone.
Disabling the rail check also disables disruptive automatic port recovery.

### USB-C cold start

Test a new board on regulated 12 V / 2 A AUX first. Before the ESP32-C6
boots, the STUSB4531 can negotiate using its own stored profile. On one
v0.2 board, a 65 W charger supplied 20 V at startup. The TPS2121 blocked
the input and the MCU could not start. If both indicators stay dark,
disconnect USB-C and use AUX alone. A USB firmware installation by itself
does not replace the PD controller's stored profile.

**Board builders.** The verified startup profile requests fixed 5 V / 500 mA
only, with PPS and variable modes disabled. This lets the MCU start before
selecting a 9–12 V runtime contract. Check the actual board before relying
on USB-C alone. The PCB revision does not identify the stored profile.

On a bench with the standard power circuit, the one-time migration runs
automatically with verified AUX, voltage checks enabled and a settled fixed
5 V PD fallback contract from a source without a usable lamp offer. A 5 V
computer port without a PD contract does not qualify. The board confirms
all PWM duties are zero. Keep both inputs stable until verification finishes.
The firmware saves the original 32-byte NVM to ESP32 NVS
(`pd_boot/original`). It accepts only the exact known v0.2 factory image or
the recorded intermediate repair image, writes changed sectors using AN6388,
checks all bytes, reloads the controller, and verifies the functional profile.
A persisted attempt guard prevents repeat writes after interruption. If the
original factory backup is valid and all 32 controller bytes already match the
target, the next boot with stable AUX and a 5 V USB contract reloads the
controller without reprogramming it. After functional verification and a second
byte comparison, beta5+9 logs `Startup profile verified and saved` only
after the image and completion marker have been committed to NVS. A reload
alone does not confirm success. Later boots skip provisioning.

One specific interrupted write can resume automatically. With
`attempt_v4=1`, the exact factory backup, sectors 0–2 matching the target and
sector 3 still factory, the firmware commits `resume_s3_v1` before a single
sector 3 repair. The driver rechecks the full starting image before writing.
Other mismatches or a second incomplete write require manual review.
The [test fixtures](tests/fixtures/) contain the original and verified
32-byte profiles. Preserve ESP32 NVS during repair.

Earlier firmware on the v0.2 test board passed programming and reload checks.
Bench tests confirmed a 65 W PD-only cold start, HA operation and 12 V at C26 after the repair. PC
USB-only cold startup also passed: the controller reports 5 V / 500 mA, USB
serial works, Zigbee reaches the coordinator, and all PWM outputs stay off
even with full-brightness commands pending.

## Zigbee recovery and temperature

The primary scan covers channels 11, 15, 20 and 25. The secondary scan covers
the remaining channels in 11–26. Failed attempts retry after 5–6 seconds to
spread the traffic from lamps powered up together. Saved networks use router
rejoin. Only a factory-new lamp starts network steering.

### Channel changes

The coordinator manages the network channel. ZHA's
[Smart channel selection](https://www.home-assistant.io/integrations/zha/#defining-the-zigbee-channel-to-use)
runs once when requested. A powered lamp should follow a network channel
change through the Zigbee stack. A lamp that was offline may need time
to rejoin. Channel migration has not been verified on both board revisions.

For a snapshot, download diagnostics for the ZHA integration and look for
[`energy_scan`](https://github.com/home-assistant/core/blob/dev/homeassistant/components/zha/diagnostics.py).
Compare several samples taken at different times. Higher readings mean
more radio energy at the coordinator. They cannot distinguish Wi-Fi from
Zigbee traffic or measure conditions at a distant lamp. The serial log
reports the lamp's channel and, during recovery, neighbour RSSI and LQI.
Keep diagnostic files private.

### Connection checks

After restoring membership, CONN blinks until a coordinator Node Descriptor
response arrives. The first probe runs after two seconds, then every 30 seconds
when healthy. Failures retry after ten seconds with a 15-second deadline.
From beta5+8, a Home Automation frame from the coordinator brings the check
forward while the connection is unconfirmed. A probe sent in the last
250 ms gets time to finish. Extra checks are limited to one every 30 seconds
during an outage. Only a successful reply turns CONN solid and satisfies
the network check for OTA boot confirmation.

Three failed probes trigger a router rejoin, at most once per two minutes.
From beta5+9, an expedited check takes priority when the rejoin timer
expires on the same tick. If the stack cannot queue that check because it
is busy or out of memory, the lamp retries once after ten seconds before
allowing a pending rejoin. A failed check still allows recovery. If the stack
loses membership, recovery runs without waiting for probes. A leave with rejoin
allows the stack to finish its own attempt first. Logs include the commissioning
status, coordinator route when present and neighbor link metrics. For a
range test, compare cold starts near the coordinator and at the intended
location with the same power supply, orientation and router placement.

The TC1047A board sensor is sampled through calibrated ADC1 channel 1, averaged,
and converted using `(mV − 500) / 10` °C. Invalid/out-of-range readings use ZCL's
invalid value. Endpoint 12 exposes the standard Temperature Measurement cluster
0x0402. Values update every five seconds; reporting defaults are 10–300 seconds
with a 0.5 °C change, subject to ZHA's configuration. This measures the sensor's
local board temperature, not LED-strip or room temperature. Existing ZHA devices
may need a new interview/re-pair to discover the added endpoint.

Check the antenna keepout on every PCB layer, including the R41 footprint
on v0.2. Keep the installed antenna clear of
the metal LED plate. Espressif recommends at least 15 mm housing clearance in
all directions; see the [module placement guidance](https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32c6/pcb-layout-design.html#general-principles-of-pcb-layout-for-modules-positioning-a-module-on-a-base-board).
Include a cold start after a long power interruption in the range test.

## Build, flash, and monitor

The 0.1.0 reference build uses ESP-IDF 6.1 development revision `338f341110`.
Zigbee SDK is pinned to 2.0.5. Keep `dependencies.lock` with the source.
First read [signing key setup](OTA_DEVELOPMENT.md#signing-key).
CMake warns if either power protection is disabled.
The following build uses a separate configuration initialized from defaults.
Later builds reuse its settings.

```sh
cd zigbee-lamp
source "$HOME/esp/esp-idf/export.sh"
idf.py -B build_zha -D SDKCONFIG="$PWD/build_zha/sdkconfig" build
```

The signed application, Zigbee image and index are generated together.
For USB flashing use the [migration procedure](OTA.md#one-time-usb-migration).
Exit the serial monitor with Ctrl+]. Firmware logs also go to USB Serial/JTAG.
Use PAIR for intentional network changes. A full erase destroys PD backups.

The reference chip supported small ROM reads, but full flash backups failed
with both the stub and ROM loader. Verify any backup before relying on it.

For host regression checks, run `tests/run_host.sh` from `zigbee-lamp/` after
the first ESP-IDF build has installed the Zigbee headers. The suite uses
AddressSanitizer and UndefinedBehaviorSanitizer. It covers XY conversion and
PWM bounds, supply transitions and power limiting, simulated Zigbee recovery,
PD polling, AUX storage failures and the PD migration against saved images.
See [OTA validation](OTA_DEVELOPMENT.md#verification) for the Zigbee transfer tests.
Simulated peripherals cannot validate radio coverage, timing on the ESP32-C6
or real power negotiations.

## Bring-up acceptance

1. Keep 12 V AUX attached and programming USB connected; check boot logs for
   the measured rail, verified PD profile, and no restart loop.
2. In HA enable Zigbee joining. Short-press PAIR (hold five seconds first if
   this board still belongs to an old network). Verify both light entities.
3. Test RGB on/off, brightness, red/green/blue and a transition; test white
   on/off and brightness independently, then both together.
4. Verify STAT/CONN patterns and Identify. Restart and check network recovery.
5. Keep AUX connected, replace PC USB with the PD PSU, and verify a 12 V
   contract/rail. USB logging can use J4 D+/D−/GND with the PC
   USB +5 V wire disconnected while J3 is connected to the PD PSU. J4 pin 1
   is the board power rail, not a PC 5 V input.
6. After the 12 V contract is confirmed, remove AUX to verify PD-only operation.
   Test USB disconnect/reconnect with AUX present to verify profile reload.

## References and reused code

The STUSB4531 component derives from the earlier TPRGBW ESP32-C6 prototype.
Local changes add runtime-profile verification and reject contract snapshots
spanning detach or renegotiation.

- Project `tprgbW_Schematics.pdf`, Rev V0.2.
- [ST RM0562, STUSB4531 register map](https://www.st.com/resource/en/reference_manual/rm0562-stusb4531-register-map-stmicroelectronics.pdf), Rev 2.
- [TI TPS2121 datasheet](https://www.ti.com/lit/ds/symlink/tps2121.pdf), ST pin/source selection.
- Espressif SDK headers in the pinned managed component are the API reference
  used for this build (the 2.x `ezb_*` interface differs from older examples).
