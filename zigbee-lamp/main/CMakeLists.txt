idf_component_register(
    SRCS "zigbee-lamp.c" "zigbee_network.c" "zigbee_lights.c" "board.c" "board_identity.c" "light_math.c"
         "power_policy.c" "led_load.c" "usb_settings.c" "rail_adc.c" "rail_calibration.c" "rail_usb.c"
         "pd_manager.c" "pd_startup.c"
         "aux_psu.c" "zigbee_ota.c" "ota_update.c" "light_control.c"
         "modbus.c" "rs485.c" "rs485_settings.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_timer nvs_flash esp_partition esp_driver_gpio esp_driver_usb_serial_jtag
                  esp_driver_ledc esp_driver_uart esp_adc esp_hw_support stusb4531 app_update
)
target_compile_definitions(${COMPONENT_LIB} PRIVATE LAMP_VERSION="${TPRGBW_VERSION}"
    LAMP_OTA_VERSION=${TPRGBW_OTA_VERSION}U LAMP_OTA_MANUFACTURER=${TPRGBW_MANUFACTURER}U
    LAMP_OTA_IMAGE_TYPE=${TPRGBW_IMAGE_TYPE}U)
