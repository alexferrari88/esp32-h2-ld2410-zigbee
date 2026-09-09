# LD2412S migration — 2026-09-09

Firmware 0.2.0 targets the LD2412S connected to the existing ESP32-H2. The user confirmed the swap, using 5V to +5V, GND, GPIO10 RX from radar TX and GPIO11 TX to radar RX. OUT and 3V3 are unused.

## Contract

- Native Zigbee router and authoritative Occupancy Sensing endpoint 1 are retained. Model `ESP32-H2-LD2410C` and converter filename are deliberately stable for the paired device.
- UART is 115200 8N1. LD2412 normal reports contain no independent overall distance: overall distance uses moving distance when moving, otherwise stationary distance when stationary. Inactive distances retain the unavailable sentinel contract.
- Exactly three writable controls: timeout (5–65535 seconds), minimum distance gate (0–13), maximum distance gate (0–13 inclusive). The range applies to both moving/stationary detection. Minimum must not exceed maximum.
- Timeout stays at attribute 0x0100. Range controls use new IDs 0x0103/0x0104; old moving/stationary gate IDs 0x0101/0x0102 are not reused.
- The five-byte configuration write preserves the read-back OUT polarity. The transaction writes only from a fresh baseline and checks the full readback, with rollback on failure. No sensitivity, resolution or background calibration is changed.
- Production retains the prior Bluetooth-off policy after identifying radar firmware type 0x2412. The automatic NVS-erase fallback is removed; NVS errors stop startup instead of discarding commissioning data.

## Sources

- [Hi-Link LD2412 serial protocol V1.06](https://r0.hlktech.com/download/HLK-LD2412-24G/1/LD2412%20%E4%B8%B2%E5%8F%A3%E9%80%9A%E4%BF%A1%E5%8D%8F%E8%AE%AE%20V1.06%20241105.pdf): packet layouts and command values, pp. 8–19. Some maximum-gate examples/text conflict; do not infer indexing from those examples alone.
- [ESPHome 2026.8.0 LD2412 implementation](https://github.com/esphome/esphome/blob/2026.8.0/esphome/components/ld2412/ld2412.cpp): corroborates packet offsets, derived overall distance, and exclusive-wire/inclusive-UI maximum conversion. Consulted as a reference; ESPHome is not a firmware dependency.
- [Zigbee2MQTT converter API](https://www.zigbee2mqtt.io/advanced/more/external_converters.html): supported runtime converter save and published-code verification.

## Validation status

Host parser/core tests pass, including LD2412 fragmented normal/engineering frames, corruption recovery, calibration-state filtering and basic-configuration bounds. Original LD2410 parser/core regression tests remain passing. Occupancy/rich-reporting tests, eight configuration transaction tests, and converter contract tests pass. The initial pinned-toolchain firmware build passed.

Observed hardware and integration evidence:

- Radar firmware type `0x2412`, version `1.26.25041209`; initial readback timeout 10 seconds, minimum gate 1, maximum gate 13 (inclusive).
- Diagnostic startup: 80 valid frames, zero malformed frames; stationary-only target observed at 155 cm. Firmware logged restoration of the commissioned network from NVS.
- Zigbee2MQTT converter save returned `status: ok`; published converter code exactly matched the local file. Only this sensor's converter changed. Device configure returned `status: ok`; Zigbee2MQTT was restarted to refresh Home Assistant discovery.
- The existing occupancy entity and rich telemetry survived. Home Assistant has the new minimum/maximum range controls and the timeout's 5-second minimum. The two old LD2410 controls are no longer in the live state list.
- Reversible coordinator write/readback cycles succeeded: timeout 10 -> 11 -> 10; minimum gate 1 -> 2 -> 1; maximum gate 13 -> 12 -> 13. All three original LD2412 settings were restored.
- The user confirmed the real-room leave/return test works (presence clears after leaving and detects on return). This is user-reported physical verification.
- Final coordinator inventory reports software build `0.2.0`, completed interview, and router role under the original model identity. Final Home Assistant readback shows timeout 10 and range 1–13. The clear state was also observed directly: occupancy and both target flags off, all three distances unavailable, both energies zero.
- Final warning-only production build passed and was flashed at application offset `0x10000` only, with esptool hash verification. Bootloader, partition table and NVS were not written. A bounded final boot capture contained no application warnings/errors.
- Final image: 547728 bytes, SHA-256 `b1768be4dd0a16f5fe07d6b85418617a7fc48303f16b2858da43e2ddc9fa368e`. ESP-IDF remains v5.5.4 and Zigbee library exactly 2.0.4. Reporting minimum remains 5 seconds.

Long-duration reliability, engineering-mode behavior on this physical module, sensitivity tuning and background calibration are not claimed as tested. Earlier LD2410 measurements in other documents remain historical.
