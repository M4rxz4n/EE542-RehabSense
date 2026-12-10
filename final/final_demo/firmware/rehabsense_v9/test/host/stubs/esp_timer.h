#pragma once
#include <stdint.h>
extern uint64_t g_simUs;
static inline int64_t esp_timer_get_time(void) { return (int64_t)g_simUs; }
