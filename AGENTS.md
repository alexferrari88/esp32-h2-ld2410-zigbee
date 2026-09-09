# Repository instructions

- Never read, print, copy, commit, or expose values from `.env` or other credential files.
- Preserve uncommitted work. Do not clean, reset, erase NVS, factory-reset, remove, or re-pair hardware unless the user explicitly requests it.
- Keep ESP-IDF pinned to v5.5.4 and `espressif/esp-zigbee-lib` pinned exactly to 2.0.4 unless an upgrade is the task.
- Do not add Wi-Fi or MQTT transport to the firmware. Zigbee Occupancy Sensing remains the authoritative presence contract.
- Use host tests and a firmware build to validate source changes. Document only behavior actually observed.
- Read `worklog.md` before ongoing project work and keep its current status and next action accurate.

## Home Assistant

- Use the environmental variables `HOME_ASSISTANT_URL` and `HOME_ASSISTANT_TOKEN` to handle with Home Assistant.
