# Wiring

Disconnect USB power before changing any wire.

```text
ESP32-H2-DevKitM-1        HLK-LD2410C
──────────────────        ────────────
5V                 ─────► VCC
GND                ─────► GND
GPIO10  [UART RX]  ◄───── TX
GPIO11  [UART TX]  ─────► RX
```

The LD2410C `OUT` pin is deliberately not connected. Presence is derived from validated UART frames, not the module's digital output.

## UART

- Baud: 256000
- Data bits: 8
- Parity: none
- Stop bits: 1
- Flow control: none
- Protocol byte order: little-endian

The LD2410C requires a 5 V supply capable of at least 200 mA. Its UART signalling is 3.3 V TTL-compatible. A common ground is mandatory.

## USB connectors

Use the ESP32-H2-DevKitM-1 connector that exposes the ESP32-H2 native USB Serial/JTAG interface. The validated board enumerated as Espressif `VID:PID 303A:1001`. The COM-port assignment is ephemeral; enumerate it on each host instead of hard-coding one.
