"""Exercise zigpy's local or remote provider without a radio or live network."""

import asyncio
from contextlib import asynccontextmanager
import json
from pathlib import Path
import sys
from types import SimpleNamespace
from unittest.mock import patch
from urllib.parse import urljoin

import aiohttp
from zigpy.config import SCHEMA_OTA
from zigpy.ota import OTA
from zigpy.zcl.clusters.general import QueryNextImageCommand


async def check(provider, entry, data, app):
    version = entry["file_version"]
    config = SCHEMA_OTA({
        "providers": [],  # Isolate the test from all online providers.
        "extra_providers": [provider],
    })
    ota = OTA(config, None)
    lamp = SimpleNamespace(manufacturer="TPRGBW", model="TPRGBW v0.2")
    query = QueryNextImageCommand(field_control=0, manufacturer_code=0xFFF1,
                                  image_type=0x5202, current_file_version=version - 1)
    result = await ota.get_ota_images(lamp, query)
    upgrade, = result.upgrades
    image = upgrade.firmware
    assert image.serialize() == data
    assert image.header.file_version == version
    assert image.header.manufacturer_id == query.manufacturer_code
    assert image.header.image_type == query.image_type
    element, = image.subelements
    assert element.tag_id == 0
    assert bytes(element.data) == app
    if version >= 3:
        # Lamps can skip releases. Old ZHA interviews may still report the
        # original model string even after the board revision was recorded.
        versions = sorted({1, 5, 6, 7, 8, 9, 10, version - 1})
        for model in ("TPRGBW v0.2", "TPRGBW HW v0.2", "TPRGBW HW v0.3", "TPRGBW HW unknown"):
            lamp.model = model
            for previous in versions:
                if previous < version:
                    old = query.replace(current_file_version=previous)
                    match, = (await ota.get_ota_images(lamp, old)).upgrades
                    assert match.firmware.serialize() == data
        lamp.model = "TPRGBW HW v0.4"
        assert not (await ota.get_ota_images(lamp, query)).upgrades
        lamp.model = "TPRGBW v0.2"
    for bad_query in (query.replace(current_file_version=version),
                      query.replace(current_file_version=version + 1),
                      query.replace(manufacturer_code=0xFFF2),
                      query.replace(image_type=0x5203)):
        assert not (await ota.get_ota_images(lamp, bad_query)).upgrades
    lamp.model = "TPRGBW v0.1"
    assert not (await ota.get_ota_images(lamp, query)).upgrades
    print(f"{provider['type']} selected {version - 1} -> {version}, validated {len(data)} bytes,"
          " rejected same/older and mismatched devices: PASS")


async def check_site(site):
    import yaml

    sample = Path(__file__).resolve().parents[1] / "home-assistant/github.yaml"
    provider, = yaml.safe_load(sample.read_text())["zha"]["zigpy_config"]["ota"]["extra_providers"]
    index = json.loads((site / "ota/index.json").read_text())
    entry, = index["firmwares"]
    version = entry["file_version"]
    usb = site / "usb" / str(version)
    build = json.loads((usb / "manifest.json").read_text())["version"]
    name = f"tprgbw-{build}.ota"
    image = (site / "ota" / name).read_bytes()
    url = urljoin(provider["url"], name)
    assert "path" not in entry and entry["binary_url"] == url
    requested = []

    @asynccontextmanager
    async def get(session, target, **kwargs):
        requested.append(target)
        if target == provider["url"]:
            async def read_json(**kwargs):
                return index
            yield SimpleNamespace(json=read_json)
        else:
            assert target == url
            async def read_image():
                return image
            yield SimpleNamespace(read=read_image)

    with patch.object(aiohttp.ClientSession, "get", get):
        await check(provider, entry, image, (usb / "zigbee-lamp.bin").read_bytes())
    assert requested == [provider["url"], url]


if __name__ == "__main__":
    if sys.argv[1] == "--site":
        asyncio.run(check_site(Path(sys.argv[2])))
    else:
        build = Path(sys.argv[1]).resolve()
        index = build / "zha/index.json"
        entry, = json.loads(index.read_text())["firmwares"]
        provider = {"type": "zigpy_local", "index_file": str(index)}
        asyncio.run(check(provider, entry, (index.parent / entry["path"]).read_bytes(),
                          (build / "zigbee-lamp.bin").read_bytes()))
