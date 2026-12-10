// app.h - start-up and the 100 Hz main loop.
#pragma once

void app_setup();
void app_loop();

// One control step after the sensors have been read: calibration prompt, fault
// handling, auto-pause, ML, rep counting, adaptive target, guided pace and the
// plotter line. app_loop() calls it every tick; the host tests call it directly.
// button: the BOOT button was pressed this tick.
void app_session_step(bool button);
