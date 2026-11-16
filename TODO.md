# Pending LuCI changes

These requested administration changes follow the current driver and MIB work. They should remain in the standalone LuCI package and use neutral labels.

- [ ] Extend LED configuration with controls for the Ethernet switch LED and the PWR LED, after checking the hardware control paths and their existing driver ownership.
- [x] Move Telemetry from the GPON menu to Services, preserving its saved configuration and compatibility with existing bookmarks. Release 15 passes the browser and persistence checks; deployment on the test unit is pending.

Power LED support uses the standard `leds-gpio` module in the built candidate. Physical control and the switch LED interface remain in progress. [Current software qualification](reports/mib-dump-20261116/README.md)
