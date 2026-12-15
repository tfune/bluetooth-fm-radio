# AGENTS.md — Bluetooth/FM Tabletop Radio

## Mission and working style

Complete a reliable, modern minimalist mono tabletop radio using the existing ESP-IDF project and breadboard prototype. Prioritize a working, tested product over custom drivers, elaborate architecture, or a custom PCB. The owner is comfortable with AI-generated firmware and will perform physical tests. Explain important engineering decisions and report limitations honestly.

- Inspect the repository, current branch, working tree, README, source files, CMake configuration, sdkconfig and dependencies before editing. Preserve existing working Bluetooth functionality; do not start over.
- Use ESP-IDF C and supported APIs. Prefer small, maintainable existing drivers when compatible; verify licenses, versions, target support and API compatibility before adopting them. Do not invent APIs or silently upgrade the toolchain.
- Implement one subsystem at a time, build after each meaningful change, and provide a concise hardware test procedure. Do not claim hardware tests passed without owner confirmation.
- Keep changes scoped; preserve unrelated edits. Do not commit, push, erase flash, or change hardware assumptions without authorization. Document any deviations from this file.

## Prototype status after bench integration

The original development sequence below records the revision 1.1 plan. Subsequent owner decisions supersede its proposed UI and startup defaults.

- Press TUNE to change sources. Press VOL for Bluetooth play/pause. The FM volume button and Bluetooth tuning rotation have no action.
- Start on FM at 93.3 MHz and 5/15. Bluetooth fallback starts at 1/15. Restore the last bonded phone for reconnection. Mode, frequency and volume persistence are deferred.
- The OLED shows Bluetooth title and artist when available. FM displays frequency and volume without RDS polling.
- The FM input now has an additional series attenuation resistor after C3. See [design notes](../docs/design.md) for the unconfirmed installed value.
- Core controls and playback have been tested. See [verification status](../docs/requirements.md) for remaining measurements. The historical first task at the end of this file is complete.

## Environment and baseline

- Target: original ESP32-WROOM-32 (Elegoo 30-pin development board), not ESP32-S3/C3. Classic Bluetooth A2DP sink is required.
- Owner environment: Windows, VS Code ESP-IDF extension, ESP-IDF v6.1.1, COM3. Confirm actual installed version and repository configuration before building.
- Existing Bluetooth baseline reportedly initializes NVS, Classic BT controller, Bluedroid, GAP and A2DP, receives PCM and outputs I2S audio. Bluetooth playback was previously demonstrated before the final analog circuitry was added. Inspect actual implementation rather than assuming exact callback signatures or file names.
- Device name previously used: `Bluetooth FM Radio`. Preserve unless owner requests otherwise.
- Typical commands in an initialized ESP-IDF terminal: `idf.py build`, `idf.py -p COM3 flash monitor`. If the environment is unavailable, report that rather than claiming a successful build. Do not flash automatically.
- Keep Classic Bluetooth enabled and ensure component dependencies are included. Do not enable BLE or Wi-Fi unnecessarily.

## Hardware contract — schematic revision 1.1

The owner has assembled all eight hardware subsystems and passed preliminary DC checks. Full functional validation is pending. The schematic and actual wiring take precedence over generic module examples; ask before changing pin assignments.

| Function | ESP32 GPIO | Notes |
|---|---:|---|
| I2S BCK | 23 | Revised from 18 |
| I2S DOUT | 19 | DAC DIN |
| I2S LRCK / WS | 18 | Revised from 23 |
| I2C SDA | 21 | Shared FM and OLED bus |
| I2C SCL | 22 | Shared FM and OLED bus |
| AUDIO_SEL | 14 | LOW Bluetooth, HIGH FM |
| VOL_CLK | 33 | KY-040 |
| VOL_DT | 25 | KY-040 |
| VOL_SW | 26 | Active low |
| TUNE_CLK | 34 | Input only; no internal pull-up |
| TUNE_DT | 35 | Input only; no internal pull-up |
| TUNE_SW | 32 | Active low |
| Former AMP_EN | 27 | Unused; do not drive as amplifier control |

