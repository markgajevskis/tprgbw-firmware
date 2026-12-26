"""Freeze a locally signed ESP-IDF build and export verified releases for Pages."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

from pack_zha import FIRST_PUBLIC_BUILD, package, release_name

ROOT = Path(__file__).resolve().parents[2]
RELEASES = ROOT / "releases"
PUBLIC_KEY = RELEASES / "signing-public.pem"
NOTICES = ("LICENSE", "third_party/firmware.txt", "third_party/tlsf.txt", "third_party/picolibc.txt")

# Offsets are deliberately independent of the files supplied by the build.
# Changing the partition map requires a separate migration plan.
FLASH = {
    0: "bootloader/bootloader.bin",
    0x8000: "partition_table/partition-table.bin",
    0xF000: "ota_data_initial.bin",
    0x20000: "zigbee-lamp.bin",
}
LEGACY_TABLE_HASH = "f91291e9b5c50d0e87d55aa25ac127911eb91f66fa4def3da08e7d1a9a08acd9"
TABLE_HASH = "3523faab99617cd92707a33200ded51f347f996caadf9144799eb55b9951eb0c"
BOARD_ADDRESS = 0x12000
REVISIONS = ("v0.3", "v0.2")
APP = "zigbee-lamp.bin"


REQUIRED_CONFIG = {
    "IDF_TARGET": "esp32c6",
    "ESPTOOLPY_FLASHSIZE": "4MB",
    "BOOTLOADER_APP_ROLLBACK_ENABLE": True,
    "SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT": True,
    "SECURE_BOOT_BUILD_SIGNED_BINARIES": True,
    "SECURE_SIGNED_APPS_RSA_SCHEME": True,
    "SECURE_BOOT": False,
    "SECURE_FLASH_ENC_ENABLED": False,
    "TPRGBW_DISABLE_VOLTAGE_CHECK": False,
    "TPRGBW_DISABLE_LED_LIMITS": False,
    "TPRGBW_LAB_CALIBRATION": True,
    "TPRGBW_LED_CAP_MW": 30000,
    "TPRGBW_BOARD_RESERVE_MW": 2000,
    "TPRGBW_AUX_POWER_MW": 24000,
    "TPRGBW_COMBINED_FULL_MW": 0,
    "TPRGBW_PD_UTILIZATION_PERCENT": 90,
    "TPRGBW_RED_MW": 9600,
    "TPRGBW_GREEN_MW": 10200,
    "TPRGBW_BLUE_MW": 9100,
    "TPRGBW_WHITE_MW": 19000,
}


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def write_json(path, data):
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def check_config(build):
    config = read_json(build / "config/sdkconfig.json")
    for key, value in REQUIRED_CONFIG.items():
        if config.get(key) != value:
            raise ValueError(f"Release requires {key}={value}, got {config.get(key)}")
    args = read_json(build / "flasher_args.json")
    if {int(k, 0): v for k, v in args["flash_files"].items()} != FLASH:
        raise ValueError("Unexpected USB flash layout")


def check_images(files, number):
    boot = files["bootloader.bin"]
    app = files[APP]
    for data in (boot, app):
        if data[:1] != b"\xe9" or data[12:14] != b"\x0d\x00" or len(data) % 4:
            raise ValueError("Expected ESP32-C6 images aligned to four bytes")
    if len(boot) > 0x8000 or len(app) > 940 * 1024 or len(app) % 4096:
        raise ValueError("Images do not fit the USB recovery layout")
    expected_table = LEGACY_TABLE_HASH if number < 3 else TABLE_HASH
    if sha256(files["partition-table.bin"]) != expected_table:
        raise ValueError("Unexpected partition table, check the NVS and OTA boundaries")
    if files["ota_data_initial.bin"] != b"\xff" * 0x2000:
        raise ValueError("Expected two empty OTA selection sectors")


def build_identity(app):
    # esp_app_desc_t starts at byte 32. Both fields are inside the signed app.
    return {
        "esp_idf": app[144:176].split(b"\0", 1)[0].decode("ascii"),
        "elf_sha256": app[176:208].hex(),
    }


def verified_release(folder, number):
    key = PUBLIC_KEY.read_bytes()
    if not key.startswith(b"-----BEGIN PUBLIC KEY-----") or b"PRIVATE KEY" in key:
        raise ValueError("Expected the public verification key only")
    meta = read_json(folder / "release.json")
    version = meta["version"]
    if not re.fullmatch(r"[0-9][0-9A-Za-z.-]*\+[1-9][0-9]*", version):
        raise ValueError(f"Invalid build name {version!r}")
    files = {Path(p).name: (folder / Path(p).name).read_bytes() for p in FLASH.values()}
    check_images(files, number)
    if {k: sha256(v) for k, v in files.items()} != meta["sha256"]:
        raise ValueError(f"{folder} differs from its release record")
    result = subprocess.run([sys.executable, "-m", "espsecure", "verify-signature", "--version",
                             "2", "--keyfile", PUBLIC_KEY, folder / APP],
                            capture_output=True, text=True)
    if result.returncode:
        raise ValueError(f"{folder} signature check failed\n{result.stdout}{result.stderr}")
    if number >= 9 and meta.get("build") != build_identity(files[APP]):
        raise ValueError("Build identity does not match the signed application")
    image, entry = package(files[APP], version, 0xFFF1, 0x5202)
    if entry["file_version"] != number or sha256(image) != meta["ota_sha256"]:
        raise ValueError("Zigbee update does not match the frozen release")
    return release_name(version), files, image, entry


def versions():
    return sorted(int(p.name) for p in RELEASES.iterdir() if p.name.isdecimal() and p.is_dir())


def board_record(revision):
    marker = f"TPRGBW-PCB-{revision}\n".encode("ascii")
    if revision not in REVISIONS or len(marker) != 16:
        raise ValueError(f"Unknown PCB revision {revision}")
    return marker + bytes(value ^ 0xff for value in marker)


def offline_archive(site, version, files, image, entry):
    """Provide an alternative for browsers without Web Serial and offline ZHA."""
    project = ROOT / "zigbee-lamp"
    flash_args = ["--flash-mode keep --flash-freq keep --flash-size keep"]
    with ZipFile(site / f"tprgbw-{version}.zip", "w") as archive:
        def add(name, data):
            # Use a fixed timestamp and permissions across checkouts and CI runs.
            info = ZipInfo(name)
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            archive.writestr(info, data, compress_type=ZIP_DEFLATED)

        for address, path in FLASH.items():
            name = Path(path).name
            flash_args.append(f"{address:#x} {name}")
            add(f"usb/{name}", files[name])
        add("usb/flash_args", "\n".join(flash_args) + "\n")
        for revision in REVISIONS:
            name = f"board-{revision}.bin"
            add(f"usb/{name}", board_record(revision))
            args = flash_args + [f"{BOARD_ADDRESS:#x} {name}"]
            add(f"usb/flash_args-{revision}", "\n".join(args) + "\n")
        add("zigbee_ota/tprgbw/" + entry["path"], image)
        add("zigbee_ota/tprgbw/index.json", json.dumps({"firmwares": [entry]}, indent=2) + "\n")
        add("configuration.example.yaml", (project / "home-assistant/configuration.yaml").read_bytes())
        add("OTA.md", (project / "OTA.md").read_bytes())
        for path in NOTICES:
            add(path, (ROOT / path).read_bytes())


def stage(build):
    """Copy only approved outputs. Leave the key and the full build tree offline."""
    check_config(build)
    project = read_json(build / "project_description.json")
    version = project["project_version"]
    entry, = read_json(build / "zha/index.json")["firmwares"]
    number = int(entry["file_version"])
    if number < FIRST_PUBLIC_BUILD or number <= max(versions(), default=0):
        raise ValueError("Increase TPRGBW_OTA_VERSION. Released numbers cannot be reused.")
    for existing in versions():
        if existing >= FIRST_PUBLIC_BUILD:
            previous = read_json(RELEASES / str(existing) / "release.json")
            if release_name(version) == release_name(previous["version"]):
                raise ValueError("Increase TPRGBW_VERSION. Published download names cannot be reused.")
    with tempfile.TemporaryDirectory(dir=RELEASES) as tmp:
        folder = Path(tmp)
        hashes = {}
        for path in FLASH.values():
            data = (build / path).read_bytes()
            name = Path(path).name
            (folder / name).write_bytes(data)
            hashes[name] = sha256(data)
        # Reconstruct the package from the signed app before trusting its filename.
        image, expected = package((folder / APP).read_bytes(), version, 0xFFF1, 0x5202)
        if entry != expected or (build / "zha" / expected["path"]).read_bytes() != image:
            raise ValueError("Local ZHA output is stale or mismatched")
        identity = {"esp_idf": project["git_revision"],
                    "elf_sha256": sha256((build / "zigbee-lamp.elf").read_bytes())}
        write_json(folder / "release.json", {
            "version": version, "build": identity, "sha256": hashes, "ota_sha256": sha256(image),
        })
        verified_release(folder, number)
        folder.rename(RELEASES / str(number))
    print(f"Prepared releases/{number} for review. Nothing uploaded.")


def usb_part(folder, name, address, data):
    (folder / name).write_bytes(data)
    return {
        "name": name, "address": address, "size": len(data), "sha256": sha256(data),
        # Espressif's serial protocol reports MD5 for flash readback.
        "md5": hashlib.md5(data, usedforsecurity=False).hexdigest(),
    }


def export(site, index_url, *, preview=False):
    """Keep published OTA URLs alive. Earlier bench images stay off Pages."""
    numbers = versions()
    if not numbers or numbers[-1] < FIRST_PUBLIC_BUILD:
        raise ValueError("Stage a public beta or newer build before building the guide")
    ota = site / "ota"
    ota.mkdir(parents=True, exist_ok=True)
    test_usb = None
    test_number = numbers[-2] if preview and len(numbers) >= 2 else None
    for number in numbers:
        if number < FIRST_PUBLIC_BUILD and number != test_number:
            continue
        version, files, image, entry = verified_release(RELEASES / str(number), number)
        if number >= FIRST_PUBLIC_BUILD:
            if (ota / entry["path"]).exists() and (ota / entry["path"]).read_bytes() != image:
                raise ValueError(f"Refusing to overwrite an existing OTA image for {version}")
            (ota / entry["path"]).write_bytes(image)
        # Only the local OTA test page uses a previous signed USB build.
        # Version 2 predates the board identity sector used by this installer.
        if number == test_number and number >= 3:
            test_usb = export_usb(site, version, number, files)
    notes = RELEASES / str(number) / "notes.txt"
    summary = notes.read_text(encoding="utf-8").strip() if notes.is_file() else ""
    if not preview and not summary:
        raise ValueError(f"Write a short release note in {notes} before publishing")
    if summary:
        entry["changelog"] = summary
    offline_archive(site, version, files, image, entry)
    filename = entry.pop("path")
    entry["binary_url"] = index_url.rsplit("/", 1)[0] + "/" + filename
    write_json(ota / "index.json", {"firmwares": [entry]})
    current = export_usb(site, version, number, files)
    current["changelog"] = entry["changelog"]
    return current, test_usb


def export_usb(site, version, number, files):
    # Pin the USB files to a version so an open tab cannot mix two releases.
    usb = site / "usb" / str(number)
    usb.mkdir(parents=True, exist_ok=True)
    parts = []
    for address, source in FLASH.items():
        name = Path(source).name
        parts.append(usb_part(usb, name, address, files[name]))
    boards = {
        rev: usb_part(usb, f"board-{rev}.bin", BOARD_ADDRESS, board_record(rev))
        for rev in REVISIONS
    }
    write_json(usb / "manifest.json", {"version": version, "parts": parts, "boards": boards})
    return {"firmware": version, "number": number,
            "manifest_hash": sha256((usb / "manifest.json").read_bytes())}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="Clean signed ESP-IDF build directory")
    stage(parser.parse_args().build)
