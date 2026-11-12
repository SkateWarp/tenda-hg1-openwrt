# Tenda HG1 management interface

This package adapts the existing ONT application to Mongoose 7.23 and a native OpenWrt backend. It exposes the networking and optical state implemented by the HG1 port without linking stock Realtek SDK libraries. The firmware remains a hardware-unvalidated candidate; the interface must not be read as a claim of stock feature parity or a successful optical connection.

## Source and runtime design

The application was copied from the local `ont-httpd` project on 2026-10-17. `SOURCE_ORIGIN.sha256` records the original files before adaptation. Existing sessions, CSRF protection, HTTP/MQTT telemetry, diagnostics, translations and visual assets were retained. The OpenWrt port removes stock `boa` process-name impersonation, avoids logging configuration values and rejects firmware uploads at the header stage with HTTP 501. Stock `libmib`, `librtk`, vendor executables, private keys and per-device configuration are not included.

Mongoose keeps the local socket-error fix and the musl monotonic-clock path. It uses its built-in TLS implementation and IPv6 sockets, independently of the mbedTLS/libustream libraries used by LuCI. Diagnostics allow one asynchronous job, impose a child deadline and reap it from the event loop without relying on browser polling. Request bodies are limited to 8 KiB, receive buffers to 16 KiB and accepted management sockets to 12. Telemetry files are created with umask 0077 before credentials are written.

`openwrt-port.js` presents only supported pages and native UCI forms. Other inherited page definitions remain in the source assets but are not offered as functioning controls. Portable telemetry configuration logic was extracted into `telemetry_config.inc`; the stock identity calls were replaced by a read-only OpenWrt accessor, and settings live under `/etc/ont`.

## Configuration and authentication

The backend reads uptime, memory, hostname, netifd/ubus and network sysfs. The public serial comes from the driver's `onu_sn` parameter or `gpon.identity.sn`. LAN addressing, hostname, WAN protocol, device, credentials and static IPv4 are mapped through argv-only UCI invocations. The initial WAN form exposes disabled, DHCP and PPPoE modes; static IPv4 is available through the API. Network changes use the HG1 policy application and its rollback path.

Authentication uses `/etc/shadow`. The `root` and `admin` names address the root account, while `ontuser` and `user` address an explicitly provisioned limited account. Empty and locked accounts are rejected, and no default password is installed. Session authentication, CSRF checks, rate limits and response security headers remain enabled.

The procd service is `/etc/init.d/ont-mongoose`, configured through `/etc/config/ont_mongoose`. The service is disabled by default. When enabled, it listens on `127.0.0.1:8080`; LuCI can explicitly enable LAN access and configure telemetry. Ports 80 and 443 are reserved for the primary LuCI interface. Enabling `tls=1` requires a unique certificate at `/etc/ont/cert.pem` and key at `/etc/ont/key.pem`. Missing TLS material stops the service instead of silently falling back to HTTP.

## Optical and storage status

GPON state, LOS and initialization state come from `/proc/gpon_health`. Unknown or unmeasured values remain JSON null. O5 alone is not evidence of OMCI MIB synchronization.

Authenticated calibration status consumes the provisioner's atomically published `/var/run/hg1-optics-status.json`, the cached kernel health record and read-only guard parameters. It does not invoke provisioning or read raw MTD, optical parameters or the private calibration plan. Schema 1 requires exactly six fields: `schema`, `adapter`, `plan_valid`, `digital_profile_staged`, `stage` and `reason`. The parser accepts only the documented finite vocabulary and valid boolean combinations; it rejects duplicate or extra keys, escaped strings, malformed JSON, embedded NUL, trailing content and files larger than 1,023 bytes. Missing or invalid reports produce unknown state rather than a success claim.

Plan validity describes parsed factory data. Digital staging describes driver-confirmed register staging. The current implementation supports optical activation and reports whether the cached runtime has completed cold and post-cold configuration, but `hardware_qualified` remains false. Requested guard values and `activation_ready` are reported independently; no software flag proves that the laser is physically inhibited.

Optical measurements come only from `/proc/hg1_optics`, whose I/O is owned by the kernel worker. Temperature, voltage, bias and transmit/receive power are returned only for valid channels no more than 15 seconds old. Missing, malformed, expired or faulted samples remain null. The backend does not read the heavy `/proc/gpon` dump, which performs optical I2C and consumes hardware counters. The legacy `--opticald` mode does not run another polling worker.

The current image provides a dedicated 1 MiB JFFS2 overlay. The UI checks that `/dev/mtdblock6` is mounted at `/overlay` as writable JFFS2 before reporting persistent storage. RAM fallback remains temporary. This replaces the earlier qualification image's RAM-only behavior; it does not establish physical NOR reliability.

## Unsupported operations and verification

The web backend does not implement firmware writing, boot selection, ZRVBoot policy, factory reset, reboot, partition backup/restore, identity cloning, OMCI provisioning controls, EPON, account changes, arbitrary register or shell commands, or the stock dynamic password rotation. Unsupported operations return an error or are absent from the exposed UI. Console installation and sysupgrade are documented separately by the board port.

Run the host checks from this package directory with the following command:

```sh
python3 tests/test_port.py > tests/host-result.json
```

The suite builds the actual C backend with explicit UCI, ubus and shadow fixtures and binds only to localhost. It checks authentication, CSRF, validation, disabled flash operations, calibration parsing, independent guard reporting, optical cache expiry, persistence reporting and the UI. It delivers telemetry to a local HTTP collector and tests built-in TLS with an ephemeral key. Fixtures are neither compiled into nor installed in the firmware.

The package builds through OpenWrt and depends on `uci` and `ubus`, which are already in the base image. musl supplies `crypt`; only glibc builds add `libcrypt-compat`. Complete image measurements, not the host executable's size, determine whether the firmware fits.
