# Zigbee design

## Stack and role

- ESP-IDF `v5.5.4`
- `espressif/esp-zigbee-lib` `2.0.4`
- Current Espressif v2 `ezb_*` APIs
- Native ESP32-H2 IEEE 802.15.4 radio
- Zigbee Router

Router mode is appropriate because the ESP32-H2 and radar are continuously powered and never sleep. It also contributes routing capacity without compromising sensing latency. Sensing remains isolated from routing activity by separate FreeRTOS tasks and bounded queues.

The reusable LD2410 component owns the UART event task. Its state callback updates the host-tested occupancy policy without calling Zigbee. Occupancy transitions are then queued to a dedicated publisher task, which acquires the Zigbee stack lock and reports the standard attribute. Radar parsing and configuration ACK handling therefore do not block the Zigbee mainloop, and Zigbee lock waits do not block UART parsing.

## Identity

```text
Endpoint: 1
Profile: Home Automation 0x0104
Device ID: Occupancy Sensor 0x0107
Manufacturer: Alex
Model: ESP32-H2-LD2410C
Power source: DC
```

Manufacturer, model and endpoint identifiers are release-stable because Zigbee2MQTT device matching and entity continuity depend on them.

## Endpoint clusters

Endpoint 1 provides the interoperable baseline:

- Basic `0x0000`
- Identify `0x0003`
- Occupancy Sensing `0x0406`

It also provides custom server cluster `0xFC00` for radar-specific data:

| Attribute | ID | Type |
|---|---:|---|
| Moving target | `0x0000` | Boolean |
| Stationary target | `0x0001` | Boolean |
| Moving distance | `0x0002` | `uint16`, cm |
| Stationary distance | `0x0003` | `uint16`, cm |
| Detection distance | `0x0004` | `uint16`, cm |
| Moving energy | `0x0005` | `uint8`, 0-100 |
| Stationary energy | `0x0006` | `uint8`, 0-100 |
| Presence clear timeout | `0x0100` | writable `uint16`, 5-65535 seconds |
| Minimum distance gate | `0x0103` | writable `uint8`, 0-13 |
| Maximum distance gate | `0x0104` | writable `uint8`, 0-13, inclusive |

Occupancy attribute `0x0000` is authoritative. Every boolean transition is written locally and reported immediately; duplicate radar frames are suppressed.

The old LD2410 gate IDs `0x0101` and `0x0102` are not registered by firmware 0.2.0. The stable Basic model identifier preserves the paired device identity through the LD2412S migration.

## Radar-specific data

Zigbee has no standard clusters for these radar target energy values or moving-versus-stationary state, so those values use one compact custom server cluster and a Zigbee2MQTT definition. The custom cluster does not duplicate the authoritative standard occupancy attribute.

The historic LD2410 UART cadence was approximately 10 frames per second. Standard occupancy and
overall detection-distance availability remain immediate. Moving/stationary
classifications must remain stable for 1 second before their rich target flag,
distance availability, and energy normalization change; this suppresses radar
classification chatter without delaying the authoritative occupancy entity.
Numeric measurement reporting uses a 5-second minimum interval, a 5-minute
maximum refresh, 25 cm distance changes, and 5-point energy changes. Inactive
distance attributes use `0xFFFF`; the converter maps that sentinel to unavailable
rather than publishing stale radar fields.

At startup, production firmware asks the LD2412S to disable its unused Bluetooth
radio. A rejected or timed-out command is warning-only so radar sensing and
Zigbee startup can continue.

## Radar configuration controls

Only three high-value controls are exposed by default: presence clear timeout,
minimum distance gate, and maximum distance gate. Per-gate sensitivities,
Bluetooth, restart, and factory reset are not ordinary writable Zigbee
entities.

The custom-cluster write callback validates and queues a request, then
immediately restores the attribute to its last hardware-confirmed value. The
configuration attributes are writable but deliberately non-reporting. A
dedicated worker owns the blocking UART configuration session. It reads a
baseline, changes the requested field in a complete five-byte LD2412
record, preserving OUT polarity, writes that record, and requires an exact parameter readback before
updating the readable attributes. Write errors and mismatched or
missing readback trigger a best-effort rollback to the baseline value followed
by a mandatory final read. If final readback is unavailable, the previous
confirmed Zigbee state is retained. The converter suppresses optimistic setter
state, waits one second, and explicitly reads the hardware-confirmed value.

An initial parameter read is required before the writable descriptors are
registered. If that read fails or returns invalid gate limits, configuration
controls are omitted for that boot while standard occupancy and rich telemetry
continue.
