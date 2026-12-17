# RTOS Thermal Monitor (STM32F412ZG, Keil RTX5)

Reads a thermistor module with timer-triggered ADC + DMA and runs four
RTOS tasks: control, alarm, console and 7-segment display.

## Features
- TIM2 triggers the ADC at 320 Hz; circular DMA fills a 32-sample buffer
- The DMA interrupt averages the samples and posts them to a message queue
- Control task converts to temperature and sets PWM output (green LED, PB0)
- Alarm LED (PB14) blinks at or above the limit
- UART console (115200): prints temperature every second; type L28 + Enter to set the limit to 28 C
- Mutex protects the shared UART; independent watchdog resets after about 2 s if sampling stalls

## Hardware
- Nucleo-F412ZG
- Thermistor module (AO -> PA0, VCC -> 3V3, GND -> GND)
- 7-segment display (common anode): a=PA12 b=PA11 c=PA5 d=PA6 e=PB12 f=PA7 g=PB11, with resistors

## Build
- Keil MDK, device STM32F412ZG
- Manage Run-Time Environment: CMSIS CORE and CMSIS RTOS2 (Keil RTX5)
- Add thermal_monitor.c, build and flash

## Calibration
Set ADC_ROOM (raw ADC at room temperature) and T_ROOM (room temperature in C)
at the top of the file. Single-point calibration with BETA = 3950; accuracy
against a reference thermometer has not been measured.

## Sample output
[paste about 10 lines from your log]
