// pins.h - every pin number in one place.
//
// The firmware builds for two boards, picked automatically by the board you choose in the
// Arduino IDE:
//
//   XIAO_ESP32S3            -> the custom PCB (rehabsense-main + rehabsense-second)
//   ESP32S3 Dev Module      -> the breadboard (same pins as v6)
//
// PCB pin map, read from rehabsense-main.kicad_pcb / rehabsense-second.kicad_pcb
// (pad nets of U3 = XIAO_ESP32_S3):
//   D2  GPIO3  ADC1  CH1 = Tri-Electrode1 jack = TRICEPS, OUT1 through JP5  (or EXTERN1 pin 2 if JP5 is open)
//   D4  GPIO5  SDA0  main-board BMI270 (U4, SDO -> 100k to GND = 0x68) + DRV2605L U5 (0x5A)
//   D5  GPIO6  SCL0
//   D8  GPIO7  SDA1  FFC to the second board: BMI270 (U1, SDO -> 100k to 3V3 = 0x69) + DRV2605L U2 (0x5A)
//   D9  GPIO8  SCL1
//   D10 GPIO9  ADC2  CH2 = Tri-Electrode2 jack = BICEPS, OUT2 through the OUT2 jumper (or EXTERN2 pin 2)
//   2.2k pull-ups on all four I2C lines are on the main board.
#pragma once
#include <stdint.h>

// EMG source
//   RS_EMG_RAW : the PCB's own front end. OUT1/OUT2 are the band-passed raw EMG,
//                centred on ampref (~1.5 V). The firmware samples at 1 kHz and
//                builds the envelope itself (emgdsp.cpp).
//   RS_EMG_ENV : a MyoWare 2.0 ENV output (breadboard, or a MyoWare plugged into
//                EXTERN1 on the PCB with JP5 left open). Read directly, as in v6.
#define RS_EMG_RAW 1
#define RS_EMG_ENV 2

#if defined(ARDUINO_XIAO_ESP32S3)
  #define RS_BOARD_NAME "custom PCB (XIAO ESP32S3)"
  #ifndef RS_EMG_SRC
    #define RS_EMG_SRC RS_EMG_RAW
  #endif
  constexpr int PIN_I2C1_SDA = 5;    // bus 0 (Wire):  main-board IMU + haptic #1
  constexpr int PIN_I2C1_SCL = 6;
  constexpr int PIN_I2C2_SDA = 7;    // bus 1 (Wire1): second board over the FFC
  constexpr int PIN_I2C2_SCL = 8;
  constexpr int PIN_EMG_CH1 = 3;  // ADC1_CH2, Tri-Electrode1 (triceps)
  constexpr int PIN_EMG_CH2 = 9; // ADC1_CH8, Tri-Electrode2 (biceps, scored)
  constexpr int PIN_BUTTON = 0;      // BOOT button on the XIAO
  constexpr int PIN_LED    = 21;     // XIAO user LED (orange), active LOW
  constexpr bool LED_ACTIVE_LOW = true;
#else
  #define RS_BOARD_NAME "breadboard (ESP32-S3-DevKitC-1)"
  #ifndef RS_EMG_SRC
    #define RS_EMG_SRC RS_EMG_ENV
  #endif
  constexpr int PIN_I2C1_SDA = 8;    // bus 0 (Wire):  upper-arm IMU + haptic #1
  constexpr int PIN_I2C1_SCL = 9;
  constexpr int PIN_I2C2_SDA = 17;   // bus 1 (Wire1): forearm IMU + haptic #2, 4-wire cable
  constexpr int PIN_I2C2_SCL = 18;
  constexpr int PIN_EMG_CH1 = 4;  // MyoWare ENV or the custom board's ENV_A
  constexpr int PIN_EMG_CH2 = 5; // ENV_B on the breadboard (read only in RAW mode tests)
  constexpr int PIN_BUTTON = 0;      // BOOT button on the DevKit
  constexpr int PIN_LED    = -1;     // RGB LED not used
  constexpr bool LED_ACTIVE_LOW = false;
#endif

constexpr uint32_t I2C_HZ = 400000;
