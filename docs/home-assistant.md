# Home Assistant integration

If necessary to work with Home Assistant, the Home Assistant URL and the Home Assistant token are the following environmental variables:
- `HOME_ASSISTANT_URL`
- `HOME_ASSISTANT_TOKEN`

## Inspected installation

Read-only inspection on 2026-08-27 found:

- Zigbee2MQTT bridge online
- Zigbee2MQTT version `2.10.1`
- MQTT integration active
- no observable evidence of active ZHA

Coordinator hardware/firmware and Home Assistant Core version were not exposed through the bot's permitted read-only entity/service interface.

## Existing conventions

Existing motion devices use an occupancy-class binary sensor. An existing radar device separates authoritative presence from richer state:

```text
binary_sensor.<device>_presence     device_class: occupancy
sensor.<device>_movement
sensor.<device>_target_distance
number.<device>_detection_range
select.<device>_motion_sensitivity
button.<device>_restart_device
```

The ESP32-H2 device follows this model, while using standard Zigbee Occupancy Sensing for its primary entity.

## Entity contract

The standard entity remains available independently of the external converter:

```text
ESP32-H2 LD2410C
└── Occupancy
```

The occupancy entity worked before the external converter was added and retained the same entity ID afterward. The installed converter adds:

```text
binary_sensor.<ieee_address>_moving_target
binary_sensor.<ieee_address>_stationary_target
sensor.<ieee_address>_moving_target_distance
sensor.<ieee_address>_stationary_target_distance
sensor.<ieee_address>_detection_distance
sensor.<ieee_address>_moving_energy
sensor.<ieee_address>_stationary_energy
number.<ieee_address>_presence_clear_timeout
number.<ieee_address>_maximum_moving_gate
number.<ieee_address>_maximum_stationary_gate
```

The three numeric configuration entities are implemented in the current local
converter contract but have not yet been installed and exercised on the live
Home Assistant instance. Firmware reports them only after LD2410 parameter
readback. Factory reset and per-gate sensitivity controls remain intentionally
absent.

On 2026-08-27, Zigbee2MQTT accepted the converter, restarted cleanly, re-interviewed the existing paired device, and configured the custom-cluster binding with `status: ok`. With the room clear, target flags were `off`, distances were unavailable, and both energies were `0`. The standard occupancy entity remained `off`, available, and unique.

After flashing the reusable-driver refactor and rebooting without erasing NVS, Home Assistant read back:

```text
entity_id: binary_sensor.<ieee_address>_occupancy
state: off
availability: available
device_class: occupancy
last_changed: 2026-08-27T15:13:32.602581+00:00
matching_entities: 1
```

This confirms entity identity and availability survived the reboot. It does not replace a new physical on/off transition test of the refactored firmware.

On 2026-08-27, a corrected converter was accepted by Zigbee2MQTT and loaded by
a Zigbee2MQTT-only restart. The original converter used JavaScript booleans for
ZCL Boolean wire values; current `modernExtend.binary()` compares decoded wire
values strictly, so numeric `1`/`0` mappings are required. After correction,
Home Assistant observed moving target `on → off → on`. The off transition made
moving-target distance unavailable and moving energy `0`, raw Zigbee2MQTT state
agreed with Home Assistant, and exactly eight matching entities remained.
Stationary-only and combined-target transitions remain to be produced through
deliberate physical positioning.

Those remaining states were subsequently observed in a 150.8-second physical
capture. All seven rich entities exercised live and normalized correctly on
clear, while the standard occupancy entity remained unique and stable across
moving/stationary mode changes. Identical clear payloads at approximately
60 seconds confirmed the refresh behavior.

That capture also revealed moving-target classification chatter. Firmware now
requires a rich target classification to remain stable for 1 second before
publishing its flag and dependent distance/energy state. Standard occupancy is
still immediate. Post-fix validation observed no sub-second Boolean chatter;
occupancy activation led the debounced rich flags by about 1.3–1.5 seconds.

## Pairing validation checklist

After joining, verify in Home Assistant:

- device interview completed;
- manufacturer is `Alex`;
- model is `ESP32-H2-LD2410C`;
- exactly one occupancy entity exists;
- entity has `device_class: occupancy`;
- state changes promptly with real motion and clears after the radar timeout;
- no duplicate or unavailable entities;
- no relevant warnings exposed through the bot.
