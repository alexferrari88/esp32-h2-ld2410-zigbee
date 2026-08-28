# LD2410 protocol component

This component contains the heap-free streaming parser and the production ESP-IDF UART driver shared by hardware diagnostics and production firmware.

## Guarantees

- accepts arbitrary UART chunk boundaries;
- recognizes periodic and command/ACK frame families;
- validates declared length, frame footer, mode, target state and internal `AA ... 55 00` markers;
- resynchronizes after junk, malformed, truncated or oversized frames;
- bounds every payload and gate access;
- exposes parser health counters;
- invokes a synchronous callback without allocating memory.

## Host tests

On Windows with current Visual Studio Build Tools and the Desktop development with C++ workload:

```bat
components\ld2410\test\run_host_tests.cmd
```

The root-level `host_tests\run_parser_tests.cmd` performs the same warning-as-error build and test run.

The parser deliberately preserves raw LD2410 distances. Consumers must suppress moving or stationary distance when the corresponding target flag is false because live hardware testing showed that those fields may retain an old value after target clearance.

## ESP-IDF driver

`ld2410_create()` installs and owns the configured UART driver and starts one asynchronous UART-event task. It provides:

- FIFO/ring-buffer overflow flushing and parser resynchronization;
- periodic state callbacks with online/offline status and the last-valid-frame timestamp;
- thread-safe state and parser-counter snapshots;
- serialized configuration sessions using a recursive mutex;
- command/ACK correlation, bounded retries, and bounded timeouts;
- parameter and firmware-version reads, plus complete three-parameter configuration writes;
- engineering-mode, gate/distance, clear-timeout, per-gate sensitivity, Bluetooth, factory-reset, and restart commands.

The state callback executes on the UART-owner task. Keep it non-blocking and never call a synchronous command function from that callback, because the UART task must remain free to parse the corresponding ACK. The production application queues occupancy publication to a separate task so Zigbee lock acquisition never blocks UART parsing or the Zigbee mainloop.

Maximum moving and stationary gates accept the vendor-documented range 2–8. Sensitivities accept 0–100 for gates 0–8. Configuration writes are acknowledged, but higher-level Zigbee controls must still read back the resulting parameters before reporting success to a user.

The host test command now runs both the original ten parser cases and eleven driver-core cases covering frame construction, capacity/range bounds, exact sensitivity and complete configuration payload encoding, vendor-example ACK decoding, ACK matching, bounded retry decisions, online/offline state, and 32-bit clock wrap.
