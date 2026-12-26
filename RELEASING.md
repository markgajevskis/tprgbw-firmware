# Releasing TPRGBW firmware

The Sphinx site serves the lamp guide, USB tools and ZHA update index
from one GitHub Pages project. Signing happens on the build computer.
Reviewing or publishing an existing release only needs its public key.

## Local preview

Run from the repository root on Linux with Python 3.13 or 3.14 and Node.js
20.20 or newer. The checkout already contains a signed release.
No ESP-IDF installation or USB connection is needed for a preview.

```sh
python3 -m venv .venv
. .venv/bin/activate
python -m pip install -r docs/requirements.txt zigpy==2.5.2
npm --prefix installer ci --ignore-scripts
python zigbee-lamp/tools/build_site.py
python -m http.server 8765 --bind 127.0.0.1 --directory build/site
```

Open [the local guide](http://127.0.0.1:8765/). Rebuild after editing the
guide. The serial chooser requires a secure browser context, which includes
localhost. The installer writes to actual hardware if a port is selected.
Use the tests below to simulate a write.

The [serial console](http://127.0.0.1:8765/console.html) captures new log
messages at 115200 baud. It keeps up to 65,536 characters in memory per
connection. Save the log before reconnecting. Disconnect the console
before starting a USB installation.

When a previous signed build is present, the local preview includes
[Test a ZHA update](http://127.0.0.1:8765/ota-test.html).
The test installer uses that previous USB build.
The ZIP and the local ZHA configuration on that page install the latest
build over Zigbee. If the lamp already runs the previous release, skip USB
setup. OTA numbers 1 through 10 are reserved for early bench builds and
stay local. A fresh checkout of the first release has only `0.1.0` (11). Use the
[manual kit](zigbee-lamp/OTA.md) to update an existing lamp in that case.

## Prepare a release

1. Confirm the target board, power calibration and signing key. Back up
   `zigbee-lamp/.ota-keys/lamp.pem` separately. Keep it off GitHub, including
   Actions secrets. Losing it requires a USB migration to change keys.
2. Increase both `TPRGBW_VERSION` (major.minor.patch) and
   `TPRGBW_OTA_VERSION` (integer) in `zigbee-lamp/CMakeLists.txt`.
   Include builds used for local testing when choosing the next number.
   The Basic cluster reports the short name, up to 16 bytes. The ESP
   image retains the signed `+N` suffix for earlier receivers.
3. [Build and run the firmware tests](zigbee-lamp/OTA_DEVELOPMENT.md#build-and-publish)
   with the pinned SDK and a clean configuration.
4. Return to the repository root and the preview environment. Freeze the
   candidate files once. Write a short user-facing summary in
   `releases/<number>/notes.txt`. The guide and both ZHA indexes use
   this text. Rebuild the preview and test those exact files on hardware,
   including a ZHA update from the previous signed version.

```sh
python zigbee-lamp/tools/release.py zigbee-lamp/build_zha
# Add notes.txt in the new release directory before building for publication.
python zigbee-lamp/tools/build_site.py
```

Review the new `releases/<number>/` folder. It holds four USB images,
a checksum record and the release note. The record includes the ESP-IDF
revision and the SHA-256 digest of the local ELF. Both must match the signed
application. The staging command also checks power settings, rollback,
flash layout, signature, embedded version and the local ZHA package. It rejects
an existing or lower version number. Leave previous folders intact so
cached ZHA downloads continue to work.

The site build verifies each public application with `releases/signing-public.pem`.
It recreates each public Zigbee image, checks its recorded hash and advertises
the highest version. The browser checks the manifest and files with SHA-256,
confirms the chip and flash size, writes the four firmware ranges plus an
optional board revision record, and verifies the device's readback.
Selecting **Keep existing / unsure** skips the revision sector. The chip ID
alone cannot distinguish either PCB revision from another ESP32-C6 board.

## Verification

Run the following from the root. The public build writes a fresh `build/site`
and moves an existing preview to `build/previous-*/site`. It omits the
test installer. Rebuild without `--public` to resume local testing.
The firmware tests
use the headers downloaded by the ESP-IDF build. In CI the workflow fetches
the same headers from the pinned Espressif revision. Set `CHROME_BIN` if
Chromium is installed outside `/usr/bin/chromium`.

```sh
python zigbee-lamp/tools/build_site.py --public
(cd build/site && sha256sum -c SHA256SUMS)
python zigbee-lamp/tests/test_release.py
python zigbee-lamp/tests/check_zha.py --site build/site
npm --prefix installer test
node installer/browser.js
zigbee-lamp/tests/run_host.sh
zigbee-lamp/tests/run_ota.sh ../build/site
```

Record the board revision and result for each hardware test, including
any checks deferred for this release. The browser and radio are simulated in CI.

- Install over USB on a test board and read the complete build name in ZHA.
  Check that an existing pairing survives migration. Test v0.2 and v0.3.
- Check [wired control](zigbee-lamp/MODBUS.md#bench-checks) on a spare
  lamp. Include silent broadcasts, Zigbee handover and address retention.
- Check [power calibration](zigbee-lamp/README.md#per-lamp-led-load) on
  a current-limited 12 V lab supply. Confirm full duty, timed shutoff
  and cancellation on USB loss. Record voltage and actual current for
  full RGBW, white alone and mixed levels with 2 A and 3 A AUX ratings.
  Check a confirmed 12 V / 3 A PD contract and a weaker contract.
  Verify both saved currents after restart and OTA. Clear the measurement
  and check that the AUX rating remains. Check a second lamp independently.
- Verify that the AUX power limit defaults to On. With a suitable lab supply,
  switch it off and check the saved state after a restart. Confirm PD still
  limits output on a weaker contract. Restore On before changing adapters.
- Start on regulated 12 V AUX with USB disconnected. On each board intended
  for USB PD, also test cold starts with the intended charger and AUX removed.
  Record the offered voltages and resulting contract. If neither indicator
  lights, check the [startup profile](zigbee-lamp/README.md#usb-c-cold-start)
  before attempting another USB-only start.
- With both lights off, compare the rail voltage with a meter. Save a
  correction over USB and verify it after a power cycle and an OTA update.
  Check **Restore default** and confirm the second lamp is unaffected.
- On the same regulated 12 V supply, record the lamp's AUX input voltage,
  both GPIO0 measurements and rail variation on each board. Verify the console
  still reports the 6 dB reading after disconnecting the calibration tool.
- On a supervised test board with independently verified power, confirm
  the override starts off. Enable it over USB and verify four STAT flashes,
  the LED budget and persistence after reboot and OTA. Check 5 V USB stays
  dark, then test a valid PD contract. Restore voltage checks over USB,
  reboot and confirm the warning clears and calibration remains unchanged.
- Start from the previous signed build on a spare lamp. Start the update
  through ZHA and switch off the lamp's only supply near 30% progress.
  Leave the coordinator powered. After both indicators go dark, restore
  power and verify the old build, pairing and both light controls.
- Retry from the beginning. On +7 or later, check for two short gaps in
  steady CONN every two seconds during download and trial boot. A lamp
  receiving +7 from +6 first shows this pattern after restart. Wait three
  minutes, then verify steady CONN, the new version, both light controls,
  temperature and USB PD behaviour.
- On a separate test network, capture the serial log across restart.
  Wait for `Verified OTA version` and `waiting for restart` before taking
  the coordinator offline. Confirm that the candidate actually starts
  and logs `Trial boot, waiting for the board and a coordinator reply`.
  After 180 seconds, look for `Trial boot failed` and the previous build
  starting again. Restore the coordinator and check pairing and both lights.
  Seeing the old build after an unfinished transfer cannot prove rollback.
- To exercise the new receiver, use a separate bench build with a higher
  version on a spare lamp. Use its local ZHA files only. Keep the bench
  image out of `releases/` and reserve its number to avoid reuse.
- Repeat a cold start in the intended location with the normal routers
  powered. Confirm that **CONN** becomes steady and both lights respond.
- On the test network, leave the lamp powered and restart the coordinator.
  Once CONN is blinking and ZHA is back, change the RGB or white light.
  Check that CONN becomes steady on the next coordinator reply. Repeat
  with no commands to verify automatic recovery.

## Publish from GitHub

1. Check the URL in [github.yaml](zigbee-lamp/home-assistant/github.yaml).
   The default is `https://markgajevskis.github.io/tprgbw-firmware/ota/index.json`.
   This file supplies both the guide snippet and the hosted image URLs.
2. Review and merge the source and staged release into `main`. Keep the
   verification key and existing release records under review. Pushes and
   pull requests run checks only.
3. In **Settings → Pages**, choose **GitHub Actions** as the source.
   In **Actions → Lamp guide and firmware → Run workflow**, select `main`
   and check **Deploy the reviewed guide, USB installer and ZHA feed from main**.
   The deployment job runs only after verification passes.
4. Check the live guide, USB download and index. Compare the downloaded
   kit and OTA image to the reviewed `SHA256SUMS`. Check the guide and
   installer links in the README. Mark the first GitHub release as a **pre-release**
   and attach the verified ZIP and checksums from the deployed site.
5. On one test system, replace only the local TPRGBW provider with the
   hosted entry. Verify that ZHA offers the new version to a lamp on the
   previous build and reports it after installation and restart.

A ZHA index can remain cached for a day. Keep published files at their
original addresses. If a release needs correction, publish a higher version.
Reverting the index cannot downgrade a lamp that has confirmed its new build.

## Reference

[GitHub Pages workflows](https://docs.github.com/en/pages/getting-started-with-github-pages/using-custom-workflows-with-github-pages)
· [Web Serial](https://developer.mozilla.org/en-US/docs/Web/API/Serial/requestPort)
· [Espressif esptool-js](https://github.com/espressif/esptool-js)
· [zigpy OTA provider format](https://github.com/zigpy/zigpy/wiki/OTA-Configuration)
· [ZHA firmware updates](https://www.home-assistant.io/integrations/zha/#ota-updates-of-zigbee-device-firmware)
