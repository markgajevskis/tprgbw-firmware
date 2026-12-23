# TPRGBW manual installation

**Boards v0.2 and v0.3 · Home Assistant with ZHA**

[Check version](#check-the-installed-version) · [USB installation](#one-time-usb-migration) · [ZHA setup](#set-up-home-assistant) · [Install update](#install-and-verify) · [Troubleshooting](#troubleshooting)

Use this guide for the downloadable ZIP if the browser installer is
unavailable or Home Assistant needs a local copy of the updates.
The USB and Zigbee folders contain the same version. The version is in
the ZIP filename.

[zigpy](https://github.com/zigpy/zigpy) is the Python library that ZHA uses
to talk to Zigbee devices. It comes with ZHA. The `zigpy_local` setting tells
it to look for firmware in a folder on your Home Assistant server.

> **Test one lamp near the coordinator first.** Keep the lamp and nearby
> Zigbee routers powered until the new version is confirmed.

## Check the installed version

On the lamp's device page, open **Firmware** if available. **Installed version**
is the version last reported by the lamp. **Latest version** is the available update.

To read the **full build name** directly from a powered, connected lamp,
including one running beta4, follow these steps.

1. Open **Settings → Connectivity → Zigbee → Devices** and select the lamp.
   In older layouts, find it under **Settings → Devices & services → Devices**.
2. Open **⋮** next to **Reconfigure** and select **Manage Zigbee device**.
3. Under **Clusters**, select **Basic** (`0x0000`), **endpoint 10**, type **in**.
4. Open **Attributes**, select `sw_build_id` (`0x4000`) and choose **Read attribute**.

| Build name returned by the lamp | ZHA installed version | Next step |
| --- | --- | --- |
| `0.2.0-beta4` or `0.2.0-beta5-dev` | No OTA client | [Install the USB build](#one-time-usb-migration) |
| `0.2.0-beta5+1` | `0x00000001` | [Set up ZHA](#set-up-home-assistant) or [install the update](#install-and-verify) |
| `0.2.0-beta5+2` | `0x00000002` | Update over Zigbee and use a device label for the board revision |
| `0.2.0-beta5+3` | `0x00000003` | Supports a board revision recorded during USB setup |
| `0.2.0-beta5+4` | `0x00000004` | Supports per-lamp rail voltage calibration over USB |
| `0.2.0-beta5+5` | `0x00000005` | Adds ADC measurements and distinguishes missed samples from voltage variation |
| `0.2.0-beta5+6` | `0x00000006` | Adds an opt-in voltage override for a faulty sensor, saved per lamp over USB |
| `0.2.0-beta5+7` | `0x00000007` | Adds a double blink on CONN during updates and reduces the download size |
| `0.2.0-beta5+8` | `0x00000008` | Checks the connection sooner when the coordinator resumes sending commands |
| `0.2.0-beta5+9` | `0x00000009` | Retries missed USB PD requests and stops repeated flashing when voltage drops under load |
| `0.2.0-beta5+10` | `0x0000000A` | Private test build with the same features as +9 |
| `0.1.0` | `0x0000000B` | First public version number, with optional Modbus RTU over RS-485 |

ZHA uses the number in the second column to order updates. Firmware
`0.1.0` follows all the `0.2.0-beta5` test builds listed above.

From beta5+3, the selected hardware revision appears as `TPRGBW HW v0.2`
or `TPRGBW HW v0.3`. For a live check, read `hw_version` (`0x0003`) in
the same Basic cluster. Values 2 and 3 indicate the recorded revision.
Zero or an absent attribute means the revision is unknown. The older model
`TPRGBW v0.2` was used for both boards. Label existing lamps in Home
Assistant after checking the printed revision.
If the lamp is offline, the version shown in Home Assistant may be cached.
The USB serial log also prints the build name at startup.

## One-time USB migration

**Skip this step for lamps already running beta5+1 or later.** Extract
the ZIP on your computer. Check the board is a TPRGBW v0.2 or v0.3.
The firmware enables voltage checks and LED power limiting. Its default
AUX rating is 12 V / 2 A.

1. Install [esptool 5](https://docs.espressif.com/projects/esptool/en/latest/esp32c6/installation.html)
   or use a terminal with ESP-IDF activated.
2. Connect one lamp to **J3** using a USB-C data cable. Keep its power stable
   and close any serial monitor.
3. Open a terminal in the extracted `usb/` folder. Replace `/dev/ttyACM0`
   with the lamp port, for example `COM4` on Windows. The example uses
   **v0.3**. For **v0.2** use `"@flash_args-v0.2"`. If unsure, use
   `"@flash_args"` to leave the existing board revision unchanged.

   ```sh
   python -m esptool --chip esp32c6 --port /dev/ttyACM0 --no-stub write-flash "@flash_args-v0.3"
   ```

4. Wait for verification before disconnecting USB. Use a regulated 12 V / 2 A
   supply on AUX for the first lighting test. For a new
   lamp, select **Add device** in Home Assistant's Zigbee settings and tap
   **PAIR**. When **CONN** stays lit, [read the build name](#check-the-installed-version)
   and compare it with the ZIP filename.

The revision-specific commands write the same four firmware files plus
a small board record. **Do not erase the flash.** The settings partition holds Zigbee pairing data,
the AUX supply setting, rail voltage calibration, voltage override and USB PD controller backup.

**Both indicators dark on a USB-C charger?** Disconnect USB and try AUX
alone. On one v0.2 board the USB-C controller selected 20 V before the
firmware could start. The board blocked that input. Use AUX until the
board builder checks the USB-C startup profile.

## Set up Home Assistant

The destination is the folder containing Home Assistant's existing
`configuration.yaml`. If you already have access, [go straight to the copy step](#2-copy-one-folder).
To check your installation type, open **Settings → System → Repairs → ⋮ → System information**.

### 1. Open the configuration folder

**Home Assistant OS**

Use the [Samba share app](https://www.home-assistant.io/common-tasks/os/#installing-and-using-the-samba-share-app)
to open this folder in your computer's file manager.

1. In Home Assistant, go to **Settings → Apps → Install app** and install
   **Samba share**. Older versions call apps *add-ons*.
2. In the app's **Configuration** tab, set a Samba username and password.
   Only the `config` share is needed. Save and select **Start** under **Info**.
3. From a computer on the same local network, open the address below.
   Replace `homeassistant.local` with the server's IP address if necessary.
   Use your file manager, omit the web interface port `:8123`, and sign in
   with the Samba credentials.

   | Computer | Where to enter the address | Address |
   | --- | --- | --- |
   | Linux | Files → Ctrl+L | `smb://homeassistant.local/config` |
   | macOS | Finder → Go → Connect to Server | `smb://homeassistant.local/config` |
   | Windows | File Explorer address bar | `\\homeassistant.local\config` |

**Home Assistant Container (Docker)**

Open the host folder mounted at `/config`. If your volume mapping reads
`/srv/homeassistant:/config`, open `/srv/homeassistant` on the Docker host.
You can use SSH if that is how you normally access the host.

**Check your location.** You should see `configuration.yaml`. This folder
is what Home Assistant calls `/config`, even if your editor shows
`/homeassistant`. If unsure, [locate the configuration directory](https://www.home-assistant.io/docs/configuration/#to-find-the-configuration-directory).

### 2. Copy one folder

From the extracted ZIP, drag **only the `zigbee_ota` folder**
into the folder containing `configuration.yaml`.
The two should sit side by side. This example shows firmware `0.1.0`.

```text
/config/
├── configuration.yaml
└── zigbee_ota/
    └── tprgbw/
        ├── tprgbw-0.1.0.ota
        └── index.json
```

The `.ota` file contains the signed firmware. `index.json` lists its filename,
version, compatible lamp model and checksum. Both files go in the same folder.
Copying them does not start an update.

### 3. Tell ZHA where to look

Back up Home Assistant's existing `configuration.yaml` and open it in a text
editor. The bundled `configuration.example.yaml` is a snippet. If there is no
`zha:` section, add these lines at the top level.

```yaml
zha:
  zigpy_config:
    ota:
      extra_providers:
        - type: zigpy_local
          index_file: /config/zigbee_ota/tprgbw/index.json
```

If `zha:` already exists, merge the missing keys under it. If you already
have `extra_providers:`, append just the last two lines to that list.
Keep the `/config/` path in YAML even when you access the folder through Samba.

Save the file. Go to **Settings → Tools → YAML → Check configuration**
(**Developer tools → YAML** on older versions). Fix any errors, then
restart Home Assistant. The [local provider](https://github.com/zigpy/zigpy/wiki/OTA-Configuration)
works alongside ZHA's existing firmware sources.

## Install and verify

If the lamp was paired before its USB upgrade and **Firmware** is missing,
[refresh its Zigbee features](#firmware-is-missing-after-a-usb-upgrade) first.

1. Open the lamp's main ZHA device page or **Settings → Updates**.
   A fresh USB installation already matches the ZIP. A lamp on an older
   signed build can receive an update.
2. Select **Install** for one lamp. Keep the lamp, coordinator and nearby
   routers powered. The light will switch off briefly when the lamp restarts.
3. Wait three minutes after the restart. [Read `sw_build_id` again](#check-the-installed-version).
   Confirm it matches the ZIP version. Check RGB, white and temperature
   before updating the remaining lamps one at a time.

At 100% the file has arrived. The lamp writes the new firmware directly
to a spare slot during download. It verifies the image and restarts from
that slot. Confirmation requires at least 20 seconds of uptime, a running
board loop and a reply from the coordinator. A reset during this trial
or a three-minute timeout returns the lamp to its previous firmware.

**From beta5+7**, a connected lamp briefly switches **CONN** off twice
every two seconds while updating. The same pattern appears after restart
until the lamp confirms the new firmware. When updating from +6 or earlier,
watch progress in Home Assistant until the lamp restarts. **STAT** keeps
showing the power status.

**For several lamps**, use the same update source. Each lamp downloads a
separate copy. Update one at a time to keep the other routers available.
**Update all** in the ZHA section can start overlapping transfers and
include other Zigbee devices.

## Future updates

Leave the YAML in place. In `/config/zigbee_ota/tprgbw/`, copy the new
`.ota` file and wait for the copy to finish. **Replace `index.json` last**
so ZHA can only discover the new file once it is complete. Keep the exact
filename listed in the index. Then [install and verify](#install-and-verify)
each lamp.

## Troubleshooting

### Firmware is missing after a USB upgrade

ZHA can remember an older list of features even when the light controls work.
For a lamp [running beta5+1 or later](#check-the-installed-version), refresh
that list without resetting the lamp.

1. Keep the lamp powered and wait for **CONN** to stay lit.
2. As a Home Assistant administrator, open the lamp's device page. Under
   **Device info**, choose **Reconfigure → Start reconfiguration**.
3. Wait for completion, then reopen the device page and look for **Firmware**.

If **Firmware** is still missing, open **⋮ → Manage Zigbee device → Signature**.
Endpoint **10** should list `0x0019` under `output_clusters`. This is the
Zigbee firmware update client. Save the signature and any reconfiguration
errors for troubleshooting.

### Update problems

| Symptom | What to check |
| --- | --- |
| Firmware appears but the update is missing | Check the installed version and both filenames. Open **Settings → Updates** and choose **Check for updates**. If needed, restart the lamp once and allow two minutes for it to request an update. |
| Power failed during the download | Restore power and check the previous version is running. Wait for ZHA to end the interrupted attempt, then select **Install** again. |
| Download stops | Keep routers powered, wait two minutes and retry. The download starts from the beginning. If it repeatedly stops at different points, check for coordinator firmware updates. |
| Earlier version returns | Keep the coordinator online and retry nearer a powered Zigbee router. The USB log shows `Trial boot confirmed` when the lamp accepts the update. |

[Home Assistant ZHA documentation](https://www.home-assistant.io/integrations/zha/#ota-updates-of-zigbee-device-firmware)
