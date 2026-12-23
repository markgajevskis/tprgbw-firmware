#pragma once
#include "esp_err.h"
typedef void *i2c_master_bus_handle_t;
typedef struct { int i2c_port, sda_io_num, scl_io_num, clk_source, glitch_ignore_cnt; } i2c_master_bus_config_t;
enum { I2C_NUM_0, I2C_CLK_SRC_DEFAULT };
esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *cfg, i2c_master_bus_handle_t *bus);
