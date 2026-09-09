# Status

> LD2412S migration completed on 2026-09-09. Firmware 0.2.0 changes the radar protocol and range controls while retaining Zigbee identity. See [migration evidence](docs/ld2412s-migration.md). Earlier LD2410 evidence below is historical, not proof of LD2412S behavior.

## Historical LD2410 summary

The minimum end-to-end Zigbee occupancy path is working on real hardware:

```text
HLK-LD2410C → UART → ESP32-H2 → Zigbee2MQTT → Home Assistant
```

The ESP32-H2 is running firmware `0.1.0` with the reusable LD2410 UART/configuration driver, remains paired as a Zigbee router, and exposes the same standard Occupancy Sensing entity in Home Assistant. Custom cluster `0xFC00` and the installed Zigbee2MQTT converter provide seven rate-limited rich radar entities without changing the occupancy entity identity. Three restrained configuration controls use a dedicated worker, mandatory hardware readback, and rollback. Each control completed a reversible physical Zigbee write/readback cycle, all original values were restored, and occupancy plus rich telemetry remained live. Factory-reset UX and broader resilience testing remain in development.

## Verified hardware

- Board: ESP32-H2-DevKitM-1.
- Chip: ESP32-H2 revision v0.2 with BLE and IEEE 802.15.4.
- Native USB Serial/JTAG VID:PID: `303A:1001`.
- Base MAC and Zigbee IEEE address were verified on hardware and are redacted from public documentation.
- Physical flash: 4 MB.
- The COM-port assignment is ephemeral and must be enumerated rather than hard-coded.

## Firmware and framework versions

- Firmware version: `0.1.0`.
- ESP-IDF: `v5.5.4`.
- ESP Zigbee library: `espressif/esp-zigbee-lib` exactly `2.0.4`.
- ESP Zigbee SDK API generation: v2 `ezb_*` APIs.
- CMake: 3.30.2.
- Ninja: 1.12.1.
- RISC-V GCC: 14.2.0.
- Target: `esp32h2`.

## Verified ESP32-H2 toolchain and boot

- Official ESP-IDF hello-world built for `esp32h2`.
- Firmware flashed successfully over native USB Serial/JTAG.
- Real serial output confirmed the ESP32-H2, IEEE 802.15.4 capability, silicon revision v0.2, and normal boot.
- Production root firmware builds successfully and produces:

```text
build/esp32_h2_ld2410_zigbee.bin
```

## Verified LD2410C UART

Wiring used:

```text
ESP32-H2-DevKitM-1        HLK-LD2410C
──────────────────        ────────────
5V                 ─────► VCC
GND                ─────► GND
GPIO10 [UART RX]   ◄───── TX
GPIO11 [UART TX]   ─────► RX
```

UART configuration:

```text
256000 baud, 8 data bits, no parity, 1 stop bit
```

Verified on physical hardware:

- Bidirectional UART works on GPIO10/GPIO11.
- Configuration-mode command acknowledged successfully.
- Engineering-mode command acknowledged successfully.
- Exit-configuration command acknowledged successfully.
- Normal and engineering reports decode correctly.
- Moving-and-stationary target state `3` observed.
- Stationary-only target state `2` observed.
- No-target state `0` observed.
- Moving, stationary, and detection distances changed plausibly during controlled tests.
- Moving and stationary energy values changed dynamically.
- All nine moving and nine stationary engineering gate values decoded.
- Controlled absence transitioned to state `0` after approximately four seconds.
- Repeated captures reached at least 121 valid frames with:

```text
malformed=0 dropped=0 overflow=0
```

### Important LD2410 behavior

The radar can retain old distance fields after the corresponding target disappears. Consumers must therefore treat:

- moving distance as unavailable unless `moving_target == true`;
- stationary distance as unavailable unless `stationary_target == true`;
- detection distance as unavailable unless `presence == true`.

The firmware must not publish retained values as current target distances.

## Verified LD2410 parser

The heap-free streaming parser under `components/ld2410` supports:

