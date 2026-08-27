# Contributing

Contributions are welcome. Please open an issue before making a large behavioral or protocol change so the intended Zigbee and Home Assistant contracts can be discussed first.

## Development rules

- Use ESP-IDF v5.5.4 and keep `espressif/esp-zigbee-lib` pinned exactly to 2.0.4 unless the contribution is an intentional dependency upgrade.
- Keep standard Zigbee Occupancy Sensing authoritative. Rich LD2410 data belongs in the compact manufacturer-specific cluster and must not duplicate occupancy.
- Do not add Wi-Fi or MQTT transport to the firmware.
- Preserve commissioned Zigbee network state during ordinary development flashes. Clearly call out any test that requires erasing NVS, factory reset, permit-join, or re-pairing.
- Never commit credentials, service URLs, local `.env` files, serial captures containing private identifiers, or generated build trees.
- Add or update host tests before changing parser, driver-core, occupancy, reporting, or converter behavior.
- Record physical claims only after observing them on real hardware.

## Validation

Run the relevant checks before submitting a change:

```bat
components\ld2410\test\run_host_tests.cmd
host_tests\run_policy_tests.cmd
node zigbee2mqtt\test_converter.mjs
tools\idf_run.cmd . build
```

Include the exact results in the pull request. Hardware-affecting changes should also describe the board, wiring, flash method, whether NVS was preserved, and the observed serial/Zigbee behavior without publishing unique device or network identifiers.

## Style and scope

Keep changes focused and warning-clean. Avoid dynamic allocation in the streaming parser, blocking work in radar callbacks, and reporting at the raw UART frame rate. Update `README.md`, `STATUS.md`, or the relevant file under `docs/` when a user-facing contract changes.
