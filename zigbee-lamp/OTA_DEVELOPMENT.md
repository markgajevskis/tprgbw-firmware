# TPRGBW firmware release reference

Build and sign releases locally with ESP-IDF. Run these commands from
`zigbee-lamp/`. The [release process](../RELEASING.md) covers the guide,
installer and hosted Home Assistant updates.

## Power settings

Release builds enable voltage checks and LED limiting. The default
12 V / 2 A AUX rating leaves 22 W for LEDs after the 2 W board reserve.
Without calibration the combined LED cap is 30 W. The optional
[USB power test](README.md#per-lamp-led-load) runs all four outputs at
full duty on a lab supply. A saved measurement allows up to 34 W for
LEDs on a suitable AUX supply or a confirmed 12 V / 3 A PD contract.
From 0.1.3, the saved AUX limit can be turned off over USB. Check its
state before testing a different adapter. USB PD keeps its budget.

Use the separate build directories below. A development `sdkconfig` can
bypass both protections. Check the resulting settings before flashing.
An existing build directory can retain earlier configuration choices.

## Signing key

**For existing lamps, use the same `.ota-keys/lamp.pem` that signed their
USB firmware.** The private key is excluded from Git and the ZIP. Keep a
secure backup separate from the build computer. If the key is lost, each
lamp needs another USB installation to trust a replacement key.

The project has one active RSA-3072 signing key pair. Keep two encrypted
backups of the same private key in separate locations. The public file
`releases/signing-public.pem` verifies an application and cannot sign one.
To check a restored copy locally, compare its derived public key with
the repository copy. From `zigbee-lamp/`, run

```sh
openssl pkey -in /path/to/restored/lamp.pem -pubout | cmp - ../releases/signing-public.pem
```

In the current [ESP-IDF signed-update mode](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c6/security/secure-boot-v2.html#signed-app-verification-without-hardware-secure-boot),
only the first signature block establishes trust. An unused private key
cannot replace a lost one over Zigbee. Keep the existing key until every
device has a tested migration path.

### Future milestone — signing key rotation

Evaluate a documented migration for installed lamps separately from
factory provisioning for new boards. Confirm acceptance of the next key,
rejection of a retired key, rollback and USB recovery on spare hardware.
Hardware Secure Boot changes manufacturing and recovery and involves
irreversible eFuse settings. No such change is part of 0.1.0.

### First-time setup for an independent build

Load the project's ESP-IDF environment in the current terminal.

```sh
source "$HOME/esp/esp-idf/export.sh"
```

Only generate a key for a new independent installation. A development key
cannot sign updates for lamps installed from the project releases.

```sh
umask 077
mkdir -p .ota-keys
espsecure generate-signing-key --version 2 --scheme rsa3072 .ota-keys/lamp.pem
```

## Build and publish

1. Increase the release name `TPRGBW_VERSION` and integer counter
   `TPRGBW_OTA_VERSION` in `CMakeLists.txt` for every release.
   The signed descriptor `0.1.4+15` preserves compatibility with earlier
   receivers. OTA comparisons use 15. The Basic cluster, installer and
   download filenames use `0.1.4`.
2. Build the image. For beta5+7 and later, use a fresh build directory or
   check that `CONFIG_COMPILER_OPTIMIZATION_SIZE=y` in the build configuration.
   GCC optimizes for size to reduce the number of 48-byte requests. The lamp
   still receives the complete signed application in its original format.
   ESP-IDF signs the application. The build verifies the
   signature and generates the Zigbee image and the local index together.

   ```sh
   idf.py -B build_zha -D SDKCONFIG="$PWD/build_zha/sdkconfig" build
   ```

3. Run the [verification checks](#verification). Use the [local source](OTA.md#future-updates)
   to update one test lamp and confirm the new version before publication.
4. Follow [Prepare a release](../RELEASING.md#prepare-a-release). GitHub
   verifies the signed application using `releases/signing-public.pem`.

For an OTA test, install the previous signed image from its archived USB
kit on a spare lamp. A command-line counter override remains in that
build directory's CMake cache. Use a separate directory for experiments.

## Version reporting and discovery

| Endpoint 10 cluster | Attribute | Firmware `0.1.4` on v0.3 |
| --- | --- | --- |
| Basic, input `0x0000` | `hw_version` (`0x0003`) | `3` |
| Basic, input `0x0000` | `sw_build_id` (`0x4000`) | `0.1.4` |
| OTA Upgrade, output `0x0019` | `current_file_version` (`0x0002`) | `0x0000000F` |

The boot log also reports the release name and `OTA client ep=10 file version=15`.
The lamp first queries coordinator endpoint 1 after roughly a minute of
stack operation, once online. It retries an unanswered query after five
minutes. A normal response schedules the next check in six hours. The lamp
also responds to ZHA Image Notify commands. During discovery, zigpy can reply
`No image available` while it checks the index for a user-initiated update.

Both [zigpy providers](https://github.com/zigpy/zigpy/wiki/OTA-Configuration)
match manufacturer `TPRGBW` and the three [board identities](README.md#home-assistant-controls).
The legacy `TPRGBW v0.2` model remains eligible for updates.
This firmware uses development manufacturer code `0xFFF1` and image type `0x5202`.
Keep this feed scoped to TPRGBW installations. The index includes a
SHA3-256 checksum. Use a dedicated signing key for this hardware family.

## Flash layout and recovery

The 4 MB ESP32-C6 layout preserves the beta4 partitions and appends two OTA
slots. The USB factory image remains available for recovery.

| Partition | Offset | Role |
| --- | --- | --- |
| `nvs` | `0x9000` | Zigbee network, AUX settings and PD backup |
| `otadata` | `0xf000` | Boot selection and trial state |
| `phy_init` | `0x11000` | Radio initialization |
| `board_id` | `0x12000` | Optional read-only PCB record, USB layout from beta5+3 |
| `factory` | `0x20000` | 940 KiB signed USB application |
| `zb_fct` | `0x10b000` | Existing Zigbee factory storage |
| `ota_0` | `0x110000` | 1472 KiB application slot |
| `ota_1` | `0x280000` | 1472 KiB application slot |

The USB installer writes the selected board revision to a dedicated 4 KiB
sector in the former gap before `factory`. The 32-byte record contains a
16-byte ASCII marker (`TPRGBW-PCB-v0.3` followed by a newline for v0.3)
and its bitwise inverse. Network resets and OTA leave the sector untouched.
Older partition tables have no `board_id`, so their first OTA upgrade
reports unknown until a USB installation records the revision. The value
is informational and never selects a power profile or an OTA image.

The client checks the Zigbee header, version, sizes, contiguous offsets and
single Upgrade Image element before accepting the transfer. It writes the
inactive slot. A lamp already running beta5+9 tolerates a byte-for-byte
repeat of the last block without writing it again or extending the timeout.
Gaps, other overlaps and changed data still abort the transfer. The
installed build handles the download, so a +8 → +9 update uses the +8
receiver. The cause of the reported stall during other Zigbee activity
remains unconfirmed.

ESP-IDF [verifies the application signature](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c6/security/secure-boot-v2.html#signed-app-verification-without-hardware-secure-boot)
against the running application's trusted key. The signed project name and
version counter must match the lamp and advertised update. This configuration
leaves hardware Secure Boot, flash encryption and eFuse anti-rollback disabled.
Physical USB access can still replace the firmware.

The lamp waits for ZHA's upgrade response, completion of PD maintenance and
confirmation of zero PWM duties before switching slots. During the first
boot it can confirm the new app after 20 seconds if the board loop is running
and the coordinator has replied. A reset before confirmation or a 180-second
timeout triggers [application rollback](https://docs.espressif.com/projects/esp-idf/en/release-v6.1/esp32c6/api-reference/system/ota.html#app-rollback).
Changes to persistent settings and the external PD controller survive rollback.

While connected, a lamp running beta5+7 or later pulses CONN off for
100 ms twice per two-second cycle. The transfer indicator starts when an
offer is accepted for download, clears on cancellation or timeout, and
stays active through verification and slot selection. A separate trial
indicator clears on boot confirmation. Network recovery and Identify keep
their normal patterns. STAT remains available for power diagnostics.

To restore the factory application and reset boot selection, repeat the
four-file USB installation. Preserve NVS.

## Verification

Run the following after building version 2 or later. These commands create
a local test environment on the build computer. Home Assistant already
includes zigpy.

```sh
tests/run_host.sh
tests/run_ota.sh build_zha
python3 -m venv build_host/zigpy-env
build_host/zigpy-env/bin/python -m pip install zigpy==2.5.2
build_host/zigpy-env/bin/python tests/check_zha.py build_zha
```

The host simulator replays the package through the firmware callbacks.
It compares the streamed payload with the signed binary. The build checks
the signature separately with Espressif's verifier. The zigpy test checks
local index loading, matching, version ordering and byte-for-byte serialization.

Hardware acceptance still requires a real ZHA interview, a transfer, a
confirmed restart and a rollback test. Check pairing retention, both light
endpoints, temperature reporting and USB PD operation after the update.