### Components and signal path

- PCM5102A stereo I2S DAC: use left analog output only. Preserve the previously verified DAC module configuration. Produce mono by safely averaging stereo PCM channels in firmware (use wider arithmetic to avoid overflow); preserve the configured I2S slot format and preferably duplicate mono into both slots.
- RDA5807M (RRD-102V2.0) FM receiver, 3.3 V, I2C, telescopic antenna. Use left output and configure mono reception/output where supported. Right output unused.
- TS5A23157 analog switch, 3.3 V: NC1 = BT_SWITCH_IN, NO1 = FM_SWITCH_IN, COM1 = AUDIO_OUT, IN1 = GPIO14 with 10 kΩ pull-down. IN2 grounded; other channel analog terminals unused. Default selection Bluetooth.
- PAM8302 mono class-D amplifier, 5 V, 4 Ω 3 W speaker across SPK+ and SPK−; neither speaker terminal grounded. A+ receives AUDIO_OUT through C5 (1 µF nonpolarized); A− grounded. SD is disconnected and pulled up internally to approximately 5.12 V. Amplifier always enabled. R7 removed; never connect SD directly to ESP32 GPIO.
- SSD1309 2.42-inch 128×64 OLED, I2C, 3.3 V. Verify address and module initialization requirements; do not assume SSD1306 compatibility without checking.
- Two KY-040 encoders, 3.3 V. Both buttons measured 3.3 V released and 0 V pressed. All four quadrature signals transition between 0 and 3.3 V. Existing pull-ups appear adequate; GPIO34/35 cannot provide internal pull-ups.
- USB-C 5 V breakout with onboard CC resistors, SPST rocker, ESP32 VIN and amplifier supplied from 5 V. ESP32 onboard 3.3 V regulator supplies peripherals. C4 470 µF across 5 V/GND. Regulator capacity, inrush and load behavior not yet verified. Do not connect external VIN power and ESP32 programming USB simultaneously unless power isolation is verified.

### Analog conditioning (do not bypass)

- Shared AUDIO_BIAS: 10 kΩ / 10 kΩ divider from 3.3 V, C1 100 µF to GND; measured 1.64 V.
- Bluetooth: DAC LOUT → C2 1 µF → R3 10 kΩ series → BT_SWITCH_IN; R4 10 kΩ from BT_SWITCH_IN to AUDIO_BIAS. Nominal unloaded gain 0.5.
- FM: LOUT → C3 1 µF → FM_SWITCH_IN; R5 10 kΩ from FM_SWITCH_IN to AUDIO_BIAS.
- Amplifier: AUDIO_OUT → C5 1 µF → A+. C5 was added after connecting A+ directly caused AUDIO_BIAS = 1.29 V and AUDIO_OUT = 0.60 V. With C5, both returned to 1.64 V and A+ measured 0 V.
- Latest assembled DC measurements: 5 V rail 5.23 V, 3.3 V rail 3.30 V, AUDIO_BIAS and AUDIO_OUT 1.64 V, I2C idle lines 3.30 V. These are preliminary checks, not proof of AC safety or functional performance.

## Functional requirements

### Core (required)

