# Hardware validation

> LD2412S migration completed on 2026-09-09. Firmware 0.2.0 changes the radar protocol and range controls while retaining Zigbee identity. See [migration evidence](ld2412s-migration.md). Earlier LD2410 evidence below is historical, not proof of LD2412S behavior.

Hardware evidence is deliberately collected before Zigbee is added.

Production firmware defaults to warning-level logging to avoid routine console
activity. Temporarily select `CONFIG_LOG_DEFAULT_LEVEL_INFO=y` in the local
configuration when collecting the informational startup traces shown below.

## Gate 1: ESP32-H2

1. Enumerate serial ports.
2. Run `esptool chip_id` and require an ESP32-H2 result.
3. Build ESP-IDF's official hello-world for `esp32h2`.
4. Flash it and require `Hello world!` plus `802.15.4` in the USB log.

Validated board identity:

```text
ESP32-H2 revision v0.2
USB Serial/JTAG
BASE MAC verified (redacted from public documentation)
```

## Gate 2: LD2410C UART

The diagnostic application must demonstrate all of the following before Zigbee work proceeds:

- repeated valid normal or engineering frames;
- stable recovery from arbitrary UART chunk boundaries;
- presence state changes;
- moving and stationary target flags;
- plausible moving, stationary and detection distances;
- energy values in the documented 0–100 range;
- malformed-frame counters that do not continuously increase under normal wiring;
- radar timeout detection if valid frames stop.

## Safety

- Do not alter wiring while powered.
- Do not connect the LD2410C UART directly to a 5 V logic source.
- Do not treat a successful flash as proof that the radar wiring works.

## Reusable-driver reboot validation

The reusable-driver firmware was flashed over the existing application without erasing NVS. A subsequent ordinary reset produced all of the following on real hardware:

```text
LD2410 radar started on UART1
Radar online; valid periodic frames resumed
Restored commissioned Zigbee network from NVS
```

This verifies post-refactor periodic UART reception and commissioned-network restoration. It does not verify configuration commands, forced UART overflow, radar restart, radar factory reset, or Zigbee factory reset/re-pair.

## Rich Zigbee reporting validation

Physical validation on 2026-08-27 exercised moving-only, stationary-only,
combined-target, and clear classifications across the seven custom-cluster
entities. Standard occupancy remained the single authoritative entity. Under the
then-current 60-second refresh policy, a clear hold produced identical normalized
measurement payloads after approximately 60 seconds without steady raw-frame-rate
Zigbee traffic. The current 5-minute refresh has not yet been physically timed.

The initial capture also exposed rapid moving-target classification chatter.
After adding a 1-second stability requirement to rich target flags only and
flashing without erasing NVS, the shortest observed rich moving transition gap
increased from 77 ms to 1.210 seconds and the average raw MQTT publication rate
fell by about 42%. Short bursts remain because each changed attribute is reported
separately; steady 10 Hz flooding was not observed.

## Configuration-control boot validation

On 2026-08-28, the configuration-control firmware was flashed through the
ordinary ESP-IDF `flash` action without erasing NVS. Serial output confirmed:

```text
LD2410 radar started on UART1
Radar configuration readback: timeout=5 moving_gate=8 stationary_gate=8
Radar online; valid periodic frames resumed
Restored commissioned Zigbee network from NVS
```

The first physical build exposed a custom-cluster validation regression that
rejected local rich-attribute updates with ZCL status `0x86`. The callback was
corrected to accept the seven read-only telemetry IDs, rebuilt, and flashed
again without erasing NVS. A follow-up capture showed normal boot, radar
readback, network restoration, and no recurrence of those warnings.

## Configuration-control write validation

On 2026-08-28, the current converter was saved successfully, Zigbee2MQTT alone
was restarted, and the already-paired device completed interview and configure
without reset or re-pairing. Initial hardware-confirmed values were timeout `5`,
moving gate `8`, and stationary gate `8`.

The first safe timeout request exposed two issues in precursor revisions. A
reportable configuration attribute briefly exposed the requested value before
hardware confirmation; making those attributes non-reporting and performing a
delayed explicit read removed that optimistic state. The LD2410 also rejected
a single-parameter `0x0060` payload. Final hardware readback remained `5`, so
the failure path preserved the confirmed baseline. The driver was then changed
to send the protocol's complete 18-byte three-parameter record.

The corrected firmware completed these physical cycles:

```text
presence clear timeout: 5 -> 6 -> 5
maximum moving gate:     8 -> 7 -> 8
maximum stationary gate: 8 -> 7 -> 8
```

For each of the six writes, raw Zigbee2MQTT state retained the previous value
until the delayed read returned the hardware-confirmed value at approximately
1.2 seconds. Home Assistant followed the raw confirmed state within 1–31 ms,
and serial logged the corresponding confirmed field/value. No optimistic Home
Assistant state or error-level Zigbee2MQTT log occurred. Final controls were
restored to `5/8/8`.

Afterward, exactly 11 expected entities remained active. The authoritative
occupancy entity and all seven rich telemetry fields were present in a fresh
MQTT state payload. Forced mismatch rollback on the current complete-record
implementation remains unverified.