- arbitrary UART chunk boundaries;
- normal periodic frames;
- engineering frames;
- command/ACK frames;
- little-endian decoding without packed or unaligned structures;
- header, length, footer, target-state, and internal-marker validation;
- recovery after junk, malformed, truncated, and oversized frames;
- fixed-size state and ACK events;
- valid, malformed, dropped-byte, and overflow counters;
- no heap allocation.

Host tests compile with MSVC `/W4 /WX` and pass. The parser suite remains:

```text
PASS: valid normal frame
PASS: valid engineering frame
PASS: chunked byte input
PASS: junk before header
PASS: bad length
PASS: bad footer
PASS: bad internal markers
PASS: truncated then valid
PASS: oversized frame
PASS: ACK frame
All 10 LD2410 parser tests passed.
```

The driver-core suite adds eleven passing cases for command-frame construction, capacity and parameter bounds, exact sensitivity and complete configuration payload encoding, vendor-example parameter and firmware ACK decoding, ACK matching, retry decisions, online/offline state, and clock wrap.

Test command:

```bat
components\ld2410\test\run_host_tests.cmd
```

## Verified reporting policy

Host-tested behavior includes:

- duplicate occupancy suppression;
- immediate occupied transition;
- immediate clear transition;
- radar-offline timeout clears stale occupancy once;
- inactive moving/stationary distances are suppressed;
- active target distances are retained independently.
- 1-second stable rich target and distance/energy availability transitions;
- 25 cm distance and 5-point energy change thresholds;
- a 5-second minimum interval and 5-minute maximum refresh;
- inactive energy normalization to zero and inactive distance normalization to `0xFFFF`.

Test command:

```bat
host_tests\run_policy_tests.cmd
```

The policy tests compile with MSVC `/W4 /WX` and pass.

A platform-independent configuration transaction suite adds six passing cases
for all three request routes, complete-record writes, invalid request rejection,
baseline-read failure, write failure rollback, mismatched or missing readback,
rollback failure, and mandatory final hardware readback.

The Zigbee2MQTT converter contract test runs with Node.js and verifies numeric
ZCL Boolean wire-value mapping, the unavailable-distance sentinel, and unique
standard occupancy exposure:

```bat
node zigbee2mqtt\test_converter.mjs
```

## Zigbee device design

The current minimum firmware uses:

- Zigbee Router role;
- maximum 10 child devices;
- native ESP32-H2 IEEE 802.15.4 radio;
- commissioned-network persistence in NVS;
- endpoint `1`;
- Home Automation profile `0x0104`;
- Occupancy Sensor device ID `0x0107`;
- DC power source.

Endpoint 1 exposes these server clusters:

- Basic `0x0000`;
- Identify `0x0003`;
- Occupancy Sensing `0x0406`.
- LD2410 radar data `0xFC00` (custom).

Stable Basic attributes:

```text
Manufacturer: Alex
Model: ESP32-H2-LD2410C
SW build: 0.1.0
```

ZCL has no mmWave occupancy-sensor type. The firmware uses unknown sensor type `0xff` with an empty bitmap rather than falsely identifying the radar as PIR, ultrasonic, or physical contact.

Occupancy reporting:

- updates the standard Occupancy Sensing attribute;
- reports immediately on state transitions;
- deduplicates repeated radar frames;
- does not emit every UART report onto Zigbee;
- fails clear once if the radar stops producing valid data.

Rich reporting requires moving/stationary classifications to remain stable for 1 second before publishing the target flag and its dependent distance/energy availability. Standard occupancy and overall detection-distance availability remain immediate. Numeric changes are rate-limited. Reports use Zigbee binding-table addressing. The external converter's configure hook binds custom cluster `0xFC00` to the coordinator; firmware does not hardcode coordinator short address or endpoint.

Custom cluster `0xFC00` also contains three writable, non-reporting configuration
attributes: presence clear timeout (`0x0100`, `uint16`), maximum moving gate
(`0x0101`, `uint8`), and maximum stationary gate (`0x0102`, `uint8`). The
Zigbee callback never runs UART commands. It restores the post-write attribute
to the last confirmed value and queues a serialized worker transaction. The
worker writes the complete three-parameter LD2410 record and updates the readable
attributes only after a matching hardware readback, or after an actual final
state read following rollback. The converter discards optimistic setter state,
waits one second, and explicitly reads the confirmed attribute.

