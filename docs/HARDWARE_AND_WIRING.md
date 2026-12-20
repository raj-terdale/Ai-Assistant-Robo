# Hardware and Wiring

This pin map reflects the ESP32 firmware included in this repository. Disconnect battery/USB power before changing wiring. Confirm the labels and voltage limits on your exact modules.

## ESP32 pin map

| Module | Module pin | ESP32 GPIO | Notes |
|---|---|---:|---|
| INMP441 | WS / LRCLK | 15 | I2S word select |
| INMP441 | SD | 32 | Microphone data out |
| INMP441 | SCK / BCLK | 14 | I2S bit clock |
| INMP441 | L/R | GND | Channel selection used in the prototype |
| MAX98357A | BCLK | 26 | I2S bit clock |
| MAX98357A | LRC / WS | 25 | I2S word select |
| MAX98357A | DIN | 22 | I2S data in |
| L298N | IN1 | 27 | Left motor direction input 1 |
| L298N | IN2 | 18 | Left motor direction input 2 |
| L298N | ENA | 33 | Left motor enable; firmware sets HIGH |
| L298N | IN3 | 19 | Right motor direction input 1 |
| L298N | IN4 | 21 | Right motor direction input 2 |
| L298N | ENB | 13 | Right motor enable; firmware sets HIGH |
| Push button | One side | 4 | Other side to GND; firmware uses internal pull-up |

## Power and grounding

- Use a battery and regulator appropriate for the motors, ESP32, microphone and amplifier. Verify voltage and current ratings for every module.
- Connect grounds of the ESP32, motor driver, microphone, amplifier and regulated supplies together where required by the module design.
- Do not feed motor current through the ESP32 board or its 3.3 V regulator.
- Keep motor wiring away from microphone/I2S wiring where practical to reduce electrical noise.
- Use appropriate decoupling near motor driver and amplifier modules, following their datasheets/module guidance.
- Verify battery polarity and motor-driver wiring before powering the robot.

## Wiring reference images

### Power wiring

![AI robot power wiring diagram](images/power_wiring_diagram.png)

### System overview

![AI assistant robot system overview](images/system_overview.png)

### Project architecture

![AI assistant robot architecture](images/project_architecture.png)

> These diagrams are visual references. Use the pin table above and the labels printed on your actual modules as the wiring authority. Inspect every connection before applying power.
