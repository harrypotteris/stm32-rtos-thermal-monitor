# RTOS Thermal Monitor (STM32F412ZG, Keil RTX5)

A real-time temperature monitor on the STM32 Nucleo-F412ZG. A thermistor is sampled by a timer-triggered ADC with DMA, and four RTOS tasks show the temperature on a 7-segment display, scale a PWM output, raise an over-temperature alarm and accept commands over UART. A watchdog resets the board if sensing stalls.

Single source file: `thermal_monitor.c`. Peripherals are configured directly through CMSIS register access (no HAL).

## Features

- **Timer-triggered ADC with DMA:** TIM2 triggers ADC1 channel 0 at 320 Hz; DMA2 Stream 0 fills a 32-sample circular buffer without CPU involvement.
- **Averaging in the interrupt:** when the buffer is full (every 100 ms) the DMA interrupt averages the 32 samples and posts the result to an RTOS message queue.
- **Temperature conversion:** the control task converts the averaged ADC value to degrees Celsius with the thermistor beta equation, using a one-point room-temperature calibration.
- **PWM output:** TIM3 channel 3 (25 kHz) drives the on-board green LED on PB0. Its brightness represents a fan speed that follows the temperature (see below).
- **Alarm:** the on-board red LED (PB14) blinks while the temperature is at or above the limit.
- **7-segment display:** shows the tens digit, then the units digit, then pauses, and repeats.
- **UART console (115200 8N1):** logs once per second and accepts `L<temp>` + Enter to change the alarm limit at run time.
- **Watchdog:** the independent watchdog (about 2 s) is fed only by the control task, so it resets the board if sampling or control stops.
- **Sensor fault handling:** an ADC reading of 0 or 4095 (disconnected or shorted sensor) forces the PWM output to 100%.

## System overview

```
TIM2 (320 Hz) --trigger--> ADC1 (PA0) --DMA2--> adc_buf[32]
                                                    |
                                  DMA transfer-complete interrupt
                                  (average of 32 samples, every 100 ms)
                                                    |
                                               adcQueue
                                                    |
                                              controlTask
                          temperature -> PWM duty (TIM3 CH3, PB0) -> feeds watchdog
                                                    |
                                             temp_x10 (shared)
                                  /                 |                  \
                           alarmTask          displayTask          consoleTask
                        red LED (PB14)       7-segment display     UART log + commands

USART3 RX interrupt --> rxQueue --> consoleTask
```

### Tasks

| Task | Priority | What it does |
|---|---|---|
| `controlTask` | Above normal | Waits on `adcQueue`, converts to temperature, sets PWM duty, feeds the watchdog |
| `alarmTask` | Normal | Every 200 ms, toggles the red LED if temperature is at or above the limit, otherwise turns it off |
| `consoleTask` | Normal | Reads characters from `rxQueue`, parses `L<temp>`, and prints a status line every second |
| `displayTask` | Below normal | Shows the tens digit, blank, units digit, blank, then a pause |

The control task has the highest priority so a slow display or console can never delay sensing or the watchdog feed.

### RTOS objects

| Object | Purpose |
|---|---|
| `adcQueue` (4 x `uint16_t`) | Passes averaged ADC values from the DMA interrupt to `controlTask` |
| `rxQueue` (32 x `char`) | Passes received UART characters from the USART3 interrupt to `consoleTask` |
| `uartMutex` | Ensures only one task writes to the UART at a time |

The interrupt handlers call `osMessageQueuePut` with a zero timeout, so they never block. If a queue is full, the new item is dropped.

### PWM output (simulated fan)

With the limit set to `L`:

| Temperature | PWM duty |
|---|---|
| Below `L - 5` | 0% |
| `L - 5` | 40% |
| Rising | +6% per degree C |
| `L + 5` or above | 100% |

There is no physical fan. The duty cycle is shown as the brightness of the on-board green LED.

## Hardware

- STM32 Nucleo-F412ZG (16 MHz internal oscillator)
- Thermistor module with analog output (pins: AO, DO, GND, VCC)
- One common-anode 7-segment digit with a resistor on each segment
- On-board LEDs (green on PB0, red on PB14) and the ST-Link virtual COM port