## Verified Zigbee commissioning and persistence design

Physical commissioning produced real serial output:

```text
Factory-new device; starting network steering
Network steering failed: 0x03; retrying
Network steering completed
```

Verified:

- factory-new initialization succeeded;
- failed steering attempts were retried automatically;
- network steering completed;
- the device joined with its native IEEE address;
- commissioned network information is stored in NVS by the firmware design.

Ordinary reboot/network restoration was physically tested after flashing the reusable-driver refactor without erasing NVS. Serial output showed:

```text
LD2410 radar started on UART1
Radar online; valid periodic frames resumed
Restored commissioned Zigbee network from NVS
```

The device did not report factory-new state or start network steering. The same Home Assistant occupancy entity remained available after the reboot. The board does not need coordinator proximity for normal operation or ordinary reboot testing. Any future factory-reset/re-pair test must give the user advance notice before requiring proximity and explicit notice when the board may be moved away.

## Verified Home Assistant integration

If necessary to work with Home Assistant, the Home Assistant URL and the Home Assistant token are the following environmental variables:
- `HOME_ASSISTANT_URL`
- `HOME_ASSISTANT_TOKEN`

Observed installation:

- Zigbee integration: Zigbee2MQTT.
- Zigbee2MQTT version: `2.10.1`.
- MQTT integration active.
- No observable evidence of active ZHA.
- Permit join was enabled through Home Assistant without restarting or reloading anything else.

The joined device appeared as:

```text
IEEE: <redacted>
Entity: binary_sensor.<ieee_address>_occupancy
Friendly name: <ieee_address> Occupancy
Device class: occupancy
```

Verified Home Assistant behavior:

- exactly one matching occupancy entity exists;
- no duplicate matching entities were visible;
- no unavailable matching entities were visible;
- an initial `off` state was observed;
- physical presence produced `on`;
- the `on` state was read back through Home Assistant with:

```text
state: on
last_changed: 2026-08-27T14:05:48.760365+00:00
last_updated: 2026-08-27T14:05:48.760365+00:00
device_class: occupancy
```

The bot's read-only entity interface does not expose Zigbee2MQTT's raw `interview_completed` field. Successful capability discovery, entity creation, and live state updates strongly demonstrate a completed interview.

Manufacturer/model are present in the Basic cluster but were not projected into the bot's accessible entity-state attributes, so they could not be independently read back through that interface. They must not be duplicated through arbitrary entities merely to make them visible there.

## Home Assistant entities currently created

Default entities:

