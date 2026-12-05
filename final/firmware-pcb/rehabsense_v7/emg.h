// emg.h - biceps EMG (PCB: Tri-Electrode2/GPIO9 by default; breadboard: MyoWare ENV).
#pragma once

extern float emgMv;              // smoothed reading, mV
extern float emgPct;             // % of calibrated maximum contraction
extern float emgRestMv, emgMaxMv;  // set by calibration
extern float emgRestSd;          // rest noise (SD, mV), set by calibration
extern bool  emgOn;              // [FC1] biceps "on": adaptive, with hysteresis and timing
extern float emgOnMv, emgOffMv;  // current on / off thresholds, mV

void  emg_begin();
float emg_read_mv();             // one averaged raw reading
void  emg_update();              // smoothing + % of max

extern float emgTriMv;           // envelope of the OTHER PCB channel, mV (shown in e, not used for scoring)
extern int   emgScoreCh;         // PCB channel used for scoring: 0 = Tri-Electrode1/GPIO3, 1 = Tri-Electrode2/GPIO9
bool emg_set_channel(int n);     // n = 1 or 2 (PCB build only); false if not possible
int  emg_ch_gpio(int ch);        // GPIO of channel 0/1
const char *emg_ch_jumper(int ch);   // jumper that connects channel 0/1 to the XIAO
const char *emg_source_name();   // for the boot banner
