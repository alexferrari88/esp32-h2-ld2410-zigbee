# ESP32-H2 LD2412S Zigbee Presence Sensor

A direct Zigbee presence sensor built from an ESP32-H2-DevKitM-1 and HLK-LD2412S. The ESP32-H2 reads the radar over UART and joins Home Assistant's Zigbee network directly; there is no Wi-Fi, MQTT transport from the device, or secondary bridge MCU.

The standard Zigbee Occupancy Sensing cluster is the authoritative presence signal. An optional Zigbee2MQTT external converter adds moving/stationary classification, distances, energy, and three restrained LD2412 configuration controls while keeping the baseline occupancy entity interoperable.

> [!IMPORTANT]
> This is working hardware firmware under active development. Protected commissioning/reset controls and broader failure-injection testing are not complete. Read [STATUS.md](STATUS.md) before deploying it unattended.

## Pinned toolchain

- ESP-IDF: `v5.5.4`
- ESP Zigbee SDK: `espressif/esp-zigbee-lib` exactly `2.0.4`
- Target: `esp32h2`

## Wiring

| ESP32-H2-DevKitM-1 | HLK-LD2412S |
|---|---|
| 5V | +5V |
| GND | GND |
| GPIO10 (UART RX) | TX |
| GPIO11 (UART TX) | RX |

LD2412S UART: 115200 baud, 8 data bits, no parity, 1 stop bit. `OUT` is not connected.

After the UART driver starts, production firmware asks the LD2412S to disable its
unused Bluetooth radio. A rejected or timed-out command is logged as a warning and
does not prevent radar sensing or Zigbee startup.

The commissioned model identifier and converter filename remain `ESP32-H2-LD2410C` / `esp32_h2_ld2410c.mjs` to preserve identity. Firmware 0.2.0 targets LD2412S; the original LD2410 driver profile remains host-tested. See [LD2412S migration](docs/ld2412s-migration.md).

Leave the LD2412S `3V3` and `OUT` pins unconnected when powering through `+5V`.

## Historical LD2410 development gates

1. ESP32-H2 identity and hello-world boot
2. Live LD2410C UART frames and decoded target measurements
3. Host-tested reusable LD2410 driver
4. Standard Zigbee Occupancy Sensing endpoint
5. Zigbee2MQTT interview and Home Assistant occupancy entity
6. Rate-limited moving/stationary target, distance, and energy reporting
7. Reset, rejoin and failure testing

See `STATUS.md` for evidence and current blockers.

## Build and host tests

### Prerequisites

- Windows with ESP-IDF `v5.5.4` installed at `%USERPROFILE%\esp\esp-idf-v5.5.4`, or `IDF_PATH` set to that installation. If its Python environment is in a nonstandard location, set `IDF_PYTHON_ENV_PATH` to the environment directory.
- Visual Studio Build Tools with the MSVC C compiler for host tests
- Node.js for the Zigbee2MQTT converter contract test

From a Developer Command Prompt or an MSVC-enabled terminal:

```bat
components\ld2410\test\run_host_tests.cmd
host_tests\run_policy_tests.cmd
node zigbee2mqtt\test_converter.mjs
tools\idf_run.cmd . build
```

The build helper activates the pinned ESP-IDF installation. The managed component declaration and checked-in `dependencies.lock` pin `espressif/esp-zigbee-lib` exactly to `2.0.4`. GitHub Actions runs the host and converter suites on each push and pull request; contributors should still perform a local ESP-IDF build for firmware changes.

## Flash and monitor

Connect the board through its native USB Serial/JTAG port and identify its current port assignment. Do not hard-code a port because Windows may assign a different one after reconnecting.

```bat
tools\idf_run.cmd . -p COM_PORT flash
tools\idf_run.cmd . -p COM_PORT monitor
```

Replace `COM_PORT` with the enumerated port, for example `COM7`. Ordinary `flash` preserves commissioned Zigbee network data in NVS. Do not run `erase-flash` unless you deliberately intend to remove that state.

## Zigbee commissioning

A factory-new device starts network steering automatically. Enable permit-join on your coordinator only for the joining window, then disable it again. An already commissioned device restores its network from NVS after an ordinary flash or reboot; it should not be removed or re-paired for firmware upgrades.

## Home Assistant entities

The standard Occupancy Sensing entity remains the authoritative presence signal. The external Zigbee2MQTT converter in `zigbee2mqtt/esp32_h2_ld2410c.mjs` additionally exposes moving/stationary targets, their valid distances, overall detection distance, both LD2412 energy values, presence clear timeout, and minimum/maximum distance gates. Configuration writes run in a dedicated worker; the converter discards optimistic setter state and reads the value only after hardware readback. Failed or mismatched writes are rolled back and read again. See `zigbee2mqtt/README.md` for installation and upgrade steps.

## Documentation

- [Wiring and electrical notes](docs/wiring.md)
- [Zigbee design](docs/zigbee.md)
- [Zigbee2MQTT and Home Assistant](docs/home-assistant.md)
- [Hardware validation](docs/hardware-validation.md)
- [Current status and known limitations](STATUS.md)

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Security-sensitive reports should follow [SECURITY.md](SECURITY.md).

## License

Licensed under the [Apache License 2.0](LICENSE).
