#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build_host
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}"

build_test() {
    name=$1
    shift
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
        -fno-sanitize-recover=all -I tests/host -I main -I components/stusb4531/include \
        -isystem "${ZIGBEE_INCLUDE:-managed_components/espressif__esp-zigbee-lib/include}" \
        "tests/test_$name.c" "$@" -lm -o "build_host/test_$name"
}

build_test light main/light_math.c
build_test identity main/board_identity.c
build_test attributes main/zigbee_lights.c main/light_control.c main/light_math.c
build_test modbus main/modbus.c main/rs485_settings.c
build_test uart -DLAMP_OTA_VERSION=11U main/rs485.c main/modbus.c
build_test rail_usb main/rail_usb.c
build_test power main/power_policy.c
build_test led_load main/led_load.c main/usb_settings.c main/power_policy.c
build_test rail_adc main/rail_adc.c
build_test rail main/rail_calibration.c main/usb_settings.c main/power_policy.c main/light_math.c
build_test board main/board.c main/power_policy.c main/light_math.c
build_test network main/zigbee_network.c
build_test pd main/pd_manager.c main/power_policy.c
build_test storage main/pd_startup.c main/aux_psu.c main/power_policy.c

build_host/test_light
build_host/test_identity
build_host/test_attributes
build_host/test_modbus
build_host/test_uart
build_host/test_rail_usb
build_host/test_power
build_host/test_led_load
build_host/test_rail_adc
build_host/test_rail
build_host/test_board
build_host/test_board sag
build_host/test_board pd
build_host/test_board mux
build_host/test_board handover
build_host/test_board load
build_host/test_board limit
build_host/test_board bench
build_host/test_network
build_host/test_network coordinator-restart
build_host/test_network recovery-deadline
build_host/test_network recovery-deadline no-reply
build_host/test_network recovery-deadline busy
build_host/test_network recovery-deadline no-memory
build_host/test_network offline
build_host/test_network leave-timeout
build_host/test_network removed
build_host/test_pd
build_host/test_pd retry
build_host/test_pd stalled
build_host/test_storage tests/fixtures/factory.bin tests/fixtures/startup-5v.bin
