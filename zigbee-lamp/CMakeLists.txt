# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.22)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

list(APPEND SDKCONFIG_DEFAULTS "sdkconfig.defaults")
set(COMPONENTS main)

# Keep the user-facing version independent of the Zigbee file counter.
# Existing receivers require +N in the signed ESP application descriptor.
set(TPRGBW_VERSION "0.1.4")
if(NOT DEFINED TPRGBW_OTA_VERSION)
    set(TPRGBW_OTA_VERSION 15)
endif()
if(NOT TPRGBW_OTA_VERSION MATCHES "^[1-9][0-9]*$" OR TPRGBW_OTA_VERSION GREATER 4294967294)
    message(FATAL_ERROR "TPRGBW_OTA_VERSION must be a positive Zigbee file version")
endif()
set(TPRGBW_MANUFACTURER 0xFFF1) # Local development identifier
set(TPRGBW_IMAGE_TYPE 0x5202)   # Shared by compatible TPRGBW v0.2 and v0.3 boards
set(PROJECT_VER "${TPRGBW_VERSION}+${TPRGBW_OTA_VERSION}")
project(zigbee-lamp)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/sdkconfig.defaults")

if(NOT CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE OR NOT CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT
    OR NOT CONFIG_SECURE_BOOT_BUILD_SIGNED_BINARIES OR NOT CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME)
    message(FATAL_ERROR "ZHA OTA requires signed applications and rollback. Use the clean build command in OTA_DEVELOPMENT.md.")
endif()
get_filename_component(signing_key "${CONFIG_SECURE_BOOT_SIGNING_KEY}" ABSOLUTE
                       BASE_DIR "${PROJECT_SOURCE_DIR}")
if(NOT EXISTS "${signing_key}")
    message(FATAL_ERROR "Missing OTA signing key. Restore the original key, or follow first-time setup in OTA_DEVELOPMENT.md.")
endif()

if(CONFIG_TPRGBW_DISABLE_VOLTAGE_CHECK OR CONFIG_TPRGBW_DISABLE_LED_LIMITS)
    message(WARNING "TPRGBW debug build. Check the power settings before flashing. "
                    "DISABLE_VOLTAGE_CHECK=${CONFIG_TPRGBW_DISABLE_VOLTAGE_CHECK} "
                    "DISABLE_LED_LIMITS=${CONFIG_TPRGBW_DISABLE_LED_LIMITS}")
endif()

idf_build_get_property(python PYTHON)
set(app_image "${CMAKE_BINARY_DIR}/${PROJECT_NAME}.bin")
add_custom_target(zha_ota ALL
    COMMAND "${python}" -m espsecure verify-signature --version 2 --keyfile "${signing_key}" "${app_image}"
    COMMAND "${python}" "${PROJECT_SOURCE_DIR}/tools/pack_zha.py"
            "${app_image}" "${CMAKE_BINARY_DIR}/zha" "${PROJECT_VER}"
            "${TPRGBW_MANUFACTURER}" "${TPRGBW_IMAGE_TYPE}"
    DEPENDS gen_project_binary
    COMMENT "Verifying the signed application and generating the local ZHA OTA index"
    VERBATIM)