1. Bluetooth Classic A2DP sink: discoverable/connectable as appropriate, pair with phone, play stable mono audio via PCM5102A.
2. FM reception: manual tuning using RDA5807M, mono audio, frequency displayed. Use US FM band 87.9–107.9 MHz with 200 kHz channel spacing as a proposed default; confirm owner preference and actual tuner register configuration (including regional de-emphasis, normally 75 µs in US). Use integer frequency units, not accumulated floating-point steps.
3. Select Bluetooth/FM with volume encoder push. GPIO14 controls analog switch. Keep inactive audio source muted where practical; no hardware amplifier mute is available.
4. Volume encoder rotation adjusts a shared user-facing volume setting in either mode. Bluetooth volume uses PCM scaling (and optional AVRCP synchronization if supported); FM volume uses tuner register. Avoid double attenuation or feedback loops with phone volume. Define mute at zero, clamp limits, and map FM's discrete steps appropriately. Actual loudness matching requires testing.
5. Tuning encoder rotation changes FM frequency. In Bluetooth mode, ignore rotation unless an explicit additional feature is approved. Tuning encoder push may implement play/pause via AVRCP if supported; optional for minimum viable product.
6. OLED shows active mode, volume, Bluetooth connection status or FM frequency. Keep layout simple, readable and responsive. Do not require track metadata for basic operation.
7. Restore last mode, FM frequency and volume at boot using NVS if practical; this was an original design goal. Use validated defaults on missing/corrupt values; avoid frequent flash writes. Proposed defaults: Bluetooth, 99.5 MHz, low volume (e.g. 20%). Confirm or document chosen defaults. Never restore an unsafe audio gain before amplitude validation.

### Optional / defer until core works

Track skipping, AVRCP metadata, elaborate animations, station presets, seek, advanced DSP, custom PCB, complex power management. Do not expand scope without owner approval.

## Firmware architecture and implementation rules

Use existing repository conventions. Suggested logical boundaries (not mandatory filenames): application/state, Bluetooth/A2DP, I2S/audio processing, source selection, shared I2C, FM driver, OLED/UI, encoder input, settings. Avoid unnecessary frameworks or refactors.

- Centralize pin definitions and hardware constants. One owner for each peripheral and shared state. Initialize safe source-select state early (LOW), then apply restored mode only after relevant subsystems are ready.
- Use a single shared I2C bus instance; start at 100 kHz. Verify device addresses and addressing mode against actual drivers/datasheets. RDA5807M may expose sequential/random register access at different addresses; do not assume a scan alone proves correct access. Serialize transactions across tasks, use bounded timeouts and handle errors. Do not add pull-ups blindly.
- For RDA5807M verify register masks, power-up sequence, tune completion, band/spacing, mono, mute and volume semantics. Preserve unrelated register bits. Avoid busy waiting indefinitely.
- For SSD1309 verify controller initialization, addressing mode, dimensions and I2C control bytes. Limit refresh to meaningful changes; display failure should not crash audio unnecessarily.
- A2DP callback context and buffer ownership depend on ESP-IDF version. Inspect headers and existing code. Keep callbacks short; use bounded queues/ring buffers if needed, respect buffer lifetime and release rules. Avoid blocking on I2C, UI or NVS in audio callbacks. Preserve sample-rate negotiation and handle format changes safely. Avoid heap allocations and verbose logging in hot audio paths.
- Use saturating PCM math with appropriate sample width and channel ordering. Start with conservative gain. Do not assume phone volume limits DAC amplitude. Avoid clipping and verify zero/mute behavior.
- Encoder handling: polling or interrupts are acceptable; use robust quadrature decoding and button debounce. Avoid treating every bounce as a detent. Keep ISR work minimal, use ISR-safe APIs if needed, and do not enable nonexistent pull-ups on GPIO34/35. Verify direction physically before declaring it correct.
- Use a small application state machine or event-driven controller for mode, connection status, frequency and volume. Protect shared state with appropriate synchronization. Avoid race conditions between Bluetooth callbacks and UI.
- Source transitions: mute/ramp Bluetooth PCM and/or FM output as supported, change GPIO14, allow settling, then restore active volume. Amplifier remains enabled; pops are possible. Keep I2S and Bluetooth connection behavior predictable when FM is active; document policy (e.g. remain connected but discard/mute audio). Do not claim pop-free switching without testing.
- Use ESP-IDF logging and error codes consistently. Handle recoverable failures without reboot loops. Keep NVS initialization compatible with existing Bluetooth bonding; do not erase NVS casually. Debounce settings writes and only persist changed values.
- Keep dependencies reproducible and document build steps. Use supported APIs for installed IDF version rather than mixing legacy and new peripheral drivers.

