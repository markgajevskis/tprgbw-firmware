"""Wrap the verified ESP application in a Zigbee Upgrade Image for zigpy_local."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import struct


FIRST_PUBLIC_BUILD = 11


def release_name(version: str) -> str:
    """Keep the original filenames for private builds and the signed +N inside the app."""
    name, separator, counter = version.rpartition("+")
    if not separator or not re.fullmatch(r"[1-9][0-9]*", counter):
        raise ValueError(f"Missing OTA counter in {version!r}")
    if int(counter) < FIRST_PUBLIC_BUILD:
        return version
    if not re.fullmatch(r"(?:0|[1-9][0-9]*)(?:\.(?:0|[1-9][0-9]*)){2}", name):
        raise ValueError(f"Expected major.minor.patch in {version!r}")
    return name


def package(app: bytes, version: str, manufacturer: int, image_type: int):
    # ESP-IDF places esp_app_desc_t after the image and first segment headers.
    magic, signed_version, project = struct.unpack_from("<I12x32s32s", app, 32)
    if (magic != 0xABCD5432 or project.split(b"\0")[0] != b"zigbee-lamp"
            or signed_version.split(b"\0")[0] != version.encode("ascii")):
        raise ValueError("ESP image does not match the lamp project and release")
    name = release_name(version)
    file_version = int(version.rsplit("+", 1)[1])
    if not 0 < file_version < 0xFFFFFFFF or len(name) > 16 or len(version) > 31:
        raise ValueError("Invalid OTA version or Basic cluster build ID")
    # Standard fixed header, no optional fields, one Upgrade Image element.
    header = struct.pack("<IHHHHHIH32sI", 0x0BEEF11E, 0x0100, 56, 0,
                         manufacturer, image_type, file_version, 2,
                         f"TPRGBW {name}".encode("ascii"), len(app) + 62)
    image = header + struct.pack("<HI", 0, len(app)) + app
    entry = {
        "path": f"tprgbw-{name}.ota",
        "manufacturer_id": manufacturer,
        "image_type": image_type,
        "file_version": file_version,
        "file_size": len(image),
        "checksum": "sha3-256:" + hashlib.sha3_256(image).hexdigest(),
        "manufacturer_names": ["TPRGBW"],
        # Older interviews cached "TPRGBW v0.2" on both PCB revisions.
        "model_names": ["TPRGBW v0.2", "TPRGBW HW v0.2", "TPRGBW HW v0.3", "TPRGBW HW unknown"],
        "changelog": f"TPRGBW v0.2 and v0.3 firmware {name}",
    }
    return image, entry


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("version")
    parser.add_argument("manufacturer", type=lambda s: int(s, 0))
    parser.add_argument("image_type", type=lambda s: int(s, 0))
    args = parser.parse_args()
    image, entry = package(args.app.read_bytes(), args.version, args.manufacturer, args.image_type)
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / entry["path"]).write_bytes(image)
    # Publish the index last so a reader can only discover a complete file.
    index = args.output / "index.json"
    temp = index.with_suffix(".tmp")
    temp.write_text(json.dumps({"firmwares": [entry]}, indent=2) + "\n")
    temp.replace(index)
    print(f"ZHA image {entry['path']} ({len(image)} bytes), local index {index}")


if __name__ == "__main__":
    main()
