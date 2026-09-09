# Zigbee2MQTT external converter

`esp32_h2_ld2410c.mjs` targets the current Zigbee2MQTT external-converter API and matches both stable Basic-cluster identity fields:

```text
manufacturerName: Alex
modelID: ESP32-H2-LD2410C
```

The converter keeps standard Occupancy Sensing as the primary entity and adds seven restrained radar properties from custom cluster `0xFC00`:

- moving target;
- stationary target;
- moving-target distance;
- stationary-target distance;
- detection distance;
- moving energy;
- stationary energy.

It also exposes exactly three writable numeric controls:

- presence clear timeout (`5`-`65535` seconds);
- minimum distance gate (`0`-`13`);
- maximum distance gate (`0`-`13`, inclusive).

Firmware 0.2.0 and this converter target LD2412S. The model identity and filename are intentionally unchanged. Minimum/maximum gate controls share one range for both target types; minimum must not exceed maximum. LD2410 attributes `0x0101`/`0x0102` are retired, not reinterpreted. LD2412 range controls use `0x0103`/`0x0104`.

The firmware owns asynchronous write, readback, and rollback. Configuration
attributes are deliberately non-reporting; the converter discards optimistic
setter state, waits one second, and reads the hardware-confirmed value. The
converter does not expose per-gate sensitivities, Bluetooth, restart, or
factory reset.

The firmware uses `0xFFFF` as an unavailable distance sentinel. The converter maps it to `null`; it never republishes a retained distance after its target flag clears. Energy is dimensionless `0–100` and deliberately has no electrical-energy unit or device class.

Install the converter through Zigbee2MQTT's supported external-converter mechanism. The runtime MQTT API is:

```text
topic: zigbee2mqtt/bridge/request/converter/save
payload: {"name":"esp32_h2_ld2410c.mjs","code":"<complete file contents>"}
```

The MQTT payload itself must be a JSON-encoded string when sent through Home Assistant's `mqtt.publish` action. A successful request produces `status: ok` on `zigbee2mqtt/bridge/response/converter/save`.

The decoded request's `code` member must also be a primitive string containing
the complete file. Do not pass a PowerShell `Get-Content` result directly to
JSON serialization because it can become an object wrapper that Zigbee2MQTT
rejects as invalid converter code. Read the file as one string instead.

Restart only Zigbee2MQTT after installation. If this device was interviewed before firmware cluster `0xFC00` existed, re-interview the already paired device once and then run device configure. This refreshes the cached endpoint descriptor and lets the converter bind `manuSpecificAlexRadar` to the coordinator. It does not require factory reset, permit join, or re-pairing.

The firmware owns telemetry reporting cadence. The converter passes `reporting: false` so it does not install a competing reporting configuration; its configure hook creates the required custom-cluster binding and reads all three confirmed configuration attributes.

Run the local converter contract test before installation:

```bat
node zigbee2mqtt\test_converter.mjs
```
