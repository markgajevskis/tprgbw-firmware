#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
build=${1:-build_zha}
index="$build/ota/index.json"
if [ ! -f "$index" ]; then index="$build/zha/index.json"; fi
version=$(python3 -c 'import json,sys; print(int(json.load(open(sys.argv[1]))["firmwares"][0]["file_version"]))' "$index")
if [ "$index" = "$build/ota/index.json" ]; then
    app="$build/usb/$version"
    name=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["version"])' "$app/manifest.json")
    image="$build/ota/tprgbw-$name.ota"
else
    app=$build
    name=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["firmwares"][0]["path"])' "$index")
    image="$build/zha/$name"
fi
previous=$((version - 1))
echo "Testing OTA from +$previous to +$version"
mkdir -p build_host
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-sanitize-recover=all -I tests/host -I main \
    -isystem "${ZIGBEE_INCLUDE:-managed_components/espressif__esp-zigbee-lib/include}" \
    -DLAMP_OTA_VERSION="${previous}U" -DLAMP_OTA_MANUFACTURER=0xFFF1U -DLAMP_OTA_IMAGE_TYPE=0x5202U \
    tests/test_ota.c main/ota_update.c main/zigbee_ota.c -o build_host/test_ota
build_host/test_ota "$image" "$app/zigbee-lamp.bin"
