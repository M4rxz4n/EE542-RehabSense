// Shared PCB pin map for the bring-up sketches (from rehabsense-main.kicad_pcb).
// Copy this file next to each sketch's .ino (the IDE only sees files in the sketch folder).
#pragma once
constexpr int SDA0 = 5, SCL0 = 6;   // main board: BMI270 U4 (0x68) + DRV2605L U5 (0x5A)
constexpr int SDA1 = 7, SCL1 = 8;   // FFC -> second board: BMI270 (0x69) + DRV2605L (0x5A)
constexpr int EMG1 = 3;             // CH1 Tri-Electrode1 = triceps (OUT1 via JP5)
constexpr int EMG2 = 9;             // CH2 Tri-Electrode2 = biceps  (OUT2 via OUT2 jumper)
constexpr int LED  = 21;            // XIAO user LED, active LOW
