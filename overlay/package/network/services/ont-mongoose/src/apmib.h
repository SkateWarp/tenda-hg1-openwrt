/*
 * apmib.h - Backend abstraction for the ONT web daemon.
 *
 * This is the SEAM between mongoose (generic, portable) and YOUR firmware
 * (Realtek RTL96xx, apmib, OMCI, mtd). main.c only ever calls these functions;
 * it never touches apmib_get/apmib_set directly. That keeps the HTTP layer
 * buildable on a normal host (against apmib_mock.c) and the firmware-specific
 * guts isolated in apmib_rtl.c.
 *
 * Contract: every function returns 0 on success, negative on error
 * (unless noted otherwise).
 */
#ifndef ONT_APMIB_H
#define ONT_APMIB_H

#include <stddef.h>

#ifndef ONT_TLM_TEST_FILE
#define ONT_TLM_TEST_FILE "/var/run/ont_tlm_test"
#endif
#ifndef ONT_TLM_STATUS_FILE
#define ONT_TLM_STATUS_FILE "/tmp/ont_tlm_stat"
#endif

/* Distinguished ont_action() return: the apmib config plane is contended right now, so the action
 * was NOT attempted (rather than fork a child that would block the single-threaded event loop).
 * main.c maps this to HTTP 503 so the client can simply retry. Any other negative = real failure. */
#define ONT_EBUSY (-2)

/* Distinguished ont_action() return: the action forked a child to run its (slow) config-write
 * command sequence off the event loop and DEFERRED the HTTP reply. main.c must NOT reply now — it
 * calls ont_async_bind() with the connection id, then ont_async_reap() in its poll loop to send
 * the real 200/501 when the child finishes. Keeps the single-threaded loop responsive. */
#define ONT_DEFERRED (-3)

/* Distinguished ont_action() return: the authenticated caller is not allowed to perform this
 * otherwise valid action. main.c maps this to HTTP 403 instead of reporting a generic 501. */
#define ONT_EPERM (-4)

/* Distinguished ont_action() return: the requested setting conflicts with an active policy.
 * main.c maps this to HTTP 409 and a useful explanation instead of a generic implementation error. */
#define ONT_ECONFLICT (-5)

/* Distinguished ont_action() return: the action exists, but one or more request
 * values failed validation. main.c maps this to HTTP 400. */
#define ONT_EINVAL (-6)

/* Distinguished ont_action() return: an ISP profile is incompatible with the configured optical
 * protocol, or the browser submitted a protocol snapshot that is no longer current. */
#define ONT_EPROFILE (-7)

/* Distinguished ont_action() return: ZRVBoot is in Legacy mode, where device
 * identity and cloning writes are intentionally disabled. */
#define ONT_ELEGACY (-8)
void ont_async_bind(unsigned long conn_id);          /* bind the just-deferred action to a connection */
int  ont_async_reap(unsigned long *conn_id, int *ok); /* 1+fill if one finished (removed), else 0 */

/* Lifecycle ------------------------------------------------------------- */
int  ont_backend_init(void);
void ont_backend_free(void);
/* Run deferred backend work that must happen after an HTTP reply has had time
 * to leave the socket (notably LAN re-addressing and ELAN MAC changes). */
void ont_backend_poll(void);

/* Config plane ----------------------------------------------------------
 * get/set operate on a logical key namespace YOU define (e.g. "wan.vlan",
 * "wan.mode", "lan.ip"). The rtl backend maps each key to the right MIB id.
 * set() only stages; commit() persists to flash (apmib_update / flash write).
 */
int  ont_cfg_get(const char *key, char *out, size_t outlen);
int  ont_cfg_set(const char *key, const char *val);
int  ont_cfg_commit(void);

/* Render /var/dnsmasq-v4.conf (IPv4 LAN DHCP) from the backend config, for the dnsmasq
 * consolidation (ndwatch reloads dnsmasq on change). Called at startup and after DHCP
 * commits. Host/mock backend writes nothing meaningful. 0 ok / -1 fail. */
int  ont_dhcpv4_write(void);

/* On-device self-test of the IPv4 generator (in-memory apmib only, nothing persists). Prints to
 * stdout; invoked via `ont-httpd --selftest-dhcpv4`. Returns 0. */
int  ont_selftest_dhcpv4(void);

/* Status plane ----------------------------------------------------------
 * Writes a JSON OBJECT (no outer key) describing the group into `out`.
 * group: "system" | "optical" | "omci" | "wan"
 * Example optical output: {"rx_dbm":-18.2,"tx_dbm":2.1,"temp_c":41,"volt":3.3}
 */
int  ont_status_json(const char *group, char *out, size_t outlen);

