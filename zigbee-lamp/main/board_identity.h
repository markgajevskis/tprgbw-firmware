#pragma once

#include <stdint.h>

typedef struct {
    uint8_t hw_version;    /* Basic HWVersion, zero means unrecorded. */
    const char *zcl_model; /* Length-prefixed string, valid for the life of the application. */
} board_identity_t;

const board_identity_t *board_identity_read(void);
