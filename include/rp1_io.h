#pragma once
#include "types.h"

/* RP1 peripheral GPIO/UART setup for sensor buses (GNSS/IMU/Touch without USB). */
#define RP1_GPIO_FUNC_SPI  0u
#define RP1_GPIO_FUNC_DPI  1u
#define RP1_GPIO_FUNC_UART 2u
#define RP1_GPIO_FUNC_I2C  3u
#define RP1_GPIO_FUNC_SYS  4u
#define RP1_GPIO_FUNC_RIO  5u
#define RP1_GPIO_FUNC_NULL 31u

void rp1_init(uintptr_t bar1_base);
bool rp1_is_mapped(void);
status_t rp1_gpio_set_func(uint32_t gpio, uint32_t funcsel);
status_t rp1_configure_sensor_buses(void);
uintptr_t rp1_uart0_base(void);
