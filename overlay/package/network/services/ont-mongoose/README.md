# Tenda HG1 Mongoose OpenWrt package

This is the existing ONT application, updated to Mongoose 7.23, with a native
OpenWrt backend. It is an experimental **compile-only qualification port**, not
feature parity with the stock Realtek firmware. No device was accessed or flashed
while developing this package.

## Sources retained

Copied from `/home/anyelo/ont-httpd` on 2026-10-17:

- `src/main.c`: existing session authentication, CSRF, HTTP API, HTTP/MQTT telemetry
  and async diagnostics orchestration. The OpenWrt copy removes the stock `boa`
  process-name impersonation, avoids logging configuration values, and rejects
  firmware upload at the header stage with HTTP 501.
- `src/mongoose.[ch]`: Mongoose 7.23 with the local socket-error patch and a
  musl-only monotonic timer path. Uses its built-in TLS implementation
  and IPv6 socket support; no extra TLS library is required.
- `src/netvalidate.[ch]`, `src/apmib.h`: retained unchanged.
- `src/diag.c`: retained diagnostics with an added single-job guard, a child
  alarm deadline and event-loop reaping independent of browser polling.
- `www/`: original UI, translations, branding, status SVG, pages and styles.
  `openwrt-port.js` exposes only supported pages and adds native UCI LAN/WAN forms.
  A read-only HG1 optical-adaptation page separates factory-plan validation,
  digital staging, requested guards and cached driver state.
  Other original page definitions remain in the source assets but are not offered
  as working controls.
- `src/telemetry_config.inc`: portable validation, atomic update and configuration
  logic extracted from the user's `apmib_rtl.c`; Realtek identity calls are replaced
  with the OpenWrt read-only serial accessor. Its configuration is under `/etc/ont`.

`SOURCE_ORIGIN.sha256` records hashes of the original files before adaptation.
The stock `libmib`, `librtk`, vendor executables, existing private keys, passwords,
and device-specific configuration are **not included**.

## Implemented backend

- Status from `/proc/uptime`, `/proc/meminfo`, kernel hostname, netifd/ubus and
  network sysfs. Public serial from the driver's `onu_sn` parameter or
  `gpon.identity.sn`.
- GPON O-state, LOS and initialization state from `/proc/gpon_health`.
  Unknown LOS and unmeasured values remain JSON `null`. O5 is not represented as
  proof of OMCI MIB synchronization.
- Configuration mapping for LAN IPv4/netmask/gateway, hostname and WAN
  proto/device/credentials/static IPv4 via **argv-only** UCI commands (the initial
  WAN form exposes disabled, DHCP and PPPoE; static IPv4 remains API-only). Commit
  schedules a netifd reload; no vendor `apmib` library is linked.
- Existing telemetry HTTP and MQTT transports, fields, topics, grouping, delivery
  validation, Start/Stop/Test controls, and the system/GPON health data adapters.
  Hardware PON counters and optical DDM emit `null`, not fabricated values.
- Request bodies are capped at 8 KiB, receive buffers at 16 KiB and accepted
  management sockets at 12 to bound memory on the 32 MiB device. Temporary
  telemetry files are created with umask 0077 before credentials are written.
- OpenWrt shadow authentication: `root` or `admin` authenticates the root account;
  `ontuser` or `user` authenticates an explicitly provisioned limited account.
  Empty and locked accounts are rejected. No default password is added.
- Async ping/traceroute, existing sessions/CSRF/rate limiting and security headers.
- `procd` service at `/etc/init.d/ont-mongoose`. Settings are in
  `/etc/config/ont_mongoose`. Default HTTP port 80, with no LuCI/uhttpd dependency.
  Set `tls=1` and provision unique `/etc/ont/cert.pem` and `/etc/ont/key.pem` to use
  HTTPS. Missing TLS material makes the service fail closed; it does not silently
  downgrade to HTTP. No real device certificate/key was copied.

## Calibration-status contract

Authenticated `GET /api/status/calibration` is available to admin and limited
users. It consumes only `/var/run/hg1-optics-status.json`, published atomically
by the provisioner, plus `/proc/gpon_health` and the three read-only kernel
parameters `gpon_hold`, `laser_off`, `skip_bosa`. It neither invokes provisioning
nor reads MTD, optical parameters or the private `hg1-optics-plan.json`.

Schema 1 is exactly six keys, in arbitrary order:

```json
{"schema":1,"adapter":"rtl8290b-hg1-v1","plan_valid":true,"digital_profile_staged":false,"stage":"plan-ready","reason":"plan-valid"}
```

`stage` permits `missing`, `invalid`, `plan-ready`, `staged`, `driver-rejected`.
`missing`/`invalid` require both booleans false; `plan-ready`/`driver-rejected`
require true/false; `staged` requires true/true. `reason` permits `not-run`,
`factory-unavailable`, `invalid-plan`, `unsupported-profile`, `plan-valid`,
`driver-not-ready`, `driver-rejected`, `staged-guarded`, `internal-error`.
The parser rejects additional or duplicate keys, escaped strings, malformed
JSON, embedded NUL, trailing data and files larger than 1023 bytes. Missing or
invalid reports yield `summary_available=false` and unknown plan/staging fields.
No producer-controlled string outside the fixed vocabulary is returned.

`plan_valid` proves only the factory file's structure and consumed fields.
`digital_profile_staged` reports the provisioner's driver-confirmed GPON digital
staging. This image always reports `hardware_qualified=false`,
`optical_calibration_applied=false`, `activation_supported=false` and
`ddm_available=false`. Kernel `activation_ready` remains an independent actual
cached value: an unexpected activation is visible, never hidden by those policy
flags. Guard booleans describe requested kernel configuration, not a physical
laser measurement. Missing, malformed or incomplete health/guard files remain
unknown. No plan is interpreted as evidence of O5, OMCI synchronization or DDM.

## Deliberately unavailable

Firmware upload/write/commit/boot selection, ZRVBoot mode changes, factory reset,
reboot, configuration partition backup/restore, identity cloning, OMCI provisioning
controls, EPON, account modifications, ACL/firewall/IPv6 configuration editors,
stock dynamic password rotation, and hardware diagnostic counters are not ported.
They return an error or are hidden in the capability-filtered UI.

The backend never reads `/proc/gpon`: the upstream full dump performs slow optical
I2C work and consumes hardware PM counters. A future safe cached DDM interface is
needed before optical measurements can be shown. The `--opticald` mode is a no-op
because this version has no heavy polling worker.

The HG1 qualification image uses a RAM overlay. UCI and telemetry changes are
**lost on reboot**. The UI states this explicitly. Factory storage remains read
only. Credentials must be provisioned through the local recovery/console workflow
before a later hardware trial; no trial is authorized or performed by this work.

## Verification

Run `python3 tests/test_port.py > tests/host-result.json` from this package directory. It builds the real C backend
with explicit external UCI/ubus/shadow fixtures, launches it only on localhost,
checks auth/CSRF/validation and disabled flash paths, rejects malformed or
contradictory calibration reports, verifies actual guards remain independent
of plan validity, serves the existing UI,
delivers telemetry to a local HTTP collector, and negotiates built-in TLS using a
fresh ephemeral test key. Test fixture code is not part of `Build/Compile` and is
not installed into the image. Results are in `tests/host-result.json`.

Build this package through the ordinary OpenWrt target build. Its runtime package
dependencies are `uci` and `ubus` (already in the base image). musl supplies `crypt`;
only glibc builds add `libcrypt-compat`. Size qualification is performed on the
complete image, not inferred from this package's host binary size.
