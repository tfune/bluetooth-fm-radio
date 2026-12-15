# Requirements and verification

The breadboard is the current test platform. The table retains the original requirement IDs so the remaining measurements can be tracked through assembly. Design targets are separate from observed results.

| ID | Current requirement or target | Evidence and remaining work |
| --- | --- | --- |
| ER-01 | Classic Bluetooth stereo input, mono playback, play/pause, automatic reconnection and 5 m indoor range | Playback, controls and reconnection confirmed. Measure range and repeat with the final enclosure. |
| ER-02 | Manual US FM tuning from 87.9 to 107.9 MHz in 200 kHz steps, forced mono and 75 µs de-emphasis | Tuning and reception confirmed. The full grid contains 101 channels. Antenna position affects reception. |
| ER-03 | One 4 Ω speaker and shared volume with mute. Original output target of 2 W | Both sources are audible and volume control works. Output power, clipping and loudness matching remain unmeasured. |
| ER-04 | Switch sources within 2 seconds without restarting | Switching confirmed. Measure latency and check switching noise during playback. |
| ER-05 | Display source, volume, Bluetooth status or FM frequency. Target response time of 100 ms | Display and encoder behavior confirmed. Measure response time during rapid input. |
| ER-06 | Start at 93.3 MHz and 5/15. Retain the last paired audio source for reconnection | Reconnection confirmed. Verify the latest startup level from a cold boot. Storing the last mode, frequency and volume is deferred. |
| ER-07 | External switched 5 V supply, interface ready within 5 seconds and 4 hours of continuous operation | Standalone playback confirmed. Measure cold-start time, supply stability and sustained operation. |
| ER-08 | Permanent assembly and enclosure | Breadboard prototype. The original custom PCB and printed enclosure are outside the current firmware milestone. |
| ER-09 | C firmware with concurrent audio and control handling | FreeRTOS tasks, a periodic timer and ESP-IDF drivers implement the system. The earlier proposal for direct register-level GPIO and timer control was superseded. |

## Prototype observations

- The conditioned Bluetooth input measured 1.60 V peak-to-peak, from 0.90 to 2.50 V, with 3.10 V peak-to-peak at DAC LOUT for the test signal. These values describe one playback configuration.
- The FM signal path was auditioned at low volume. An added series resistor reduced loudness. Peak FM switch-input voltage remains unverified.
- Reception improved with the antenna vertical and the radio away from other devices. Both sources worked with negligible buzz on the later power setup.
- Each encoder produced five positive steps, five negative steps and a final count of zero. A short press and a held press each produced one press and one release.
- Intermittent I2C timeouts occurred during development. Their cause was not established. Check for recurrence during the endurance test.

## Before permanent assembly

1. Follow the [functional test](../firmware/README.md#functional-test) with one supply connected. Repeat after cold starts and after a firmware update.
2. Check the 5 V and 3.3 V rails during playback and startup. Record supply, cable, antenna position, test duration, temperatures and any resets.
3. Verify the conditioned inputs against the actual switch supply before increasing gain. The design target is 0.1–3.2 V on a 3.3 V supply. Recheck with the switch connected. Keep grounded probes off the bridge-tied speaker outputs.
4. Record distortion, noise, switching transients, Bluetooth dropouts and I2C errors over the 4-hour run. Repeat the audio and reception checks after installation.
