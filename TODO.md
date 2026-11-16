# Pending LuCI changes

These requested administration changes follow the current driver and MIB work. They should remain in the standalone LuCI package and use neutral labels.

- [x] Expose the Ethernet switch and power LEDs through standard LED configuration.
- [x] Move Telemetry to Services and retain the earlier bookmark and saved configuration.

The installed build uses the standard `leds-gpio` module for power and the switch driver for the Ethernet link and activity indicator. The [physical upgrade and warm boots](reports/upgrade-multicast-20261116/README.md) verified driver readback, retained configuration and reconciliation of the APK catalogue. Front-panel confirmation of the LED controls remains pending.