## Implementation and verification sequence

Stop at each hardware checkpoint and report expected measurements, logs and actions. Owner performs flashing and physical testing unless explicitly authorized otherwise.

### 1. Baseline and pin update
- Inspect repo and summarize existing functionality, build configuration and risks.
- Build unchanged baseline if possible. Update I2S BCK=23, WS=18, DOUT=19 and initialize GPIO14 LOW.
- Build again. Do not rewrite the proven Bluetooth path unnecessarily.

### 2. Bluetooth audio safety and full path
- Before playback through the analog switch, power off and isolate the conditioned Bluetooth input from the switch; verify waveform using existing Bluetooth firmware, a 1 kHz sine tone and oscilloscope. Start low and test intended maximum permitted gain. Probe DAC LOUT and BT_SWITCH_IN relative to common GND.
- Conditioned waveform should be centered near 1.64 V with roughly half DAC amplitude unloaded. At 3.3 V supply target margin approximately 0.1–3.2 V; never exceed actual switch supply rails. PCM5102A nominal full-scale 2.1 Vrms means half amplitude can approach rails. If unsafe, stop and consult owner about attenuation or a verified hard gain limit. Recheck under connected load.
- Reconnect only with power off after safe amplitude established. Verify Bluetooth playback, mono, no clipping/dropouts, volume behavior, bias and power rails. Keep amplifier volume conservative. Never ground either speaker output with a grounded oscilloscope probe.

### 3. Shared I2C and FM
- Initialize bus and verify communication with both modules; record actual addresses and errors. Integrate FM driver, tune known station, verify frequency changes and mute/volume/mono behavior.
- Before routing FM audio through switch, isolate FM_SWITCH_IN and verify signal remains within switch rails at intended maximum volume. Reconnect powered off, verify FM audio and switching in both directions.

### 4. OLED and encoders
- Display a test pattern/text, then integrate mode/frequency/volume/status display.
- Log encoder detents and button events; confirm direction, debounce, no false counts, no interference with audio. Integrate UI controls.

### 5. Shared volume, settings and integration
- Verify mute, minimum/maximum, both modes, rapid input changes, disconnect/reconnect, mode switching during playback, power cycle and restored settings. Validate safe startup defaults and no excessive NVS writes.

### 6. Final system validation
- Check 5 V and 3.3 V rails under audio load, thermal behavior, brownouts, audio clipping/noise, source-switch pops, FM reception, OLED updates and encoder responsiveness. Test sustained playback and repeated power cycles. Record observed results and outstanding limitations.
- Do not transfer to permanent perfboard/enclosure until core functional tests pass. Revalidate after permanent assembly.

## Reporting and definition of done

For each change report: files changed, rationale, build command/result, untested assumptions, exact owner test steps, expected behavior and next action. Distinguish build success from physical validation. Never fabricate test logs or measured values.

Minimum viable completion: reproducible build, stable Bluetooth and FM mono playback, working source selection and shared volume, manual FM tuning, readable OLED and reliable encoder controls, safe audio voltage range and power behavior verified by owner. Settings persistence should be implemented or explicitly documented as deferred. Optional features are not blockers. Maintain README with wiring, dependencies, build/flash instructions, usage, known limitations and test results. Document AI-assisted implementation accurately if asked; do not misrepresent authorship.

## First task for Codex

Read this file and inspect the repository without making broad changes. Identify current Bluetooth/I2S implementation, actual IDF version, build status and any mismatch with the hardware contract. Propose a short incremental implementation plan. Then, when authorized, begin with the I2S pin update and source-select initialization, preserving the working Bluetooth baseline. Do not implement all remaining subsystems in a single untested change.