/* Narrow pre-auth diagnostics used only by the LOS entry screen. The PON LOS/state
 * check is cheap and current; optical DDM remains opticald-cache-backed so an
 * unauthenticated browser can never make the HTTP event loop touch the slow I2C path.
 * Returns a JSON object with los/state/pon_mode and a nested optical object. */
int  ont_los_status_json(char *out, size_t outlen);

/* opticald: the DRIVER-HEAVY status groups (optical/omci ME dumps) are read by ONE background instance
 * of this binary run as `ont-httpd --opticald`, which publishes them to /tmp cache files; ont_status_json
 * then serves those instantly (never blocks the event loop). ont_status_daemon() is the daemon body (never
 * returns); ont_status_daemon_ensure() launches it if it isn't already running (call at web startup). */
void ont_status_daemon(void);
void ont_status_daemon_ensure(void);
/* Read a heavy group's cache WITHOUT signaling web demand (for the telemetry pusher). 0 = value in out,
 * -1 = no cache yet (skip). opticald keeps "optical" warm at the telemetry cadence while a target is set. */
int  ont_status_cached(const char *group, char *out, size_t outlen);

/* Cheap raw GPON activation-state read for telemetry (O1..O7). This is one
 * librtk query, with no OMCI dump, helper process, or optical I2C access. */
int  ont_pon_state_raw(unsigned int *state);

/* Stock PPP setup sets pppN txqueuelen to zero, while its qdisc reset depends on a /bin/tc that is
 * missing from the firmware. Complete the reset through rtnetlink, then retain qlen 3 as a fallback.
 * No helper process or added device binary is required. Returns the number of interfaces repaired. */
int  ont_ppp_txqlen_reconcile(void);

/* Action plane ----------------------------------------------------------
 * Side-effecting operations. args_json may be NULL.
 *   "wan_apply"        - re-apply WAN/VLAN config (the apmib commit +
 *                        OMCI re-provision sequence you traced:
 *                        omci_dmm_pon_wan_rule_xlate -> pf_rtl96xx_UpdateVeipRule)
 *   "omci_reprovision" - force OMCI re-sync without full WAN rebuild
 *   "reboot"           - reboot the box
 *   "factory_reset"    - apmib defaults + reboot
 *   "fw_upgrade"       - flash inactive A/B bank (see README; TODO scaffold)
 */
int  ont_action(const char *action, const char *args_json);
/* main.c sets the current caller's privilege before each ont_action so the backend can apply
 * defense-in-depth guards (e.g. keeping limited-user ACL writes off TCP 22 and 80). */
void ont_set_caller_admin(int is_admin);

/* Runtime reboot marker. It lives in volatile storage: browser sessions and daemon restarts see
 * the pending state, while a successful device reboot clears it naturally. */
int  ont_reboot_pending(void);

/* Factory-reset onboarding markers. Pending is persistent across normal
 * reboots; waiting is volatile and means Apply has started OMCI reprovision. */
int  ont_onboarding_pending(void);
int  ont_onboarding_waiting(void);

/* ZRVBoot policy helpers. The non-ZRVBoot backend returns false for Legacy
 * mode, so common HTTP code can fail closed without conditional call sites. */
int  ont_zrvboot_legacy_active(void);
/* Arm the kernel/config reset for the next reboot without rebooting here.
 * Used by ordinary factory reset and by the Legacy-mode transaction so the
 * HTTP response can leave the socket before the single required restart. */
int  ont_factory_reset_prepare(void);

/* In-process telemetry pusher configuration. The compact field map stores one
 * destination per metric: 0=off, 1=top level, 2..4=user-named JSON group. */
