# Current work

- Completed 2026-09-09: LD2410C replaced with LD2412S on ESP32-H2, firmware 0.2.0 flashed via COM5 (303A:1001), same GPIO10/GPIO11 UART wiring, 115200 baud. Zigbee pairing/occupancy identity retained.
- Live radar version 1.26.25041209, original settings restored: timeout 10 seconds, minimum gate 1, maximum gate 13 inclusive. All three controls passed reversible physical write/readback tests. User confirmed leave/return presence behavior works.
- Updated existing Zigbee2MQTT converter, verified installed code, configured device and refreshed HA discovery. New shared minimum/maximum range controls replace old independent moving/stationary controls; retained occupancy/rich entity identities.
- Final WARN production build, original 5-second reporting minimum, pinned IDF v5.5.4 / Zigbee 2.0.4. App-only flash at 0x10000 verified; NVS/bootloader/partition table untouched. Removed automatic NVS erase fallback.
- Host driver/parser, occupancy/rich policies, 8 transaction tests and converter tests pass. Details and image hash: docs/ld2412s-migration.md. Temporary reference inputs and serial logs are ignored under external_refs/ld2412.
- Included the pre-existing reporting/power changes. User authorized committing and pushing this migration on the new branch `codex/ld2412s-migration` on 2026-09-09. No factory reset or re-pair. Never read credential files; HA credentials used only from environment.
- Next: no required migration work; optional room-specific tuning/long-term observation only if requested. Physical engineering mode and failure injection remain untested.
