/*
 * rehab_ml_selftest_arduino.c - builds the generated self-test for the Arduino core.
 *
 * Hand-written, not generated: sync_ml.sh does not touch it. The generated
 * self-test (rehab_ml_selftest_impl.h, a verbatim copy of rehab_ml_selftest.c)
 * logs with ESP_LOGI. Under the Arduino core that is compiled out at the
 * default log level and, when it does print, goes to UART0 rather than the USB
 * Serial Monitor. Redirect it to rml_log_printf() (ml.cpp), which prints
 * through Log, before the generated file is included. Its own
 * #include "esp_log.h" is then a no-op behind the include guard.
 */
#include "esp_log.h"
#include "esp_timer.h"

void rml_log_printf(const char *tag, const char *fmt, ...);

#undef ESP_LOGI
#define ESP_LOGI(tag, fmt, ...) rml_log_printf(tag, fmt, ##__VA_ARGS__)

#include "rehab_ml_selftest_impl.h"
