// harness.h - shared between the stubs and the scenario driver.
#pragma once
#include <string>

void tr_event(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const std::string &tr_text();
void tr_flush_serial();
void sim_type(const char *line);     // queue a typed command (as if from the Serial Monitor)
extern bool g_button;                // BOOT button held this tick