enum ont_tlm_field {
  ONT_TLM_STATE_RAW = 0,
  ONT_TLM_RX_DBM,
  ONT_TLM_TX_DBM,
  ONT_TLM_TEMP_C,
  ONT_TLM_VOLT,
  ONT_TLM_BIAS_MA,
  ONT_TLM_VENDOR,
  ONT_TLM_CPU_PCT,
  ONT_TLM_UPTIME_S,
  ONT_TLM_MEM_FREE_KB,
  ONT_TLM_BYTES_TX,
  ONT_TLM_BYTES_RX,
  ONT_TLM_PACKETS_TX,
  ONT_TLM_PACKETS_RX,
  ONT_TLM_UNICAST_TX,
  ONT_TLM_UNICAST_RX,
  ONT_TLM_MULTICAST_TX,
  ONT_TLM_MULTICAST_RX,
  ONT_TLM_BROADCAST_TX,
  ONT_TLM_BROADCAST_RX,
  ONT_TLM_ONU_ID,
  ONT_TLM_ALARM_LOS,
  ONT_TLM_ALARM_LOF,
  ONT_TLM_ALARM_LOM,
  ONT_TLM_ALARM_SF,
  ONT_TLM_ALARM_SD,
  ONT_TLM_ALARM_TX_TOO_LONG,
  ONT_TLM_ALARM_TX_MISMATCH,
  ONT_TLM_ACTIVATION_SN_REQUESTS,
  ONT_TLM_ACTIVATION_RANGING_REQUESTS,
  ONT_TLM_DS_PLOAM_RECEIVED,
  ONT_TLM_DS_PLOAM_CRC_ERRORS,
  ONT_TLM_DS_PLOAM_PROCESSED,
  ONT_TLM_DS_PLOAM_OVERFLOW,
  ONT_TLM_DS_PLOAM_UNKNOWN,
  ONT_TLM_DS_BWMAP_RECEIVED,
  ONT_TLM_DS_BWMAP_CRC_ERRORS,
  ONT_TLM_DS_BWMAP_OVERFLOW,
  ONT_TLM_DS_BWMAP_INVALID_0,
  ONT_TLM_DS_BWMAP_INVALID_1,
  ONT_TLM_DS_GEM_LOS,
  ONT_TLM_DS_GEM_NON_IDLE,
  ONT_TLM_DS_GEM_OVER_INTERLEAVE,
  ONT_TLM_DS_GEM_PACKET_LENGTH_MISMATCH,
  ONT_TLM_DS_GEM_MULTIPLE_FLOW_MATCH,
  ONT_TLM_DS_ETH_UNICAST,
  ONT_TLM_DS_ETH_MULTICAST,
  ONT_TLM_DS_ETH_MULTICAST_FORWARDED,
  ONT_TLM_DS_ETH_MULTICAST_LEAKED,
  ONT_TLM_DS_ETH_FCS_ERRORS,
  ONT_TLM_DS_OMCI_RECEIVED,
  ONT_TLM_DS_OMCI_CRC_ERRORS,
  ONT_TLM_DS_OMCI_PROCESSED,
  ONT_TLM_DS_OMCI_BYTES,
  ONT_TLM_US_DBR_DBRU,
  ONT_TLM_US_PLOAM_TRANSMITTED,
  ONT_TLM_US_PLOAM_PROCESSED,
  ONT_TLM_US_PLOAM_URGENT,
  ONT_TLM_US_PLOAM_URGENT_PROCESSED,
  ONT_TLM_US_PLOAM_NORMAL,
  ONT_TLM_US_PLOAM_NORMAL_PROCESSED,
  ONT_TLM_US_PLOAM_SERIAL_NUMBER,
  ONT_TLM_US_GEM_BLOCKS,
  ONT_TLM_US_GEM_BYTES,
  ONT_TLM_US_OMCI_PROCESSED,
  ONT_TLM_US_OMCI_TRANSMITTED,
  ONT_TLM_US_OMCI_BYTES,
  ONT_TLM_ROGUE_TX_TOO_LONG,
  ONT_TLM_ROGUE_TX_MISMATCH,
  ONT_TLM_FIELD_COUNT
};
#define ONT_TLM_DIAG_FIRST ONT_TLM_ONU_ID
#define ONT_TLM_DEFAULT_MAP \
  "11111110000000000000" \
  "00000000000000000000" \
  "00000000000000000000" \
  "000000000"
#define ONT_TLM_GROUPS 3
#define ONT_TLM_GROUP_KEY_LEN 25
#define ONT_TLM_TOPIC_LEN 128
enum ont_tlm_stream {
  ONT_TLM_STREAM_SNAPSHOT = 0,
  ONT_TLM_STREAM_ALARM_STATE,
  ONT_TLM_STREAM_ALARM_EVENT,
  ONT_TLM_STREAM_AVAILABILITY,
  ONT_TLM_STREAM_INVENTORY,
  ONT_TLM_STREAM_COUNT
};
struct ont_telemetry_cfg {
  int enabled, port, poll, heartbeat;
  char host[64], path[96], station_id[64];
  char field_map[ONT_TLM_FIELD_COUNT + 1];
  char group[ONT_TLM_GROUPS][ONT_TLM_GROUP_KEY_LEN];
  char transport[8];
  char mqtt_host[64], mqtt_client[64], mqtt_user[64], mqtt_pass[64];
  int mqtt_port, mqtt_qos, mqtt_keepalive, mqtt_retain, topic_mode_single;
  char stream_map[ONT_TLM_STREAM_COUNT + 1];
  char topic_single[ONT_TLM_TOPIC_LEN];
  char topic[ONT_TLM_STREAM_COUNT][ONT_TLM_TOPIC_LEN];
};
int  ont_telemetry_config(struct ont_telemetry_cfg *cfg);
int  ont_telemetry_delivery_set(const struct ont_telemetry_cfg *cfg);
int  ont_telemetry_payload_set(const char *field_map, const char *group1,
                               const char *group2, const char *group3);
