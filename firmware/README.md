# ESP32 radio firmware

Open this directory as the ESP-IDF project. Use the original ESP32 target with ESP-IDF v6.1.1. The [project configuration](sdkconfig) is tracked. All firmware dependencies come from ESP-IDF.

## Build and flash

In an initialized ESP-IDF shell, run these commands from `firmware/`.

```sh
idf.py --version
idf.py build
```

The application image is `build/bluetooth_fm_radio.bin`. To install it on the prototype, disconnect external VIN power first and use programming USB only. Replace `COM3` with the board's serial port if needed.

```sh
idf.py -p COM3 flash monitor
```

Exit the monitor with `Ctrl+]`. A normal flash with the current partition layout retains NVS. If NVS initialization fails, startup stops and logs the error. The firmware does not erase pairing data to recover.

## Functional test

1. **Boot.** Check for FM at 93.3 MHz and volume 05. If tuner initialization or tuning fails, check the serial log. Bluetooth is the fallback at 1/15.
2. **Tune.** Turn TUNE one click clockwise to 93.5 MHz and one click back. Try a strong local station with the antenna extended. The frequency stops at the band limits.
3. **Pair.** Select **Bluetooth FM Radio** on the phone. Press TUNE to switch to Bluetooth. Check for the Bluetooth symbol and connection status. Start music on the phone and test VOL press to pause and resume.
4. **Display.** Check that title and artist alternate when the phone supplies both. Disconnect the phone to check that the screen clears to NO DEVICE.
5. **Volume and switching.** Start low. Turn VOL down to zero and verify MUTE. Increase one step and switch sources repeatedly. Check that volume follows the source and the station survives a round trip. A matching volume number does not guarantee equal loudness.
6. **Reconnect.** Reconnect the phone, then reset the radio with phone Bluetooth enabled. Check that the radio starts in FM and the phone reconnects in the background. A deliberate phone disconnect should stop retries.

See [wiring and signal paths](../docs/design.md) and [verification status](../docs/requirements.md) for the remaining bench tests.

## Implementation

| File | Responsibility |
| --- | --- |
| [main.c](main/main.c) | Startup, application state, analog source selection and shared I2C bus |
| [bluetooth.c](main/bluetooth.c) | Classic A2DP sink, AVRCP controls and metadata, bonding and reconnection policy |
| [audio.c](main/audio.c) | PCM ring buffer, stereo averaging, gain and I2S output |
| [fm.c](main/fm.c) | RDA5807M initialization, tune completion, mute and gain |
| [encoders.c](main/encoders.c) | Quadrature sampling every 500 µs, 25 ms button debounce and queued events |
| [oled.c](main/oled.c) | SSD1309 framebuffer, glyphs, scrolling and changed-page transfers |
| [radio_pins.h](main/radio_pins.h) | GPIO assignments |
| [track.h](main/track.h) | Fixed-size title and artist buffers |

The application task owns the tuner and OLED. The Bluetooth callback copies incoming PCM into a 16 KiB ring buffer without waiting for space. The audio task averages each pair of 16-bit samples using 32-bit arithmetic, applies the shared level and duplicates mono into both I2S slots. The output clock is fixed at 44.1 kHz. The firmware logs a negotiated 48 kHz stream but does not reconfigure I2S for it.

FM uses a 100 kHz hardware channel grid from 87.0 MHz. The controls step by two channels to reach the odd tenths of the US broadcast band. While FM plays, Bluetooth PCM is muted and a connected phone may continue playing. Switching back restores the selected volume.

## Reconnection and display

A reset ends the live link. The application allows two seconds for an incoming connection after A2DP becomes ready. It then tries the last connected phone if still bonded, or the sole bonded device. With multiple bonds and no saved match, connect manually once. NVS stores the address under `radio/last_a2dp` only when it changes.

There are up to three attempts at least ten seconds apart after startup or abnormal link loss. A pending connection blocks further attempts. Normal disconnects are respected. Reconnection does not send PLAY or switch away from FM.

Bluetooth shows a 33-pixel symbol and alternates title and artist every four seconds. Long fields scroll before switching. Each field is limited to 96 bytes. Unsupported glyphs appear as question marks. AVRCP requests track notifications and falls back to polling during streaming when needed.

FM shows the frequency, FM RADIO caption and volume. There is no background FM metadata polling. A failed OLED transfer disables further display updates until restart so audio controls can continue.

## References

- [RDA5807M register map](https://cdn-shop.adafruit.com/product-files/5651/5651_tuner84_RDA5807M_datasheet_v1.pdf)
- [SSD1309 command table](https://www.displayfuture.com/Display/datasheet/controller/SSD1309.pdf)
- [U8g2 SSD1309 panel settings](https://github.com/olikraus/u8g2/blob/master/csrc/u8x8_d_ssd1309.c)