```text
binary_sensor.<ieee_address>_occupancy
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

Verified clear-room states after converter installation, re-interview, and configure were occupancy `off`, both target flags `off`, all three distances unavailable, and both energy values `0`. The converter-save, device-interview, and device-configure MQTT responses each returned `status: ok`. Temporary response-capture discovery sensors were removed after validation.

On 2026-08-28, the updated converter save returned `status: ok`; a
Zigbee2MQTT-only restart returned the bridge online, and interview/configure
returned `status: ok`. Home Assistant then exposed exactly 11 active expected
entities: one authoritative occupancy entity, seven rich telemetry entities,
and three writable numeric controls. Initial hardware-confirmed controls were
timeout `5`, moving gate `8`, and stationary gate `8`.

Each control completed a conservative reversible cycle: timeout `5 → 6 → 5`,
moving gate `8 → 7 → 8`, and stationary gate `8 → 7 → 8`. Raw Zigbee2MQTT
state retained the previous value until the converter's delayed read returned
the hardware-confirmed value at about 1.2 seconds; Home Assistant followed raw
state within 1–31 ms. Serial independently confirmed every requested value.
No optimistic Home Assistant state or error-level Zigbee2MQTT log was observed.
After restoration, all controls were `5/8/8`; exactly 11 entities remained
active and a fresh payload contained occupancy plus all seven rich fields.

On 2026-08-27, live validation found that the first converter revision compared
decoded numeric ZCL Boolean values with JavaScript booleans, causing both rich
target entities to remain `off` while numeric attributes continued updating.
The converter now maps wire values `1` and `0` to `true` and `false`. Zigbee2MQTT
accepted the corrected converter with `status: ok` at `17:52:25Z`; after a
Zigbee2MQTT-only restart the bridge returned online and permit joining remained
off. Moving target then changed `on → off → on`; the clear transition also made
moving distance unavailable and moving energy `0`. Raw Zigbee2MQTT state and
Home Assistant agreed, and exactly eight matching entities remained. A later
physical capture verified stationary-only and combined-target transitions.

## What remains

### Reusable LD2410 driver

Implemented in source and host-tested where platform-independent:

- asynchronous UART event task and parser ownership;
- FIFO/ring-buffer overflow recovery and resynchronization;
- non-blocking state callback contract;
- radar online/offline state and last-valid-frame timestamp;
- serialized recursive configuration sessions;
- ACK correlation with bounded retries and timeouts;
- thread-safe state snapshots and configuration functions;
- engineering mode, parameter and firmware reads, gate/distance limits, clear timeout, gate sensitivities, Bluetooth, factory reset, and radar restart.

The production firmware queues occupancy changes to a separate publisher task, so UART parsing does not wait for the Zigbee stack lock. The configuration-control binary was flashed and valid periodic-frame reception, initial parameter readback, and all three reversible configuration write cycles were observed. A controlled rejected-write path on the preceding single-parameter implementation verified final hardware readback and preservation of the confirmed baseline. Forced mismatch, negative-ACK retry/timeout, and UART overflow recovery remain physically unverified in the current complete-record implementation.

Production startup now makes a warning-only attempt to disable the LD2410C
Bluetooth radio, and the default application log level is warning. Both changes
build successfully; the Bluetooth state and resulting current reduction have not
yet been measured on hardware.

On 2026-08-28, the warning-level binary was flashed through the ordinary ESP-IDF
`flash` target without erasing NVS. The bootloader, application, and partition
table writes passed SHA verification, the board hard-reset, and the application
image loaded from offset `0x10000`. No Bluetooth-disable or startup warning was
emitted during the monitored boot. Zigbee restoration and current consumption
were not measured in that run.

Latest production build result:

```text
build/esp32_h2_ld2410_zigbee.bin
size 0x85c00 bytes; 0x7a400 bytes (48%) free in the app partition
```

### Rich radar entities

Implemented and verified in Home Assistant with restrained reporting:

- moving target;
- stationary target;
- moving target distance;
- stationary target distance;
- detection distance;
- moving energy;
- stationary energy.

The primary standard occupancy entity must continue working without a custom converter.

The external converter is `zigbee2mqtt/esp32_h2_ld2410c.mjs`. It matches the stable Basic identity, registers cluster `0xFC00`, maps inactive distance sentinel `0xFFFF` to unavailable, and binds the custom cluster during device configure. A one-time re-interview is required for devices whose cached endpoint descriptor predates the custom cluster.

LD2410 energy is a dimensionless signal-strength value from 0 to 100. It must not use Home Assistant's electrical-energy device class or units such as kWh.

### Configuration

Implemented and host-tested:

- presence clear timeout;
- maximum moving gate;
- maximum stationary gate;
- asynchronous serialized worker;
- baseline read, complete-record write, mandatory readback, rollback, and final read;
- confirmed-only Zigbee publication;
- converter contract that exposes exactly these three writable controls.

The firmware was flashed without erasing NVS on 2026-08-28. Physical startup
readback returned timeout `5`, maximum moving gate `8`, and maximum stationary
gate `8`; periodic frames resumed and the commissioned network restored. An
initial validation-callback regression affecting local rich updates was found
in serial output, corrected, rebuilt, and reflashed; the follow-up capture had
no recurrence.

Remote Zigbee write/readback is physically verified for all three controls,
including restoration to the original `5/8/8`. A controlled rejected-write
path verified final hardware readback and preservation of the baseline before
the complete-record protocol fix; forced mismatch rollback remains unverified
on the current implementation. Per-gate controls remain omitted, and factory
reset is not exposed as an ordinary writable entity.

### Reporting throttling

Implemented policy keeps standard occupancy immediate, requires rich target flags and their dependent values to remain stable for 1 second, uses a 5-second numeric minimum interval, 25 cm distance changes, 5-point energy changes, and a 5-minute refresh. Host tests cover seven rich-policy cases.

Physical validation on 2026-08-27, under the earlier 60-second refresh policy,
observed moving-only, stationary-only,
combined-target, and clear states across all seven rich entities. The standard
occupancy entity remained unique and on across target-mode changes, then cleared
before the rich stationary fields. Identical normalized clear payloads arrived
at approximately 60 seconds, proving that earlier maximum refresh without steady
10 Hz traffic. The current 5-minute refresh is host-tested but not yet physically
timed.

The first capture exposed 25 moving-target transitions with gaps as short as
77 ms and 195 raw MQTT publications over 150.8 seconds. A 1-second stable-target
filter was implemented and flashed without erasing NVS. In the post-fix capture,
no sub-second Boolean chatter was observed: the shortest moving transition gap
was 1.210 seconds and average raw publication rate fell from 1.293/s to 0.753/s.
Separately reported attributes still create short bursts of up to 13 accumulated
MQTT publications in one second; burst elimination is not claimed.

### Commissioning and physical UX

Still to implement and test:

- exact DevKit button GPIO verified from official documentation;
- short-press non-destructive identify/status action;
- approximately eight-second protected Zigbee factory reset;
- exact onboard RGB LED GPIO verified from official documentation;
- brief boot/pairing/join/error/reset indications;
- LED normally off during paired operation.

### Resilience tests

Still to exercise physically:

- coordinator restart and rejoin;
- Home Assistant restart;
- LD2410 restart;
- radar temporarily disconnected;
- corrupted/truncated UART stream;
- UART FIFO/ring-buffer overflow;
- leave/rejoin behavior;
- factory reset and re-pair;
- watchdog behavior;
- rapid occupancy transitions.

### Documentation and packaging

- Upstream or package the external converter when the device definition is stable.
- Expand troubleshooting and protected reset documentation after those paths are implemented and physically verified.
- Keep `dependencies.lock` reproducible and version-controlled.

## Important implementation decisions

- Official Espressif stack only: ESP-IDF v5.5.4 plus ESP Zigbee SDK v2.
- Zigbee Router is appropriate because the device is continuously powered.
- Standard Occupancy Sensing cluster `0x0406` is the primary HA contract.
- Manufacturer/model strings are stable: `Alex` / `ESP32-H2-LD2410C`.
- Basic occupancy works without a custom Home Assistant integration or Zigbee2MQTT external converter.
- Rich LD2410 features may use one compact manufacturer-specific cluster plus a current Zigbee2MQTT converter.
- Do not redundantly expose identity or occupancy through several clusters/entities.
- Do not expose unreliable or stale measurements.
- Do not flood the Zigbee network with raw radar-frame updates.

## Known limitations

- Coordinator make/model/firmware was not exposed through the bot's read-only HA entity/service interface.
- Exact Home Assistant Core version was not exposed through that interface.
- Existing Zigbee2MQTT external-converter paths could not be inspected through that interface.
- Raw Zigbee2MQTT interview flags and full device-registry metadata were not exposed through the bot's accessible entity-state interface.
- Moving-only, stationary-only, combined-target, and clear states have been observed across all seven rich entities. The post-debounce verification ended occupied after a later re-entry, so that run alone does not establish a final sustained-clear endpoint; clear behavior and the earlier 60-second refresh were established in the preceding capture. The current 5-minute refresh has not yet been timed on hardware.
- Initial LD2410 parameter readback and all three remote configuration write/readback/restoration cycles are physically verified. Controlled failure preserved the confirmed baseline, but forced mismatch rollback on the current complete-record implementation, negative-ACK retry/timeout, restart-command, factory-reset-command, and forced-overflow paths remain physically unverified.
