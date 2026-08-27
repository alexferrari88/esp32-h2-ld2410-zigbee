# LD2410C UART diagnostic

This temporary firmware proves the physical UART path before Zigbee is introduced.

```text
UART1 RX: GPIO10
UART1 TX: GPIO11
256000 baud, 8N1
```

At startup it validates ordinary periodic frames, then requests engineering mode using acknowledged LD2410 configuration commands. State changes are logged immediately; measurements and parser counters are summarized once per second.

A continuous stream of malformed frames is a hardware/protocol failure and blocks the Zigbee phase.