/* Compatibility accessor used by older companion tools. Optional output
 * pointers may be NULL; station_id falls back to the GPON serial when unset. */
int  ont_telemetry_target(int *enabled, char *host, int hlen, int *port,
                          char *path, int plen, int *poll,
                          char *station_id, int slen, int *heartbeat);

/* Auth ------------------------------------------------------------------
 * Return 1 if credentials are valid, 0 otherwise. Wire this to your
 * dynauth date-rotating scheme (dynauth.c) or the apmib admin creds.
 */
int  ont_auth_check(const char *user, const char *pass);
const char *ont_auth_role(const char *user);  /* "admin" | "user" (for UI mode) */
int  dynauth_refresh_passwd(void);  /* synchronize the selected admin credential into SSH */
int  ont_set_epoch(long epoch);     /* browser clock sync (bounded 2024..2035); refreshes SSH pw */
/* ping/traceroute — ASYNC so the single-threaded event loop never blocks on a slow tool.
 * start() spawns a detached child (0 ok / -1 bad input); poll() reads the accumulated output
 * non-blocking and sets *running (1 while the tool is still executing). */
int  ont_diag_start(const char *tool, const char *target);
int  ont_diag_poll(char *out, size_t outlen, int *running);
int  run_argv(char *const argv[]);  /* safe (no-shell) command runner, 15 s deadline */
int  run_argv_timeout(char *const argv[], long deadline_secs);  /* <=0 = wait forever */

/* Gated verbose serial narration. NO-OP unless the gate file /var/config/ont_verbose exists; when
 * it does, each call writes one "[ont-httpd] <msg>\n" line to /dev/console (the serial port), so a
 * firmware flash / login / action narrates itself on the console. Falls back to stderr if the
 * console won't open. The gate is re-checked at most once every ~3 s, so `> /var/config/ont_verbose`
 * takes effect within seconds without a restart and costs almost nothing when off. */
void ont_vlog(const char *fmt, ...)
#if defined(__GNUC__)
  __attribute__((format(printf, 1, 2)))
#endif
  ;

/* Web-server listen config (persisted /var/config). Sets *enabled + *port; lockout-guarded so the
 * box is never left with BOTH web and SSH off. Returns 0. main.c binds this at boot + on web_set. */
int  ont_web_cfg(int *enabled, int *port);

/* Unauthenticated login-page banner: device wall-clock (ISO8601 local) + the
 * U-Boot MAC (`nv getenv ethaddr`). Served at GET /api/devinfo before login.
 * Returns {"time":"YYYY-MM-DDTHH:MM:SS","mac":"xx:xx:xx:xx:xx:xx"}. 0 on success. */
int  ont_devinfo_json(char *out, size_t outlen);


/* ==== FEATURE admin_password ==== */
/* Password-change plane for the two interactive login realms.
 * realm: "admin" | "user". Verifies oldpw against the stored
 * password, validates newpw (<=30, no space, safe_token charset), optionally
 * renames the account (newname NULL/"" = keep), then persists to flash.
 * Returns 0 on success, negative on error. */
int ont_set_password(const char *realm, const char *oldpw, const char *newpw, const char *newname);
/* ==== /FEATURE admin_password ==== */


/* Config backup/restore (config mtd partition, NOT firmware banks) ------- */
int  ont_config_backup_file(const char *path);          /* copy config partition -> path (read-only) */
int  ont_config_restore(const char *data, size_t len);  /* validate + persist; caller schedules reboot */


/* Firmware upgrade (stream to INACTIVE A/B bank) -- GATED + UNTESTED -------
 * Streamed because the box has ~1 MB RAM (can't buffer a multi-MB image).
 *   begin: reserve the upload slot; allow_foreign is accepted only while a
 *          valid device-bound ZRVBoot Legacy-mode ticket is active
 *   chunk: append bytes as they arrive off the socket
 *   end:   fsync, then DELEGATE the flash to a detached child process (like boa->configd): the
 *          child runs fwu_starter.sh + on success the sw_commit boot-flip, then EXITS (NO reboot --
 *          the UI asks the user to restart now or later). Returns 0 if launched, <0 if it couldn't.
 *   poll:  non-blocking result -- 1=flashing, 0=done OK, -1=failed/none (idempotent, reaps once).
 *   progress: live JSON {state,phase,percent,elapsed,eta} for the UI progress bar/ETA.           */
int  ont_fw_begin(int allow_foreign);
int  ont_fw_busy(void);
int  ont_fw_chunk(const char *data, unsigned long len);
int  ont_fw_end(void);
int  ont_fw_poll(void);
int  ont_fw_progress(char *out, size_t outlen);
void ont_fw_abort(void);

#endif /* ONT_APMIB_H */
