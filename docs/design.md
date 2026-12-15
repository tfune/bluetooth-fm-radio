# System design and wiring

The prototype uses the original ESP32-WROOM-32 development board. The ESP32 generates Bluetooth audio digitally and controls the FM tuner over I2C. The FM audio signal stays analog from the tuner to the speaker amplifier.

## Signal paths

```mermaid
flowchart LR
    Phone[Phone] <-->|A2DP and AVRCP| MCU[ESP32-WROOM-32]
    Knobs[Two KY-040 encoders] -->|GPIO| MCU
    MCU -->|I2C| Screen[SSD1309 OLED]
    MCU -->|I2S| DAC[PCM5102A]
    MCU -->|I2C| FM[RDA5807M]
    Antenna[Telescopic antenna] --> FM
    DAC -->|Left output| BTInput[Coupling and attenuation]
    FM -->|Left output| FMInput[Coupling and attenuation]
    BTInput -->|NC1| Switch[TS5A23157]
    FMInput -->|NO1| Switch
    MCU -->|GPIO14| Switch
    Switch -->|COM1 through C5| Amp[PAM8302]
    Amp --> Speaker[4 ohm mono speaker]
```

## Pin map

The [firmware pin definitions](../firmware/main/radio_pins.h) follow schematic revision 1.1.

| ESP32 GPIO | Signal | Connection |
| --- | --- | --- |
| 23 | BCK | PCM5102A bit clock |
| 18 | WS | PCM5102A LRCK |
| 19 | DOUT | PCM5102A DIN |
| 21 | SDA | RDA5807M and SSD1309 |
| 22 | SCL | RDA5807M and SSD1309 |
| 14 | AUDIO_SEL | TS5A23157 IN1, 10 kΩ pull-down |
| 33 / 25 / 26 | VOL | CLK / DT / SW |
| 34 / 35 / 32 | TUNE | CLK / DT / SW |
| 27 | Unused | Leave disconnected |

Both KY-040 modules use 3.3 V and active-low buttons. GPIO34 and GPIO35 are input-only and have no internal pull-ups. The firmware uses the existing external pull-ups.

The shared I2C bus runs at 100 kHz. The tuner acknowledged 7-bit addresses `0x10` and `0x11`. The driver uses indexed access at `0x11`. The 2.42-inch SSD1309 display acknowledged `0x3C`. The firmware probes `0x3D` at startup but drives only `0x3C`.

## Audio conditioning

A 10 kΩ / 10 kΩ divider across 3.3 V and ground establishes AUDIO_BIAS. C1 (100 µF) filters the midpoint. The measured idle bias was 1.64 V.

| Path | Series components | Bias connection |
| --- | --- | --- |
| Bluetooth | DAC LOUT → C2 (1 µF) → R3 (10 kΩ) → NC1 | R4 (10 kΩ) from NC1 to AUDIO_BIAS |
| FM | Tuner LOUT → C3 (1 µF) → added attenuation resistor → NO1 | R5 (10 kΩ) from NO1 to AUDIO_BIAS |
| Shared | COM1 → C5 (1 µF, nonpolarized) → amplifier A+ | Amplifier A− to ground |

The prototype gained a series resistor after revision 1.1 to reduce FM loudness. The proposed value was 50 kΩ. Confirm the installed value before releasing a parts list. Keep C5 in place to isolate the amplifier input from the switch bias.

GPIO14 LOW selects Bluetooth and HIGH selects FM. IN2 is grounded and the second switch channel is unused. The firmware starts LOW with Bluetooth muted, tunes FM, changes the switch and then restores the requested level.

## Power and speaker

- USB-C 5 V passes through the rocker switch to ESP32 VIN and the PAM8302 supply. C4 (470 µF) is across the 5 V rail. The board regulator supplies the 3.3 V rail.
- Use one power source at a time. Disconnect external VIN before using programming USB.
- The amplifier is always enabled. Leave SD disconnected. Its internal pull-up is on the amplifier supply.
- Connect the 4 Ω, 3 W speaker across SPK+ and SPK−. Neither terminal is ground. Never attach a grounded oscilloscope clip to either speaker terminal.
- Confirm supply stability, temperature and audio levels under load before permanent assembly. Repeat reception tests with the final antenna position.
