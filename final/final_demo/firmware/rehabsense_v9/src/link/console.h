// console.h - typed commands (Serial Monitor or Bluetooth TEXT) and Serial Plotter output.
//
// v8's comms.*, renamed. Every command, its reply and the plotter line are
// unchanged; v9 adds m / m? / mt for the ML shadow mode.
#pragma once

void console_begin();
void console_poll();          // read and run any typed command
void console_print_live();    // 20 Hz plotter line (if enabled)
void console_help();

// Bluetooth: queue a command (e.g. "n", "t110") to run as if typed in the Serial Monitor
void console_inject(const char *text);
int  console_read_injected(); // next queued character, or -1 (used while calibration waits)
