# Bluetooth/FM tabletop radio

A mono tabletop radio built around the original ESP32-WROOM-32. It plays FM without a phone, reconnects to a paired Bluetooth source in the background, and uses two rotary encoders for everyday controls.

![Rendered OLED screens showing FM at 93.3 MHz and the alternating Bluetooth song and artist captions](images/oled-screens.png)

*128 × 64 OLED frames rendered by the firmware with sample track data.*

## Using the radio

The radio starts on **93.3 MHz at volume 5/15**. Pair a phone with **Bluetooth FM Radio** and press the tuning knob to listen to it. A Bluetooth connection alone leaves FM playing.

| Control | FM | Bluetooth |
| --- | --- | --- |
| Turn volume knob | Adjust volume, 0–15 | Adjust volume, 0–15 |
| Press volume knob | No action | Play or pause |
| Turn tuning knob | Tune in 200 kHz steps | No action |
| Press tuning knob | Switch to Bluetooth | Switch to FM |

Volume zero mutes both sources. The volume setting follows source changes, but the two inputs can differ in loudness. The radio remembers the tuned station until restart.

## Build

Use an ESP-IDF **v6.1.1** terminal with the original **ESP32** target. The project needs Classic Bluetooth A2DP. The checked-in [configuration](firmware/sdkconfig) enables the required Bluetooth features.

```sh
cd firmware
idf.py build
```

**Disconnect external VIN power before connecting programming USB.** See the [firmware guide](firmware/README.md) for flashing, pairing and a short functional test.

## Hardware and status

The assembled breadboard uses a PCM5102A DAC, RDA5807M FM tuner, TS5A23157 analog switch, PAM8302 amplifier, one 4 Ω speaker and an SSD1309 display. The ESP32 mixes stereo Bluetooth samples to mono. FM audio takes a separate analog path.

Both sources, controls, display and automatic reconnection have worked on the prototype. Output power, peak FM input voltage and long-duration operation still need bench verification. Bluetooth output runs at a fixed 44.1 kHz.

- [System design and wiring](docs/design.md) covers the signal paths, GPIO assignments and power connections.
- [Requirements and verification](docs/requirements.md) distinguishes observed behavior from unmeasured targets.
- [Firmware guide](firmware/README.md) covers operation, source files and known limitations.
