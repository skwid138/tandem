#pragma once

// Native experiment: the one ESP-IDF GPIO call the firmware makes (to set the
// radio's NSS output latch before the pin becomes an output).

#include <cstdint>

#include "esp_err.h"

typedef enum : int { GPIO_NUM_NC = -1, GPIO_NUM_MAX = 49 } gpio_num_t;
esp_err_t gpio_set_level(gpio_num_t gpio, std::uint32_t level);