### Connections

| Signal | Pin |
|---|---|
| Thermistor module AO | PA0 (ADC1 channel 0) |
| Thermistor module VCC / GND | 3V3 / GND (DO is not connected) |
| Segment a | PA12 |
| Segment b | PA11 |
| Segment c | PA5 |
| Segment d | PA6 |
| Segment e | PB12 |
| Segment f | PA7 |
| Segment g | PB11 |
| Display common | 3V3 |
| PWM output (green LED) | PB0 (TIM3 CH3, AF2) |
| Alarm (red LED) | PB14 |
| UART console | USART3 on PD8 (TX) / PD9 (RX), through the ST-Link virtual COM port |

The display is common anode, so a segment lights when its pin is driven low.

## Build and flash

1. Open Keil MDK and create a project for the **STM32F412ZG**.
2. In **Manage Run-Time Environment** enable **CMSIS: CORE** and **CMSIS: RTOS2 (API) with Keil RTX5**, plus the device startup.
3. Add `thermal_monitor.c` to the project and remove any other file that defines `main`.
4. If tasks fail to start, increase **Global Dynamic Memory** in `RTX_Config.h`.
5. Build and flash through the ST-Link.

## Calibration

The temperature is computed from the thermistor beta equation. Two constants at the top of the file set the reference point:

```c
#define ADC_ROOM   3439.0f   // averaged ADC reading at room temperature
#define T_ROOM     25.0f     // actual room temperature in C
#define BETA       3950.0f   // typical thermistor constant
```

To calibrate:

1. Leave the sensor in the room for 5 minutes or more.
2. Read the stable ADC value (for example with `adc_buf[0]` in the debugger watch window).
3. Set `ADC_ROOM` to that value and `T_ROOM` to your room temperature, then rebuild.

If the temperature falls when you warm the sensor, change `logf(ratio)` to `-logf(ratio)` in `controlTask`.

## Usage

1. Connect a serial terminal (for example PuTTY) to the ST-Link COM port at **115200, 8N1**.
2. The board prints a status line every second.
3. Type `L28` and press Enter to set the alarm limit to 28 C. The firmware replies `Limit updated`.

Only limits from 1 to 99 are accepted.

## Sample output

Steady room temperature:

```
T=22.9 C  limit=35  fan=0%
T=22.8 C  limit=35  fan=0%
T=22.9 C  limit=35  fan=0%
T=22.6 C  limit=35  fan=0%
T=22.6 C  limit=35  fan=0%
```

Warming the sensor with a finger (limit = 35 C), showing the PWM output following the temperature:

```
T=26.8 C  limit=35  fan=0%
T=28.7 C  limit=35  fan=0%
T=29.3 C  limit=35  fan=0%
T=30.4 C  limit=35  fan=42%
T=30.9 C  limit=35  fan=45%
T=31.4 C  limit=35  fan=48%
T=31.9 C  limit=35  fan=51%
```

## Testing

Tested on hardware with a serial log:

- Steady-state reading at room temperature settles to 22.6 C with about +/-0.1 C of noise.
- Warming the bead raised the reading to about 32 C and the PWM output rose with it; cooling the bead brought it back down.
- The 7-segment display, serial log and PWM output all ran concurrently under RTX5.

## Known limitations

- **One-point calibration.** Accuracy has not been measured against a reference thermometer, so no accuracy figure is claimed. Readings far from the calibration temperature will be less accurate because the beta value is a typical one.
- **Occasional spikes.** A few isolated readings far above the surrounding values appeared in one log while the sensor and wires were being handled. This looks like a loose jumper connection rather than a real temperature change, and there is no spike filtering in the firmware.
- **No physical fan.** PWM output is demonstrated on an LED.
- **Single digit display.** Only one 7-segment digit is driven, so the two digits are shown one after the other.
- **No automated tests.** Verification so far is manual, using the serial log and the LEDs.

## Possible improvements

- Reject readings that jump implausibly between consecutive 100 ms blocks.
- Calibrate against a reference thermometer at two or more temperatures.
- Drive a real fan through a MOSFET with a flyback diode.
- Add a second display digit with multiplexing.
- Measure alarm response time and CPU load.
