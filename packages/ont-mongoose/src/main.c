/*
 * main.c - ONT web daemon (mongoose 7.x, embedded model).
 *
 * One long-lived HTTP event loop + JSON API whose handlers call the backend
 * (apmib.h) directly, + static serving of the SPA in WWW_ROOT. No CGI or
 * external web helper. Auth = session cookie (HttpOnly) + CSRF token in a header for
 * mutating requests.
 *
 * Build: see Makefile. `host` -> plain HTTP + mock backend. `mips` -> TLS
 * (mbedTLS) + real backend.
 */
#include "mongoose.h"
#include "apmib.h"
#ifdef WITH_ZRVBOOT
#include "zrvboot_mode.h"
#include "zrvboot_status.h"
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---- compile-time config ---------------------------------------------- */
#ifndef WWW_ROOT
#define WWW_ROOT "./www"
#endif
#ifndef LISTEN_URL
#define LISTEN_URL "http://0.0.0.0:8080"
#endif
#ifndef TLS_CERT_PATH
#define TLS_CERT_PATH "/etc/ont/cert.pem"
#endif
#ifndef TLS_KEY_PATH
#define TLS_KEY_PATH "/etc/ont/key.pem"
#endif

#define SESSION_TTL_MS (30 * 60 * 1000) /* 30 min idle */
#define MAX_SESSIONS   8                /* admin UI; few clients */
#define TOK_LEN        32               /* hex chars (excl NUL) */
#ifndef ONBOARDING_SESSION_FILE
#define ONBOARDING_SESSION_FILE "/var/config/ont_onboarding_session"
#endif

/* Security headers on every static response. CSP is strict: the SPA is fully
 * self-contained (no CDN). */
#define SEC_HEADERS \
  "X-Content-Type-Options: nosniff\r\n" \
  "X-Frame-Options: DENY\r\n" \
  "Referrer-Policy: no-referrer\r\n" \
  "Content-Security-Policy: default-src 'self'; img-src 'self' data:; " \
  "style-src 'self' 'unsafe-inline'; object-src 'none'; base-uri 'none'; " \
  "frame-ancestors 'none'\r\n"

#define JSON_CT "Content-Type: application/json\r\n" SEC_HEADERS

/* ---- session table ---------------------------------------------------- */
struct session {
  char     sid[TOK_LEN + 1];
  char     csrf[TOK_LEN + 1];
  uint64_t expires;
  int      in_use;
  int      is_admin;   /* role: 1 = admin (full access), 0 = limited user */
};
static struct session g_sessions[MAX_SESSIONS];

#if MG_TLS
static struct mg_str g_cert, g_key;
#endif

static volatile int g_stop = 0;
static uint64_t g_delayed_reboot_at = 0;  /* delayed until the triggering response has left the socket */
static void on_signal(int sig) { (void) sig; g_stop = 1; }

static void ev_handler(struct mg_connection *c, int ev, void *ev_data);   /* fwd */
/* Web-server live re-bind (web_set action sets g_web_reconfig; the main loop applies it). */
volatile int g_web_reconfig = 0;                 /* extern'd by apmib_rtl.c web_set */
static struct mg_connection *g_listener = NULL;  /* current HTTP listener (for close-on-reconfig) */
static int g_listener_port = 0;                   /* lets a no-op apply keep the working listener */
static int g_web_override = 0;                    /* argv[1] pins the URL -> ignore cfg/reconfig */
/* Build "scheme://0.0.0.0:port" from the compile-time LISTEN_URL scheme. */
static void web_listen_url(int port, char *buf, size_t n) {
  const char *scheme = (strncmp(LISTEN_URL, "https", 5) == 0) ? "https" : "http";
  snprintf(buf, n, "%s://0.0.0.0:%d", scheme, port);
}
static int web_url_port(const char *url) {
  const char *colon = url ? strrchr(url, ':') : NULL;
  return colon ? atoi(colon + 1) : 0;
}
/* Rebind without sacrificing the working listener: acquire the new port first, then retire the old
 * connection. Backend validation catches normal conflicts; this also closes the remaining race. */
static int web_relisten(struct mg_mgr *mgr) {
  int en = 1, port = 0; ont_web_cfg(&en, &port);
  if (en && port > 0) {
    if (g_listener && g_listener_port == port) return 0;
    char url[48]; web_listen_url(port, url, sizeof url);
    struct mg_connection *next = mg_http_listen(mgr, url, ev_handler, mgr);
    if (next == NULL) {
      MG_ERROR(("web: cannot listen on %s; retaining the current listener", url));
      return -1;
    }
    if (g_listener) g_listener->is_closing = 1;
    g_listener = next;
    g_listener_port = port;
    MG_INFO(("web listening on %s", url));
  } else {
    if (g_listener) g_listener->is_closing = 1;
    g_listener = NULL;
    g_listener_port = 0;
    MG_INFO(("web server disabled (recover via SSH/serial or re-enable)"));
  }
  return 0;
}

/* ---- helpers ---------------------------------------------------------- */
static void gen_token(char *out) {
  unsigned char raw[TOK_LEN / 2];
  static const char hexd[] = "0123456789abcdef";
  mg_random(raw, sizeof(raw));
  for (size_t i = 0; i < sizeof(raw); i++) {
    out[i * 2]     = hexd[(raw[i] >> 4) & 0xF];
    out[i * 2 + 1] = hexd[raw[i] & 0xF];
  }
  out[TOK_LEN] = '\0';
}

static struct session *session_new(void) {
  uint64_t now = mg_millis();
  struct session *slot = NULL;
  for (int i = 0; i < MAX_SESSIONS; i++) {
    if (g_sessions[i].in_use && g_sessions[i].expires < now)
      g_sessions[i].in_use = 0;                 /* reap expired */
    if (!g_sessions[i].in_use && slot == NULL) slot = &g_sessions[i];
  }
  if (slot == NULL) slot = &g_sessions[0];       /* all busy: evict slot 0 */
  memset(slot, 0, sizeof(*slot));
  gen_token(slot->sid);
  gen_token(slot->csrf);
  slot->expires = now + SESSION_TTL_MS;
  slot->in_use = 1;
  return slot;
}

static int token_is_hex(const char token[TOK_LEN + 1]) {
  if (strlen(token) != TOK_LEN) return 0;
  for (int i = 0; i < TOK_LEN; i++)
    if (!((token[i] >= '0' && token[i] <= '9') ||
          (token[i] >= 'a' && token[i] <= 'f'))) return 0;
  return 1;
}

static int onboarding_session_read(char sid[TOK_LEN + 1], char csrf[TOK_LEN + 1]) {
  int fd = open(ONBOARDING_SESSION_FILE, O_RDONLY);
  if (fd < 0) return -1;
  char buf[TOK_LEN * 2 + 3];
  ssize_t n = read(fd, buf, sizeof(buf));
  close(fd);
  if ((n != TOK_LEN * 2 + 1 && n != TOK_LEN * 2 + 2) || buf[TOK_LEN] != '\n' ||
      (n == TOK_LEN * 2 + 2 && buf[TOK_LEN * 2 + 1] != '\n')) return -1;
  memcpy(sid, buf, TOK_LEN); sid[TOK_LEN] = 0;
  memcpy(csrf, buf + TOK_LEN + 1, TOK_LEN); csrf[TOK_LEN] = 0;
  return token_is_hex(sid) && token_is_hex(csrf) ? 0 : -1;
}

/* Preserve only the random browser session needed to carry the first-run
 * verification page across its deliberate reboot. The file is mode 0600 and
 * is removed when onboarding completes or is skipped. */
static int onboarding_session_save(const struct session *s) {
  if (s == NULL || !s->is_admin || !token_is_hex(s->sid) || !token_is_hex(s->csrf)) return -1;
  int fd = open(ONBOARDING_SESSION_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return -1;
  (void) fchmod(fd, 0600);
  char buf[TOK_LEN * 2 + 3];
  int n = snprintf(buf, sizeof(buf), "%s\n%s\n", s->sid, s->csrf);
  int ok = n == TOK_LEN * 2 + 2 && write(fd, buf, (size_t) n) == n;
  if (ok && fsync(fd) != 0) ok = 0;
  if (close(fd) != 0) ok = 0;
  if (!ok) { unlink(ONBOARDING_SESSION_FILE); return -1; }
  int dfd = open("/var/config", O_RDONLY);
  if (dfd >= 0) { fsync(dfd); close(dfd); }
  return 0;
}

static struct session *onboarding_session_restore(const char *cookie_sid, size_t sid_len) {
  if (sid_len != TOK_LEN || !ont_onboarding_pending() || !ont_onboarding_waiting()) return NULL;
  char sid[TOK_LEN + 1], csrf[TOK_LEN + 1];
  if (onboarding_session_read(sid, csrf) != 0 || strncmp(sid, cookie_sid, TOK_LEN) != 0) return NULL;

  uint64_t now = mg_millis();
  struct session *slot = NULL;
  for (int i = 0; i < MAX_SESSIONS; i++) {
    if (g_sessions[i].in_use && g_sessions[i].expires < now) g_sessions[i].in_use = 0;
    if (!g_sessions[i].in_use && slot == NULL) slot = &g_sessions[i];
  }
  if (slot == NULL) slot = &g_sessions[0];
  memset(slot, 0, sizeof(*slot));
  memcpy(slot->sid, sid, sizeof(slot->sid));
  memcpy(slot->csrf, csrf, sizeof(slot->csrf));
  slot->expires = now + SESSION_TTL_MS;
  slot->in_use = 1;
  slot->is_admin = 1;
  ont_vlog("auth: resumed first-run session after reboot");
  return slot;
}

static void onboarding_session_discard(const struct session *s) {
  char sid[TOK_LEN + 1], csrf[TOK_LEN + 1];
  if (s && onboarding_session_read(sid, csrf) == 0 &&
      strncmp(sid, s->sid, TOK_LEN) == 0) unlink(ONBOARDING_SESSION_FILE);
}

/* Parse Cookie header for ONTSID=<sid>; return live session (sliding TTL). */
static struct session *session_from_req(struct mg_http_message *hm) {
  struct mg_str *ck = mg_http_get_header(hm, "Cookie");
  if (ck == NULL) return NULL;
  struct mg_str want = mg_str("ONTSID=");
  for (size_t i = 0; i + want.len <= ck->len; i++) {
    if ((i == 0 || ck->buf[i - 1] == ' ' || ck->buf[i - 1] == ';') &&
        strncmp(&ck->buf[i], want.buf, want.len) == 0) {
      const char *v = &ck->buf[i + want.len];
      size_t vlen = 0;
      while ((i + want.len + vlen) < ck->len &&
             v[vlen] != ';' && v[vlen] != ' ') vlen++;
      if (vlen != TOK_LEN) return NULL;
      uint64_t now = mg_millis();
      for (int s = 0; s < MAX_SESSIONS; s++) {
        if (g_sessions[s].in_use && g_sessions[s].expires >= now &&
            strncmp(g_sessions[s].sid, v, TOK_LEN) == 0) {
          g_sessions[s].expires = now + SESSION_TTL_MS;
          return &g_sessions[s];
        }
      }
      return onboarding_session_restore(v, vlen);
    }
  }
  return NULL;
}

static int csrf_ok(struct mg_http_message *hm, struct session *s) {
  struct mg_str *h = mg_http_get_header(hm, "X-CSRF-Token");
  return (h != NULL && h->len == TOK_LEN &&
          strncmp(h->buf, s->csrf, TOK_LEN) == 0);
}

static int is_method(struct mg_http_message *hm, const char *m) {
  return mg_strcmp(hm->method, mg_str(m)) == 0;
}
static int is_uri(struct mg_http_message *hm, const char *pat) {
  return mg_match(hm->uri, mg_str(pat), NULL);
}
static int mutating(struct mg_http_message *hm) {
  return is_method(hm, "POST") || is_method(hm, "PUT") || is_method(hm, "DELETE");
}

static void reply_err(struct mg_connection *c, int code, const char *msg) {
  mg_http_reply(c, code, JSON_CT, "{%m:%m}\n", MG_ESC("error"), MG_ESC(msg));
}

/* ---- login brute-force throttle (non-blocking) ---------------------------------------------------
 * mongoose is single-threaded, so we can't sleep() to slow an attacker (that stalls every client).
 * Instead keep a tiny per-client-IP failure table: after LT_THRESH consecutive fails the IP is locked
 * for an escalating cooldown and /api/login returns 429 immediately (no password check, no work) until
 * it expires. A success clears the IP. A gap > LT_WINDOW between fails resets the streak. SSH already
 * has dropbear's own per-connection limits; this covers the web login. */
#define LT_MAX     24
#define LT_THRESH  5
#define LT_WINDOW  120
struct lt_ent { uint32_t key; int fails; time_t last; time_t until; };
static struct lt_ent g_lt[LT_MAX];
static uint32_t lt_key(struct mg_connection *c) {           /* FNV-1a of the 16 addr bytes (v4 or v6) */
  uint32_t h = 2166136261u;
  for (int i = 0; i < 16; i++) { h ^= c->rem.addr.ip[i]; h *= 16777619u; }
  return h ? h : 1;                                          /* 0 = empty slot sentinel */
}
static struct lt_ent *lt_find(uint32_t key, int create) {
  struct lt_ent *evict = &g_lt[0];
  for (int i = 0; i < LT_MAX; i++) {
    if (g_lt[i].key == key) return &g_lt[i];
    if (g_lt[i].key == 0) { if (!create) return NULL; g_lt[i].key = key; g_lt[i].fails = 0; g_lt[i].last = 0; g_lt[i].until = 0; return &g_lt[i]; }
    if (g_lt[i].until < evict->until) evict = &g_lt[i];       /* LRU: evict the soonest-to-expire */
  }
  if (!create) return NULL;
  evict->key = key; evict->fails = 0; evict->last = 0; evict->until = 0;
  return evict;
}
static long lt_locked(struct mg_connection *c) {             /* remaining lockout secs (0 = allowed) */
  struct lt_ent *e = lt_find(lt_key(c), 0); time_t now = time(NULL);
  return (e && e->until > now) ? (long) (e->until - now) : 0;
}
static void lt_fail(struct mg_connection *c) {
  time_t now = time(NULL); struct lt_ent *e = lt_find(lt_key(c), 1);
  if (e->until <= now && now - e->last > LT_WINDOW) e->fails = 0;   /* stale streak -> reset */
  e->last = now; e->fails++;
  if (e->fails >= LT_THRESH) {
    int over = e->fails - LT_THRESH;                          /* 0,1,2,... */
    long cd = 30L << (over < 5 ? over : 5);                   /* 30,60,120,240,480,960 -> cap 15min */
    e->until = now + (cd > 900 ? 900 : cd);
  }
}
static void lt_ok(struct mg_connection *c) {                 /* success clears the IP */
  struct lt_ent *e = lt_find(lt_key(c), 0);
  if (e) { e->key = 0; e->fails = 0; e->until = 0; }
}

/* ---- login (custom response: dynamic cookie + JSON body) -------------- */
static void do_login(struct mg_connection *c, struct mg_http_message *hm) {
  long wait = lt_locked(c);
  if (wait > 0) {                                            /* locked out: 429, no password work */
    char hdrs[512];   /* must fit "Retry-After: N\r\n" + JSON_CT (Content-Type + full SEC_HEADERS ~280B) */
    snprintf(hdrs, sizeof hdrs, "Retry-After: %ld\r\n%s", wait, JSON_CT);
    ont_vlog("login: LOCKED OUT (retry in %lds)", wait);
    mg_http_reply(c, 429, hdrs, "{%m:%m,%m:%d}\n",
                  MG_ESC("error"), MG_ESC("too many attempts — locked"), MG_ESC("retry_s"), (int) wait);
    return;
  }
  char *user = mg_json_get_str(hm->body, "$.user");
  char *pass = mg_json_get_str(hm->body, "$.pass");
  int ok = (user && pass) ? ont_auth_check(user, pass) : 0;
  ont_vlog("login: user '%s' -> %s", user ? user : "(none)", ok ? "OK" : "DENIED");
  const char *role = (ok && user) ? ont_auth_role(user) : "user";
  if (!ok) { lt_fail(c); mg_free(user); mg_free(pass); reply_err(c, 401, "invalid credentials"); return; }
  lt_ok(c);
  struct session *s = session_new();
  s->is_admin = (role != NULL && strcmp(role, "admin") == 0);
  const char *secure =
#if MG_TLS
      c->is_tls ? "; Secure" : "";
#else
      "";
#endif
  char *hdrs = mg_mprintf(
      "Set-Cookie: ONTSID=%s; Path=/; HttpOnly; SameSite=Strict%s\r\n%s",
      s->sid, secure, JSON_CT);
  mg_http_reply(c, 200, hdrs, "{%m:true,%m:%m,%m:%m,%m:%s,%m:%s,%m:%s}\n",
                MG_ESC("ok"), MG_ESC("csrf"), MG_ESC(s->csrf), MG_ESC("role"), MG_ESC(role),
                MG_ESC("reboot_pending"), ont_reboot_pending() ? "true" : "false",
                MG_ESC("onboarding_pending"), s->is_admin && ont_onboarding_pending() ? "true" : "false",
                MG_ESC("onboarding_waiting"), s->is_admin && ont_onboarding_waiting() ? "true" : "false");
  mg_free(hdrs);
  /* Pre-warm only the cheap live groups across the login->dashboard transition. OMCI identity is omitted
   * deliberately: a login by itself must not trigger the blocking ME dump that caused the cold CPU burst;
   * the identity card requests it through the normal throttled render queue. Non-blocking: ont_status_json
   * only touches the ramfs demand files + ensure()s opticald and returns from cache (or {"loading":true});
   * the driver reads run in opticald's own process, so the login response is not delayed. The dashboard's
   * ~2.2s heavy-card re-poll then finds the freshly-published live data. Supersedes the old
   * showApp() fire-and-forget prefetch (which bypassed the render throttle). */
  { char warm[4096];
    ont_status_json("optical",   warm, sizeof warm);
    ont_status_json("omci",      warm, sizeof warm); }
  mg_free(user);
  mg_free(pass);
}

/* ---- unauthenticated login-page banner: device wall-clock + U-Boot MAC ---- */
static void do_devinfo(struct mg_connection *c, struct mg_http_message *hm) {
  (void) hm;
  char buf[256];
  if (ont_devinfo_json(buf, sizeof buf) != 0) { reply_err(c, 500, "devinfo"); return; }
  mg_http_reply(c, 200, JSON_CT, "%s\n", buf);
}

/* Narrow pre-auth LOS diagnostics. Cache the assembled response for one second so a
 * broken or hostile LAN client cannot turn request rate into repeated librtk ioctls.
 * The nested DDM object is already opticald-cache-backed by the backend. */
static void do_los_status(struct mg_connection *c, struct mg_http_message *hm) {
  (void) hm;
  static char buf[2048];
  static uint64_t sampled_at = 0;
  uint64_t now = mg_millis();
  if (sampled_at == 0 || now - sampled_at >= 1000) {
    if (ont_los_status_json(buf, sizeof buf) != 0) {
      reply_err(c, 503, "LOS status unavailable");
      return;
    }
    sampled_at = now;
  }
  mg_http_reply(c, 200, "Cache-Control: no-store\r\n" JSON_CT, "%s\n", buf);
}

/* ---- session resume: with a valid ONTSID cookie, return role + the session's csrf so a
 * page refresh can re-establish the in-memory CSRF without forcing a re-login. ---- */
static void do_session(struct mg_connection *c, struct mg_http_message *hm) {
  struct session *s = session_from_req(hm);
  if (s == NULL) { reply_err(c, 401, "not authenticated"); return; }
  mg_http_reply(c, 200, JSON_CT, "{%m:true,%m:%m,%m:%m,%m:%s,%m:%s,%m:%s}\n",
                MG_ESC("ok"), MG_ESC("role"), MG_ESC(s->is_admin ? "admin" : "user"),
                MG_ESC("csrf"), MG_ESC(s->csrf),
                MG_ESC("reboot_pending"), ont_reboot_pending() ? "true" : "false",
                MG_ESC("onboarding_pending"), s->is_admin && ont_onboarding_pending() ? "true" : "false",
                MG_ESC("onboarding_waiting"), s->is_admin && ont_onboarding_waiting() ? "true" : "false");
}

/* Role policy: a limited (non-admin) user may read only the status groups shown
 * on user pages and may run diagnostics, but may not touch the generic config
 * plane or admin actions. Fail closed for every unlisted status/action. */
static int action_user_allowed(const char *action) {
  /* Actions a LIMITED user may perform. Own password (passwd_self, routed to the user realm), reboot,
   * time/NTP, MAC filtering, WAN create/edit/delete/enable, and ACL rules (the backend protects TCP
   * 22/80). Everything else stays admin-only (403): ACL master / SSH / web-server, backup/restore,
   * factory_reset, fw_upgrade, device identity/cloning. Device-info VIEW is via GET status. */
  static const char *ok[] = {
    "passwd_self", "reboot", "ntp_apply", "set_time",
    "macfilter_enable", "macfilter_default", "macfilter_add", "macfilter_delete",
    "wan_add", "wan_edit", "wan_delete", "wan_enable", "wan_disable",
    "acl_add", "acl_delete",
    "set_devmode",             /* operating mode / DEVICE_TYPE (boot-loop-safe via omciWanFlag) */
    NULL };
  for (int i = 0; ok[i] != NULL; i++)
    if (strcmp(action, ok[i]) == 0) return 1;
  return 0;
}

/* Status data follows the same fail-closed policy as actions. Keep this list in
 * sync with role:"user" pages in www/menu: a hidden admin card must not become
 * readable merely by typing its API URL. */
static int status_user_allowed(const char *group) {
  static const char *ok[] = {
    "capabilities", "calibration", "zrvboot", "system", "omci", "optical", "omci_info", "wan",
    "omci_vlan", "pon_stats", "arp", "routes", "fdb", "ifstats",
    "ipv6", "dhcp_leases", "acl", "time", "deviceinfo", "gpon",
    "macfilter", "wan_list", "epon",
#ifdef WITH_ZRVBOOT
    "zrvboot",
#endif
    NULL };
  for (int i = 0; ok[i] != NULL; i++)
    if (strcmp(group, ok[i]) == 0) return 1;
  return 0;
}

/* ---- authenticated API ------------------------------------------------ */
static void handle_api(struct mg_connection *c, struct mg_http_message *hm) {
  struct session *s = session_from_req(hm);
  if (mutating(hm))   /* log state-changing requests (incl. anon/rejected); GET polls stay quiet */
    ont_vlog("req: %s %.*s %.*s", s ? (s->is_admin ? "admin" : "user") : "anon",
             (int) hm->method.len, hm->method.buf, (int) hm->uri.len, hm->uri.buf);
  if (s == NULL) { reply_err(c, 401, "not authenticated"); return; }
  if (mutating(hm) && !csrf_ok(hm, s)) { reply_err(c, 403, "bad csrf token"); return; }

  /* server-side role enforcement (not just menu hiding in the SPA) */
  if (!s->is_admin) {
    int allowed = is_uri(hm, "/api/logout")
               || is_uri(hm, "/api/diag");        /* ping / traceroute */
    if (is_method(hm, "GET")) {
      struct mg_str user_caps[1];
      if (mg_match(hm->uri, mg_str("/api/status/*"), user_caps)) {
        char group[24];
        snprintf(group, sizeof group, "%.*s", (int) user_caps[0].len, user_caps[0].buf);
        allowed = status_user_allowed(group);
      } else {
        allowed = is_uri(hm, "/api/diag_progress");
      }
    }
    if (!allowed && is_uri(hm, "/api/action")) {
      char *a = mg_json_get_str(hm->body, "$.action");
      allowed = (a != NULL && action_user_allowed(a));
      mg_free(a);
    }
    if (!allowed) { reply_err(c, 403, "admin privilege required"); return; }
  }

#ifdef ONT_TELEMETRY_TEST_BUILD
  /* This side-by-side binary runs from /tmp on a live device. Limit its
   * mutation surface to its isolated telemetry file and controls. */
  if (mutating(hm) &&
      !is_uri(hm, "/api/logout") &&
      !is_uri(hm, "/api/telemetry_delivery") &&
      !is_uri(hm, "/api/telemetry_payload") &&
      !is_uri(hm, "/api/action")) {
    reply_err(c, 403, "disabled in telemetry qualification build");
    return;
  }
  if (is_uri(hm, "/api/action") && is_method(hm, "POST")) {
    char *test_action = mg_json_get_str(hm->body, "$.action");
    int allowed = test_action &&
      (!strcmp(test_action, "telemetry_start") ||
       !strcmp(test_action, "telemetry_stop") ||
       !strcmp(test_action, "telemetry_test"));
    mg_free(test_action);
    if (!allowed) {
      reply_err(c, 403, "only telemetry controls are enabled in this build");
      return;
    }
  }
#endif

  if (is_uri(hm, "/api/logout") && is_method(hm, "POST")) {
    onboarding_session_discard(s);
    s->in_use = 0;
    mg_http_reply(c, 200, JSON_CT, "{%m:true}\n", MG_ESC("ok"));
    return;
  }

#ifdef WITH_ZRVBOOT
  if (is_uri(hm, "/api/zrvboot/legacy") && is_method(hm, "POST")) {
    char *ticket;
    int rc;
    if (!s->is_admin) {
      reply_err(c, 403, "admin privilege required");
      return;
    }
    ticket = mg_json_get_str(hm->body, "$.ticket");
    rc = ticket != NULL ? zrvboot_mode_enter(ticket)
                        : ZRVBOOT_MODE_ARGUMENT;
    if (ticket != NULL) {
      memset(ticket, 0, strlen(ticket));
      mg_free(ticket);
    }
    if (rc == ZRVBOOT_MODE_OK) {
      if (ont_factory_reset_prepare() == 0) {
        mg_http_reply(c, 200, JSON_CT,
                      "{%m:true,%m:%m,%m:true,%m:true}\n",
                      MG_ESC("ok"), MG_ESC("mode"), MG_ESC("legacy"),
                      MG_ESC("factory_reset"), MG_ESC("rebooting"));
        g_delayed_reboot_at = mg_millis() + 1500;
      } else {
        int rollback = zrvboot_mode_relock();
        ont_vlog("zrvboot: Legacy reset preparation failed; relock rollback=%s",
                 zrvboot_mode_error_name(rollback));
        reply_err(c, 500, rollback == ZRVBOOT_MODE_OK
                            ? "could not prepare the Legacy factory reset"
                            : "could not prepare the Legacy reset or restore locked mode");
      }
    } else if (rc == ZRVBOOT_MODE_ARGUMENT ||
               rc == ZRVBOOT_MODE_TICKET) {
      reply_err(c, 400, zrvboot_mode_error_name(rc));
    } else if (rc == ZRVBOOT_MODE_UNSUPPORTED) {
      reply_err(c, 409, zrvboot_mode_error_name(rc));
    } else {
      reply_err(c, 500, zrvboot_mode_error_name(rc));
    }
    return;
  }

  if (is_uri(hm, "/api/zrvboot/relock") && is_method(hm, "POST")) {
    int rc;
    if (!s->is_admin) {
      reply_err(c, 403, "admin privilege required");
      return;
    }
    rc = zrvboot_mode_relock();
    if (rc == ZRVBOOT_MODE_OK) {
      mg_http_reply(c, 200, JSON_CT,
                    "{%m:true,%m:%m,%m:true}\n",
                    MG_ESC("ok"), MG_ESC("mode"), MG_ESC("locked"),
                    MG_ESC("rebooting"));
      g_delayed_reboot_at = mg_millis() + 1500;
    } else if (rc == ZRVBOOT_MODE_UNSUPPORTED ||
               rc == ZRVBOOT_MODE_NO_SIGNED_BANK) {
      reply_err(c, 409, zrvboot_mode_error_name(rc));
    } else {
      reply_err(c, 500, zrvboot_mode_error_name(rc));
    }
    return;
  }
#endif

  /* GET /api/backup -> download the live config as XML (boa config.xml format) */
  if (is_uri(hm, "/api/backup") && is_method(hm, "GET")) {
    if (!s->is_admin) { reply_err(c, 403, "admin privilege required"); return; }
    if (ont_config_backup_file("/tmp/ont-backup.xml") == 0) {
      struct mg_http_serve_opts o;
      memset(&o, 0, sizeof o);
      o.mime_types = "xml=application/xml";
      o.extra_headers = "Content-Disposition: attachment; filename=\"config.xml\"\r\n" SEC_HEADERS;
      mg_http_serve_file(c, hm, "/tmp/ont-backup.xml", &o);
    } else reply_err(c, 500, "backup failed");
    return;
  }
  /* POST /api/restore -> validate + persist, acknowledge, then reboot after the reply can flush.
   * Rebooting inside ont_config_restore killed this connection first, so a successful restore looked
   * like a network failure in the browser even though the new config had already been committed. */
  if (is_uri(hm, "/api/restore") && is_method(hm, "POST")) {
    if (ont_zrvboot_legacy_active()) {
      reply_err(c, 403, "configuration restore is unavailable in Legacy mode");
      return;
    }
    int rc = ont_config_restore(hm->body.buf, hm->body.len);
    ont_vlog("restore: config (%lu bytes) -> %s", (unsigned long) hm->body.len,
             rc == 0 ? "OK (reboot queued)" : "FAILED");
    if (rc == 0) {
      mg_http_reply(c, 200, JSON_CT, "{%m:true}\n", MG_ESC("ok"));
      g_delayed_reboot_at = mg_millis() + 1500;
    } else reply_err(c, 500, "restore failed");
    return;
  }

  /* GET /api/status/{group} */
  struct mg_str caps[1];
  if (is_method(hm, "GET") &&
      mg_match(hm->uri, mg_str("/api/status/*"), caps)) {
    /* WAN-list can carry up to 16 fully editable ATM_VC rows. Static storage keeps
     * that worst-case JSON off the small MIPS stack; the event loop is single-threaded. */
    char g[32]; static char out[16384];
    snprintf(g, sizeof(g), "%.*s", (int) caps[0].len, caps[0].buf);
    int rc;
#ifdef WITH_ZRVBOOT
    rc = strcmp(g, "zrvboot") == 0
      ? zrvboot_status_json(out, sizeof(out))
      : ont_status_json(g, out, sizeof(out));
#else
    rc = ont_status_json(g, out, sizeof(out));
#endif
    if (rc == 0)
      mg_http_reply(c, 200, JSON_CT, "%s\n", out);
    else
      reply_err(c, 501, "status group unavailable in this OpenWrt backend");
    return;
  }

  /* GET /api/cfg?key=... */
  if (is_uri(hm, "/api/cfg") && is_method(hm, "GET")) {
    char key[64], val[256];
    if (mg_http_get_var(&hm->query, "key", key, sizeof(key)) <= 0) {
      reply_err(c, 400, "missing key"); return;
    }
    if (ont_cfg_get(key, val, sizeof(val)) != 0) { reply_err(c, 404, "no such key"); return; }
    mg_http_reply(c, 200, JSON_CT, "{%m:%m,%m:%m}\n",
                  MG_ESC("key"), MG_ESC(key), MG_ESC("val"), MG_ESC(val));
    return;
  }

  /* POST /api/cfg  {"key":..,"val":..}  -> stage */
  if (is_uri(hm, "/api/cfg") && is_method(hm, "POST")) {
    char *key = mg_json_get_str(hm->body, "$.key");
    char *val = mg_json_get_str(hm->body, "$.val");
    int rc = (key && val) ? ont_cfg_set(key, val) : -1;
    ont_vlog("cfg: set %s -> %s", key ? key : "(null)",
             rc == 0 ? "OK" : "FAIL");
    mg_free(key); mg_free(val);
    if (rc == 0) mg_http_reply(c, 200, JSON_CT, "{%m:true}\n", MG_ESC("ok"));
    else if (rc == ONT_ELEGACY)
      reply_err(c, 403, "device identity changes are unavailable in Legacy mode");
    else reply_err(c, 400, "set failed");
    return;
  }

  /* One atomic persistent write for the complete telemetry delivery target.
   * Keeping this separate from the payload map avoids 23 JFFS2 rewrites when a
   * broker, credentials, and topic layout are edited together. */
  if (is_uri(hm, "/api/telemetry_delivery") && is_method(hm, "POST")) {
    struct ont_telemetry_cfg cfg;
    ont_telemetry_config(&cfg);
    int ok = 1;
    #define TLM_JSON_STR(NAME, DST) do { \
      char *v_ = mg_json_get_str(hm->body, "$." NAME); \
      if (!v_) ok = 0; else snprintf((DST), sizeof(DST), "%s", v_); \
      mg_free(v_); \
    } while (0)
    #define TLM_JSON_INT(NAME, DST) do { \
      char *v_ = mg_json_get_str(hm->body, "$." NAME); \
      if (!v_) ok = 0; else (DST) = atoi(v_); \
      mg_free(v_); \
    } while (0)
    TLM_JSON_STR("transport", cfg.transport);
    TLM_JSON_STR("host", cfg.host);
    TLM_JSON_INT("port", cfg.port);
    TLM_JSON_STR("path", cfg.path);
    TLM_JSON_STR("station_id", cfg.station_id);
    TLM_JSON_INT("poll", cfg.poll);
    TLM_JSON_INT("heartbeat", cfg.heartbeat);
    TLM_JSON_STR("mqtt_host", cfg.mqtt_host);
    TLM_JSON_INT("mqtt_port", cfg.mqtt_port);
    TLM_JSON_STR("mqtt_client", cfg.mqtt_client);
    TLM_JSON_STR("mqtt_user", cfg.mqtt_user);
    TLM_JSON_STR("mqtt_pass", cfg.mqtt_pass);
    TLM_JSON_INT("mqtt_qos", cfg.mqtt_qos);
    TLM_JSON_INT("mqtt_keepalive", cfg.mqtt_keepalive);
    TLM_JSON_INT("mqtt_retain", cfg.mqtt_retain);
    { char mode[12] = {0}; TLM_JSON_STR("topic_mode", mode);
      cfg.topic_mode_single = !strcmp(mode, "single"); }
    TLM_JSON_STR("stream_map", cfg.stream_map);
    TLM_JSON_STR("topic_single", cfg.topic_single);
    TLM_JSON_STR("topic_snapshot", cfg.topic[ONT_TLM_STREAM_SNAPSHOT]);
    TLM_JSON_STR("topic_alarm_state", cfg.topic[ONT_TLM_STREAM_ALARM_STATE]);
    TLM_JSON_STR("topic_alarm_event", cfg.topic[ONT_TLM_STREAM_ALARM_EVENT]);
    TLM_JSON_STR("topic_availability", cfg.topic[ONT_TLM_STREAM_AVAILABILITY]);
    TLM_JSON_STR("topic_inventory", cfg.topic[ONT_TLM_STREAM_INVENTORY]);
    #undef TLM_JSON_INT
    #undef TLM_JSON_STR
    int rc = ok ? ont_telemetry_delivery_set(&cfg) : -1;
    if (rc == 0) mg_http_reply(c, 200, JSON_CT, "{%m:true}\n", MG_ESC("ok"));
    else reply_err(c, 400, "invalid telemetry delivery configuration");
    return;
  }

  /* One atomic persistent write for the telemetry payload map + group names. */
  if (is_uri(hm, "/api/telemetry_payload") && is_method(hm, "POST")) {
    char *map = mg_json_get_str(hm->body, "$.fieldmap");
    char *g1 = mg_json_get_str(hm->body, "$.group1");
    char *g2 = mg_json_get_str(hm->body, "$.group2");
    char *g3 = mg_json_get_str(hm->body, "$.group3");
    int rc = (map && g1 && g2 && g3) ? ont_telemetry_payload_set(map, g1, g2, g3) : -1;
    mg_free(map); mg_free(g1); mg_free(g2); mg_free(g3);
    if (rc == 0) mg_http_reply(c, 200, JSON_CT, "{%m:true}\n", MG_ESC("ok"));
    else reply_err(c, 400, "invalid telemetry payload configuration");
    return;
  }

  /* POST /api/commit -> flush to flash */
  if (is_uri(hm, "/api/commit") && is_method(hm, "POST")) {
    int rc = ont_cfg_commit();
    ont_vlog("commit: staged config -> %s", rc == 0 ? "OK (persisted)" : "FAILED");
    if (rc == 0) mg_http_reply(c, 200, JSON_CT, "{%m:true}\n", MG_ESC("ok"));
    else reply_err(c, 500, "commit failed");
    return;
  }

  /* POST /api/diag  {"tool":"ping|ping6|traceroute|traceroute6","target":"host"} -> START (async).
   * Returns immediately; the SPA polls GET /api/diag_progress. Never blocks the event loop. */
  if (is_uri(hm, "/api/diag") && is_method(hm, "POST")) {
    char *tool = mg_json_get_str(hm->body, "$.tool");
    char *target = mg_json_get_str(hm->body, "$.target");
    int rc = (tool && target) ? ont_diag_start(tool, target) : -1;
    ont_vlog("diag: start %s %s -> %s", tool ? tool : "(null)", target ? target : "(null)",
             rc == 0 ? "OK" : "FAIL");
    mg_free(tool);
    mg_free(target);
    if (rc == 0) mg_http_reply(c, 200, JSON_CT, "{%m:true}\n", MG_ESC("started"));
    else if (rc == ONT_EBUSY) reply_err(c, 503, "a diagnostic is already running");
    else reply_err(c, 400, "invalid tool/target");
    return;
  }
  /* GET /api/diag_progress -> {"running":bool,"output":"..."} (non-blocking file read + reap) */
  if (is_uri(hm, "/api/diag_progress") && is_method(hm, "GET")) {
    static char dout[8192]; int running = 0;
    ont_diag_poll(dout, sizeof(dout), &running);
    mg_http_reply(c, 200, JSON_CT, "{%m:%s,%m:%m}\n",
                  MG_ESC("running"), running ? "true" : "false",
                  MG_ESC("output"), MG_ESC(dout[0] ? dout : ""));
    return;
  }

  /* POST /api/action  {"action":..,"args":{...}} */
  if (is_uri(hm, "/api/action") && is_method(hm, "POST")) {
    char *action = mg_json_get_str(hm->body, "$.action");
    /* passwd_self = "change MY OWN login password" (boa user-password.asp): resolve to the caller's
     * realm from the session role so an admin's self-change hits the admin account, a user's the user
     * account — instead of always writing the user account. The explicit passwd_admin/passwd_user
     * actions (admin-only, on the Accounts page) still target a specific account. */
    const char *eff = action;
    if (action && strcmp(action, "passwd_self") == 0) eff = s->is_admin ? "passwd_admin" : "passwd_user";
    ont_set_caller_admin(s->is_admin);   /* defense-in-depth for privileged backend actions */
    int onboarding_apply = eff && strcmp(eff, "onboarding_apply") == 0;
    int resume_prepared = 0;
    if (onboarding_apply) {
      resume_prepared = onboarding_session_save(s) == 0;
    }
    int rc = eff && (!onboarding_apply || resume_prepared) ? ont_action(eff, hm->body.buf) : -1;
    /* Do not inspect pon_mode through Mongoose's numeric getter: that path
     * parses via double and faults on the no-FPU RTL9602C. The backend creates the durable
     * wait marker only after a GPON onboarding transaction has committed. */
    int onboarding_gpon = onboarding_apply && rc == 0 && ont_onboarding_waiting();
    if (resume_prepared && ((rc != 0 && rc != ONT_DEFERRED) || (rc == 0 && !onboarding_gpon)))
      unlink(ONBOARDING_SESSION_FILE);
    char a[32];
    snprintf(a, sizeof(a), "%s", action ? action : "");
    ont_vlog("action: %s -> %s", a[0] ? a : "(none)",
             rc == 0 ? "OK" : rc == ONT_DEFERRED ? "deferred (async — reply follows)"
                            : rc == ONT_EBUSY ? "busy (503)"
                            : rc == ONT_EPERM ? "denied (403)"
                            : rc == ONT_ECONFLICT ? "conflict (409)"
                            : rc == ONT_EPROFILE ? "profile/protocol conflict (409)"
                            : rc == ONT_ELEGACY ? "denied by Legacy mode (403)"
                            : rc == ONT_EINVAL ? "invalid (400)" : "FAIL");
    mg_free(action);
    if (rc == ONT_DEFERRED) { ont_async_bind(c->id); return; }   /* reply sent later by async_reap loop */
    if (rc == 0) {
      mg_http_reply(c, 200, JSON_CT, "{%m:true,%m:%m,%m:%s}\n",
                    MG_ESC("ok"), MG_ESC("action"), MG_ESC(a),
                    MG_ESC("reboot_pending"), ont_reboot_pending() ? "true" : "false");
#ifdef ONT_ONBOARDING_REBOOT
      /* Qualification build: schedule from the event-loop process after the
       * complete HTTP response has had time to leave the socket. A detached
       * raw reboot worker was able to tear down fetch() before its reply and
       * was not reliable on this kernel. Keep retry reprovisioning equivalent. */
      if (onboarding_gpon ||
          (!strcmp(a, "omci_reprovision") && ont_onboarding_pending()))
        g_delayed_reboot_at = mg_millis() + 2500;
#endif
#ifdef WITH_ZRVBOOT
      if (!strcmp(a, "zrvboot_recovery"))
        g_delayed_reboot_at = mg_millis() + 1500;
#endif
    }
    else if (rc == ONT_EBUSY) reply_err(c, 503, "config plane busy — retry in a moment");
    else if (rc == ONT_EPERM)
      reply_err(c, 403, !strcmp(a, "zrvboot_recovery")
          ? "administrator session required for ZRVBoot recovery"
          : "protected management port requires administrator");
    else if (rc == ONT_ELEGACY)
      reply_err(c, 403, !strcmp(a, "zrvboot_recovery")
          ? "manual ZRVBoot recovery is unavailable in Legacy mode"
          : "identity and cloning changes are unavailable in Legacy mode");
    else if (rc == ONT_EPROFILE)
      reply_err(c, 409, "selected ISP profile requires GPON; refresh setup if the PON protocol changed");
    else if (rc == ONT_ECONFLICT) {
      if (!strcmp(a, "zrvboot_recovery"))
        reply_err(c, 409, "installed ZRVBoot does not support manual recovery entry");
      else if (!strcmp(a, "ssh_set") || !strcmp(a, "web_set") || !strcmp(a, "onboarding_apply"))
        reply_err(c, 409, "requested management port is already in use");
      else if (!strcmp(a, "pon_mode_set"))
        reply_err(c, 409, "AS6400 pins the PON protocol to GPON; clear the ISP profile first");
      else if (!strcmp(a, "portfw_add") || !strcmp(a, "portfw_update"))
        reply_err(c, 409, "port range overlaps an existing forwarding rule for this protocol");
      else
        reply_err(c, 409, "AS6400 pins Device Mode to Hybrid; clear the ISP profile first");
    }
    else if (rc == ONT_EINVAL) reply_err(c, 400, "invalid action parameters");
    else reply_err(c, 501, "action failed or not implemented");
    return;
  }

  reply_err(c, 404, "no such endpoint");
}

/* ---- top-level event handler ------------------------------------------ */
/* ---- streamed firmware upload --------------------------------------------
 * This mongoose build has no per-chunk HTTP event, and the box can't buffer a
 * multi-MB image in ~1 MB RAM, so we drain the connection recv buffer manually
 * (MG_EV_HTTP_HDRS to authorize + start, MG_EV_READ to stream to flash). One
 * upload at a time (single admin). ont_fw_end runs the FULL configd-equivalent flash:
 * fwu_starter.sh on the inactive bank + the rtk_env sw_commit BOOT-FLIP (see apmib_rtl.c) —
 * this path really writes flash and really changes the boot bank. */
static struct mg_connection *g_fw_conn = NULL;
static long g_fw_remaining = 0;   /* body bytes still expected */
static char g_fw_state = 0;       /* 'F' receiving upload, 'E' write error, 0 idle */
/* Hard upload ceiling: a real image tar is ~3.9 MB (rootfs bank 2.52 MB + uImage + scripts) and it
 * streams into unswappable ramfs /tmp on a ~20 MB box — without a cap, a bogus Content-Length
 * could OOM the device before the flasher's own md5/version checks ever run. */
#define FW_UPLOAD_MAX (6L << 20)

#if !defined(ONT_TELEMETRY_TEST_BUILD) && !defined(ONT_OPENWRT_PORT)
static long fw_content_length(struct mg_http_message *hm) {
  struct mg_str *h = mg_http_get_header(hm, "Content-Length");
  if (h == NULL || h->len == 0 || h->len >= 24) return -1;
  char b[24]; size_t n = h->len;
  memcpy(b, h->buf, n); b[n] = 0;
  for (size_t i = 0; i < n; i++) if (b[i] < '0' || b[i] > '9') return -1;
  errno = 0;
  char *end = NULL;
  long value = strtol(b, &end, 10);
  return errno == 0 && end == b + n ? value : -1;
}

static void fw_reject(struct mg_connection *c, int code, const char *message) {
  reply_err(c, code, message);
  mg_iobuf_del(&c->recv, 0, c->recv.len);
  c->is_draining = 1;
}
#endif

/* write/discard the body bytes currently in recv, free them, finish when done */
static void fw_drain(struct mg_connection *c) {
  if (c->recv.len > 0) {
    size_t buffered = c->recv.len;
    size_t body = buffered;
    if (g_fw_remaining >= 0 && body > (size_t) g_fw_remaining)
      body = (size_t) g_fw_remaining;
    if (g_fw_state == 'F' && body > 0 &&
        ont_fw_chunk((char *) c->recv.buf, body) != 0) {
      ont_fw_abort();
      g_fw_state = 'E';
      g_fw_remaining = 0;
    } else {
      g_fw_remaining -= (long) body;
    }
    /* Never append bytes beyond the declared body. This connection is closed
     * after the reply, so any pipelined bytes can be discarded with the body. */
    mg_iobuf_del(&c->recv, 0, buffered);
  }
  if (g_fw_remaining == 0) {                          /* whole body received */
    if (g_fw_state == 'F') {
      /* Upload complete -> hand the flash to a detached child (boa->configd style) and reply
       * RIGHT AWAY. The child never blocks the web loop; the UI then polls GET /api/fw_progress
       * for the live bar/ETA and, on completion, asks the user to restart now or later. */
      if (ont_fw_end() == 0) mg_http_reply(c, 200, JSON_CT, "{%m:true,%m:true}\n", MG_ESC("ok"), MG_ESC("flashing"));
      else                   reply_err(c, 500, "could not start firmware flash");
    } else reply_err(c, 500, "firmware upload could not be staged");
    g_fw_conn = NULL; g_fw_remaining = 0; g_fw_state = 0;
    /* This request bypassed Mongoose's normal MG_EV_HTTP_MSG lifecycle and we manually consumed
     * its body. Do not let the browser reuse that parser/socket for the first progress GET: on the
     * device it could remain queued forever after the multi-megabyte upload. Drain the reply and
     * close cleanly so progress polling starts on a fresh connection. */
    c->is_draining = 1;
  }
}

/* Reap the detached flasher from the main loop so it never lingers as a zombie even if the
 * client stops polling /api/fw_progress. Idempotent + cheap (returns immediately when idle). */
static void fw_reap(void) { ont_fw_poll(); }

static void ev_handler(struct mg_connection *c, int ev, void *ev_data) {
  if (ev == MG_EV_ACCEPT) {
#ifdef ONT_OPENWRT_PORT
    unsigned accepted = 0;
    for (struct mg_connection *peer = c->mgr->conns; peer; peer = peer->next)
      if (peer->is_accepted && !peer->is_closing) accepted++;
    if (accepted > 12) { c->is_closing = 1; return; }
#endif
#if MG_TLS
    if (c->is_tls) {
      struct mg_tls_opts opts;
      memset(&opts, 0, sizeof(opts));
      opts.cert = g_cert;
      opts.key  = g_key;
      mg_tls_init(c, &opts);
    }
#endif
  } else if (ev == MG_EV_HTTP_HDRS) {
    struct mg_http_message *hm = (struct mg_http_message *) ev_data;
#ifdef ONT_OPENWRT_PORT
    /* No large uploads are supported in this qualification image. Bound
     * pre-auth memory before waiting for any request body. */
    if (mg_http_get_header(hm, "Transfer-Encoding") != NULL || hm->body.len > 8192) {
      reply_err(c, 413, "request body exceeds the qualification port limit");
      mg_iobuf_del(&c->recv, 0, c->recv.len);
      c->is_draining = 1;
      return;
    }
#endif
    if (is_uri(hm, "/api/fw_upgrade") && is_method(hm, "POST")) {
#if defined(ONT_TELEMETRY_TEST_BUILD) || defined(ONT_OPENWRT_PORT)
      reply_err(c, 501, "firmware writes are disabled in this OpenWrt qualification port");
      mg_iobuf_del(&c->recv, 0, c->recv.len);
      c->is_draining = 1;
      return;
#else
      struct session *s = session_from_req(hm);
      long clen = fw_content_length(hm);
      if (s == NULL || !s->is_admin || !csrf_ok(hm, s)) {
        fw_reject(c, 403, "administrator session and CSRF token required");
        return;
      }
      if (clen <= 0 || clen > FW_UPLOAD_MAX) {   /* refuse BEFORE staging anything in ramfs */
        fw_reject(c, 413, "firmware image size missing or too large");
        return;
      }
      if (g_fw_conn != NULL || ont_fw_busy()) {
        fw_reject(c, 409, "another firmware upgrade is already active");
        return;
      }
      struct mg_str *foreign = mg_http_get_header(hm, "X-ZRV1-Allow-Foreign");
      int requested_foreign = foreign != NULL && foreign->len == 1 && foreign->buf[0] == '1';
      if (requested_foreign && !ont_zrvboot_legacy_active()) {
        fw_reject(c, 403, "foreign firmware is blocked while ZRVBoot is locked");
        return;
      }
      int rc = ont_fw_begin(requested_foreign);
      if (rc != 0) {
        fw_reject(c, rc == ONT_EBUSY ? 409 : 500,
                  rc == ONT_EBUSY ? "another firmware upgrade is already active"
                                  : "could not prepare firmware upload");
        return;
      }
      g_fw_state = 'F';
      g_fw_conn = c;
      g_fw_remaining = clen;
      size_t headlen = (size_t) (hm->body.buf - (char *) c->recv.buf);   /* drop request head */
      if (headlen <= c->recv.len) mg_iobuf_del(&c->recv, 0, headlen);
      fw_drain(c);                                                       /* body bytes that arrived with headers */
#endif
    }
  } else if (ev == MG_EV_READ) {
    if (c == g_fw_conn) fw_drain(c);
  } else if (ev == MG_EV_CLOSE) {
    /* Disconnect only matters mid-upload (abort the partial). Once the flash has been handed to
     * the detached child, g_fw_conn is already NULL (we replied), so the flash keeps running. */
    if (c == g_fw_conn) { ont_fw_abort(); g_fw_conn = NULL; g_fw_remaining = 0; g_fw_state = 0; }
  } else if (ev == MG_EV_HTTP_MSG) {
    struct mg_http_message *hm = (struct mg_http_message *) ev_data;
    if (is_uri(hm, "/api/fw_upgrade")) return;   /* handled by the streaming drainer above */
    if (is_uri(hm, "/api/fw_progress") && is_method(hm, "GET")) {   /* live flash progress for the UI */
      struct session *s = session_from_req(hm);
      if (s == NULL || !s->is_admin) { reply_err(c, 403, "admin session required"); return; }
      char pj[256]; ont_fw_progress(pj, sizeof pj);
      mg_http_reply(c, 200, JSON_CT, "%s\n", pj);
      return;
    }
    if (is_uri(hm, "/api/login") && is_method(hm, "POST")) {
      do_login(c, hm);
    } else if (is_uri(hm, "/api/devinfo") && is_method(hm, "GET")) {
      do_devinfo(c, hm);   /* unauthenticated: shown on the login page */
    } else if (is_uri(hm, "/api/los-status") && is_method(hm, "GET")) {
      do_los_status(c, hm);  /* unauthenticated, deliberately narrow diagnostics */
    } else if (is_uri(hm, "/api/synctime") && is_method(hm, "POST")) {
      /* PRE-AUTH browser clock sync. No RTC -> the box boots at 1970 and the dynamic admin
       * password can't be computed until the date is right, so this must work before login.
       * ont_set_epoch bounds the value to [2024..2035] and only sets the clock. */
      /* epoch is sent as a STRING: the device is FP-free (no FPU), and mg_json_get_long/num parse
       * numbers via `double` -> SIGILL on this core. Extract the string + atol() = pure integer. */
      char *es = mg_json_get_str(hm->body, "$.epoch");
      long ep = es ? atol(es) : 0;
      free(es);
      if (ep > 0 && ont_set_epoch(ep) == 0) mg_http_reply(c, 200, JSON_CT, "{%m:true}\n", MG_ESC("ok"));
      else reply_err(c, 400, "bad or out-of-range epoch");
    } else if (is_uri(hm, "/api/session") && is_method(hm, "GET")) {
      do_session(c, hm);   /* resume from the ONTSID cookie (survives refresh) */
    } else if (is_uri(hm, "/api/#")) {
      handle_api(c, hm);
    } else {
      struct mg_http_serve_opts opts;
      memset(&opts, 0, sizeof(opts));
      opts.root_dir      = WWW_ROOT;
      opts.extra_headers = SEC_HEADERS;
      opts.page404       = WWW_ROOT "/index.html"; /* SPA history fallback */
      mg_http_serve_dir(c, hm, &opts);
    }
  }
}

/* ---- telemetry pusher (replaces the standalone pon_telemetry binary):
 * a 1 s timer builds payloads from cached measurements plus one cheap raw GPON O-state read. Each
 * POST runs in one short-lived child, so the Mongoose event loop never blocks on networking. The
 * RTL kernel occasionally rejects a newly allocated TCP source port with ECONNREFUSED before the
 * request leaves the ONT; the child retries that specific failure with a fresh socket. ---- */
#define TLM_BODY_SIZE 6144
static char g_tlm_body[TLM_BODY_SIZE];
static pid_t g_tlm_pid = 0;
static int g_tlm_busy = 0;
static time_t g_tlm_start = 0;
static time_t g_tlm_last_send = 0;
static char g_tlm_last_payload[TLM_BODY_SIZE];   /* stable body with ts=0, used for heartbeat suppression */
static char g_tlm_pending_payload[TLM_BODY_SIZE];
static char g_tlm_optical[1536], g_tlm_system[1536], g_tlm_pon[1536], g_tlm_diag[6144];
static struct mg_connection *g_mqtt_conn;
static struct ont_telemetry_cfg g_mqtt_cfg;
static int g_mqtt_open, g_mqtt_retry_delay = 2, g_mqtt_inventory_pending;
static time_t g_mqtt_retry_at, g_mqtt_last_ping, g_mqtt_last_rx, g_mqtt_inventory_last;
static char g_mqtt_signature[2048];
static char g_mqtt_aux[3072], g_mqtt_device[2048];
static int g_mqtt_alarm_last[7] = {-1, -1, -1, -1, -1, -1, -1};
static long g_mqtt_alarm_sample;
#define TLM_DEADLINE 8

enum tlm_result_kind {
  TLM_RESULT_OK = 0, TLM_RESULT_BAD_TARGET, TLM_RESULT_SOCKET, TLM_RESULT_CONNECT,
  TLM_RESULT_SEND, TLM_RESULT_RECV, TLM_RESULT_HTTP, TLM_RESULT_TIMEOUT,
  TLM_RESULT_FORK
};
struct tlm_job {
  int port;
  char host[64], path[96];
};
struct tlm_result {
  int kind, detail;
};

/* Record the last push outcome + time so the telemetry status card can show whether the configured
 * collector is actually reachable. Only one delivery child exists, so these writes cannot race. */
static void tlm_record(const char *res) {
  FILE *f = fopen(ONT_TLM_STATUS_FILE, "w");
  if (f) { fprintf(f, "%ld %s\n", (long) time(NULL), res); fclose(f); }
}

static void tlm_record_result(const struct tlm_result *r) {
  char text[20];
  switch (r->kind) {
    case TLM_RESULT_OK:         snprintf(text, sizeof text, "ok"); break;
    case TLM_RESULT_BAD_TARGET: snprintf(text, sizeof text, "bad_target"); break;
    case TLM_RESULT_SOCKET:     snprintf(text, sizeof text, "socket_%d", r->detail); break;
    case TLM_RESULT_CONNECT:    snprintf(text, sizeof text, "connect_%d", r->detail); break;
    case TLM_RESULT_SEND:       snprintf(text, sizeof text, "send_%d", r->detail); break;
    case TLM_RESULT_RECV:       snprintf(text, sizeof text, "recv_%d", r->detail); break;
    case TLM_RESULT_HTTP:       snprintf(text, sizeof text, "http_%d", r->detail); break;
    case TLM_RESULT_TIMEOUT:    snprintf(text, sizeof text, "timeout"); break;
    default:                    snprintf(text, sizeof text, "fork_%d", r->detail); break;
  }
  tlm_record(text);
}

static int tlm_write_all(int fd, const char *data, size_t len) {
  while (len > 0) {
    ssize_t n = send(fd, data, len, 0);
    if (n > 0) { data += n; len -= (size_t) n; }
    else if (n < 0 && errno == EINTR) continue;
    else return -1;
  }
  return 0;
}

/* One blocking request, used only by the delivery child. SO_*TIMEO plus alarm() ensure a silent
 * collector cannot retain RAM or a socket. ECONNREFUSED is retried because this exact RTL kernel
 * intermittently rejects an ephemeral source port locally; four fresh sockets delivered 20/20 in
 * the inherited-web-socket stress probe, with the worst request succeeding on attempt three. */
static void tlm_http_post_once(const struct tlm_job *job, struct tlm_result *result) {
  struct sockaddr_in peer;
  memset(&peer, 0, sizeof peer);
  peer.sin_family = AF_INET;
  peer.sin_port = htons((unsigned short) job->port);
  if (inet_aton(job->host, &peer.sin_addr) == 0) { result->kind = TLM_RESULT_BAD_TARGET; return; }

  int fd = -1, connect_errno = 0;
  for (int attempt = 0; attempt < 4; attempt++) {
    fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) { result->kind = TLM_RESULT_SOCKET; result->detail = errno; return; }
    struct timeval tv = {TLM_DEADLINE, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    if (connect(fd, (struct sockaddr *) &peer, sizeof peer) == 0) break;
    connect_errno = errno;
    close(fd); fd = -1;
    if (connect_errno != ECONNREFUSED) break;
  }
  if (fd < 0) {
    result->kind = TLM_RESULT_CONNECT; result->detail = connect_errno; return;
  }

  char header[320];
  int hlen = snprintf(header, sizeof header,
                      "POST %s HTTP/1.0\r\nHost: %s\r\nContent-Type: application/json\r\n"
                      "Content-Length: %u\r\nConnection: close\r\n\r\n",
                      job->path[0] ? job->path : "/", job->host, (unsigned) strlen(g_tlm_body));
  if (hlen <= 0 || (size_t) hlen >= sizeof header ||
      tlm_write_all(fd, header, (size_t) hlen) != 0 ||
      tlm_write_all(fd, g_tlm_body, strlen(g_tlm_body)) != 0) {
    result->kind = TLM_RESULT_SEND; result->detail = errno; close(fd); return;
  }

  char reply[96]; size_t used = 0;
  while (used + 1 < sizeof reply && memchr(reply, '\n', used) == NULL) {
    ssize_t n = recv(fd, reply + used, sizeof reply - used - 1, 0);
    if (n > 0) used += (size_t) n;
    else if (n < 0 && errno == EINTR) continue;
    else break;
  }
  close(fd); reply[used] = 0;
  int status = strncmp(reply, "HTTP/", 5) == 0 && strchr(reply, ' ') ? atoi(strchr(reply, ' ') + 1) : 0;
  if (status >= 200 && status < 300) result->kind = TLM_RESULT_OK;
  else if (status > 0) { result->kind = TLM_RESULT_HTTP; result->detail = status; }
  else { result->kind = TLM_RESULT_RECV; result->detail = errno; }
}

static int tlm_submit(const struct ont_telemetry_cfg *cfg) {
  struct tlm_job job;
  memset(&job, 0, sizeof job);
  job.port = cfg->port;
  snprintf(job.host, sizeof job.host, "%s", cfg->host);
  snprintf(job.path, sizeof job.path, "%s", cfg->path);
  pid_t pid = fork();
  if (pid < 0) {
    struct tlm_result result = {TLM_RESULT_FORK, errno};
    tlm_record_result(&result);
    return -1;
  }
  if (pid == 0) {
    signal(SIGINT, SIG_DFL); signal(SIGTERM, SIG_DFL); signal(SIGALRM, SIG_DFL);
    alarm(TLM_DEADLINE + 1);
    /* Do not retain the web listener or client connections while posting. The daemon uses only a
     * small descriptor set (listener + at most eight sessions), and newly opened result files start
     * after this sweep. */
    for (int fd = 3; fd < 128; fd++) close(fd);
    struct tlm_result result = {TLM_RESULT_RECV, 0};
    tlm_http_post_once(&job, &result);
    tlm_record_result(&result);
    alarm(0);
    _exit(result.kind == TLM_RESULT_OK ? 0 : 1);
  }
  g_tlm_pid = pid; g_tlm_busy = 1; g_tlm_start = time(NULL);
  return 0;
}

static void tlm_poll_result(void) {
  if (!g_tlm_busy || g_tlm_pid <= 0) return;
  int status = 0, forced_timeout = 0;
  pid_t done = waitpid(g_tlm_pid, &status, WNOHANG);
  if (done == 0 && time(NULL) - g_tlm_start > TLM_DEADLINE + 2) {
    kill(g_tlm_pid, SIGKILL);
    while (waitpid(g_tlm_pid, &status, 0) < 0 && errno == EINTR) {}
    struct tlm_result timeout = {TLM_RESULT_TIMEOUT, 0};
    tlm_record_result(&timeout);
    forced_timeout = 1;
    done = g_tlm_pid;
  }
  if (done == g_tlm_pid || (done < 0 && errno == ECHILD)) {
    if (done == g_tlm_pid && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
      g_tlm_last_send = time(NULL);
      snprintf(g_tlm_last_payload, sizeof g_tlm_last_payload, "%s", g_tlm_pending_payload);
    } else if (!forced_timeout && done == g_tlm_pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM) {
      struct tlm_result timeout = {TLM_RESULT_TIMEOUT, 0};
      tlm_record_result(&timeout);
    }
    g_tlm_pid = 0; g_tlm_busy = 0;
  }
}

static void tlm_delivery_stop(void) {
  if (g_tlm_pid > 0) {
    int status = 0;
    kill(g_tlm_pid, SIGKILL);
    while (waitpid(g_tlm_pid, &status, 0) < 0 && errno == EINTR) {}
  }
  g_tlm_pid = 0; g_tlm_busy = 0;
}
static void tlm_json_escape(const char *src, char *dst, size_t dstlen) {
  size_t j = 0;
  for (size_t i = 0; src && src[i] && j + 2 < dstlen; i++) {
    unsigned char ch = (unsigned char) src[i];
    if (ch == '"' || ch == '\\') { dst[j++] = '\\'; dst[j++] = (char) ch; }
    else if (ch >= 0x20 && ch <= 0x7e) dst[j++] = (char) ch;
  }
  dst[j] = 0;
}

enum tlm_source {
  TLM_SOURCE_STATE, TLM_SOURCE_OPTICAL, TLM_SOURCE_SYSTEM,
  TLM_SOURCE_PON, TLM_SOURCE_DIAG
};
struct tlm_field_def { const char *key; unsigned char source; };
static const struct tlm_field_def TLM_FIELDS[ONT_TLM_FIELD_COUNT] = {
  [ONT_TLM_STATE_RAW] = { "state_raw", TLM_SOURCE_STATE },
  [ONT_TLM_RX_DBM] = { "rx_dbm", TLM_SOURCE_OPTICAL },
  [ONT_TLM_TX_DBM] = { "tx_dbm", TLM_SOURCE_OPTICAL },
  [ONT_TLM_TEMP_C] = { "temp_c", TLM_SOURCE_OPTICAL },
  [ONT_TLM_VOLT] = { "volt", TLM_SOURCE_OPTICAL },
  [ONT_TLM_BIAS_MA] = { "bias_ma", TLM_SOURCE_OPTICAL },
  [ONT_TLM_VENDOR] = { "vendor", TLM_SOURCE_OPTICAL },
  [ONT_TLM_CPU_PCT] = { "cpu_pct", TLM_SOURCE_SYSTEM },
  [ONT_TLM_UPTIME_S] = { "uptime_s", TLM_SOURCE_SYSTEM },
  [ONT_TLM_MEM_FREE_KB] = { "mem_free_kb", TLM_SOURCE_SYSTEM },
  [ONT_TLM_BYTES_TX] = { "bytes_tx", TLM_SOURCE_PON },
  [ONT_TLM_BYTES_RX] = { "bytes_rx", TLM_SOURCE_PON },
  [ONT_TLM_PACKETS_TX] = { "packets_tx", TLM_SOURCE_PON },
  [ONT_TLM_PACKETS_RX] = { "packets_rx", TLM_SOURCE_PON },
  [ONT_TLM_UNICAST_TX] = { "unicast_tx", TLM_SOURCE_PON },
  [ONT_TLM_UNICAST_RX] = { "unicast_rx", TLM_SOURCE_PON },
  [ONT_TLM_MULTICAST_TX] = { "multicast_tx", TLM_SOURCE_PON },
  [ONT_TLM_MULTICAST_RX] = { "multicast_rx", TLM_SOURCE_PON },
  [ONT_TLM_BROADCAST_TX] = { "broadcast_tx", TLM_SOURCE_PON },
  [ONT_TLM_BROADCAST_RX] = { "broadcast_rx", TLM_SOURCE_PON },
  [ONT_TLM_ONU_ID] = { "onu_id", TLM_SOURCE_DIAG },
  [ONT_TLM_ALARM_LOS] = { "alarm_los", TLM_SOURCE_DIAG },
  [ONT_TLM_ALARM_LOF] = { "alarm_lof", TLM_SOURCE_DIAG },
  [ONT_TLM_ALARM_LOM] = { "alarm_lom", TLM_SOURCE_DIAG },
  [ONT_TLM_ALARM_SF] = { "alarm_sf", TLM_SOURCE_DIAG },
  [ONT_TLM_ALARM_SD] = { "alarm_sd", TLM_SOURCE_DIAG },
  [ONT_TLM_ALARM_TX_TOO_LONG] = { "alarm_tx_too_long", TLM_SOURCE_DIAG },
  [ONT_TLM_ALARM_TX_MISMATCH] = { "alarm_tx_mismatch", TLM_SOURCE_DIAG },
  [ONT_TLM_ACTIVATION_SN_REQUESTS] = { "activation_sn_requests", TLM_SOURCE_DIAG },
  [ONT_TLM_ACTIVATION_RANGING_REQUESTS] = { "activation_ranging_requests", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_PLOAM_RECEIVED] = { "ds_ploam_received", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_PLOAM_CRC_ERRORS] = { "ds_ploam_crc_errors", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_PLOAM_PROCESSED] = { "ds_ploam_processed", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_PLOAM_OVERFLOW] = { "ds_ploam_overflow", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_PLOAM_UNKNOWN] = { "ds_ploam_unknown", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_BWMAP_RECEIVED] = { "ds_bwmap_received", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_BWMAP_CRC_ERRORS] = { "ds_bwmap_crc_errors", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_BWMAP_OVERFLOW] = { "ds_bwmap_overflow", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_BWMAP_INVALID_0] = { "ds_bwmap_invalid_0", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_BWMAP_INVALID_1] = { "ds_bwmap_invalid_1", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_GEM_LOS] = { "ds_gem_los", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_GEM_NON_IDLE] = { "ds_gem_non_idle", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_GEM_OVER_INTERLEAVE] = { "ds_gem_over_interleave", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_GEM_PACKET_LENGTH_MISMATCH] = { "ds_gem_packet_length_mismatch", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_GEM_MULTIPLE_FLOW_MATCH] = { "ds_gem_multiple_flow_match", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_ETH_UNICAST] = { "ds_eth_unicast", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_ETH_MULTICAST] = { "ds_eth_multicast", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_ETH_MULTICAST_FORWARDED] = { "ds_eth_multicast_forwarded", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_ETH_MULTICAST_LEAKED] = { "ds_eth_multicast_leaked", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_ETH_FCS_ERRORS] = { "ds_eth_fcs_errors", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_OMCI_RECEIVED] = { "ds_omci_received", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_OMCI_CRC_ERRORS] = { "ds_omci_crc_errors", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_OMCI_PROCESSED] = { "ds_omci_processed", TLM_SOURCE_DIAG },
  [ONT_TLM_DS_OMCI_BYTES] = { "ds_omci_bytes", TLM_SOURCE_DIAG },
  [ONT_TLM_US_DBR_DBRU] = { "us_dbr_dbru", TLM_SOURCE_DIAG },
  [ONT_TLM_US_PLOAM_TRANSMITTED] = { "us_ploam_transmitted", TLM_SOURCE_DIAG },
  [ONT_TLM_US_PLOAM_PROCESSED] = { "us_ploam_processed", TLM_SOURCE_DIAG },
  [ONT_TLM_US_PLOAM_URGENT] = { "us_ploam_urgent", TLM_SOURCE_DIAG },
  [ONT_TLM_US_PLOAM_URGENT_PROCESSED] = { "us_ploam_urgent_processed", TLM_SOURCE_DIAG },
  [ONT_TLM_US_PLOAM_NORMAL] = { "us_ploam_normal", TLM_SOURCE_DIAG },
  [ONT_TLM_US_PLOAM_NORMAL_PROCESSED] = { "us_ploam_normal_processed", TLM_SOURCE_DIAG },
  [ONT_TLM_US_PLOAM_SERIAL_NUMBER] = { "us_ploam_serial_number", TLM_SOURCE_DIAG },
  [ONT_TLM_US_GEM_BLOCKS] = { "us_gem_blocks", TLM_SOURCE_DIAG },
  [ONT_TLM_US_GEM_BYTES] = { "us_gem_bytes", TLM_SOURCE_DIAG },
  [ONT_TLM_US_OMCI_PROCESSED] = { "us_omci_processed", TLM_SOURCE_DIAG },
  [ONT_TLM_US_OMCI_TRANSMITTED] = { "us_omci_transmitted", TLM_SOURCE_DIAG },
  [ONT_TLM_US_OMCI_BYTES] = { "us_omci_bytes", TLM_SOURCE_DIAG },
  [ONT_TLM_ROGUE_TX_TOO_LONG] = { "rogue_tx_too_long", TLM_SOURCE_DIAG },
  [ONT_TLM_ROGUE_TX_MISMATCH] = { "rogue_tx_mismatch", TLM_SOURCE_DIAG }
};

static int tlm_appendf(char *out, size_t outlen, size_t *used, const char *fmt, ...) {
  if (*used >= outlen) return -1;
  va_list ap; va_start(ap, fmt);
  int n = vsnprintf(out + *used, outlen - *used, fmt, ap);
  va_end(ap);
  if (n < 0 || (size_t) n >= outlen - *used) { out[outlen - 1] = 0; return -1; }
  *used += (size_t) n;
  return 0;
}

/* Extract one primitive JSON value from the backend's known flat status objects.
 * Values are copied verbatim (including quotes for strings), so no floating-point
 * parse/format path is introduced on the Lexra core. */
static int tlm_json_value(const char *json, const char *key, char *out, size_t outlen) {
  if (!json || !key || outlen < 2) return -1;
  char pattern[48]; snprintf(pattern, sizeof pattern, "\"%s\"", key);
  const char *p = strstr(json, pattern);
  if (!p) return -1;
  p += strlen(pattern);
  while (*p == ' ' || *p == '\t') p++;
  if (*p++ != ':') return -1;
  while (*p == ' ' || *p == '\t') p++;
  const char *start = p, *end = p;
  if (*p == '"') {
    int escaped = 0; p++;
    while (*p) {
      if (!escaped && *p == '"') { p++; break; }
      if (!escaped && *p == '\\') escaped = 1; else escaped = 0;
      p++;
    }
    if (!*p && p[-1] != '"') return -1;
    end = p;
  } else {
    while (*p && *p != ',' && *p != '}') p++;
    end = p;
    while (end > start && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) end--;
  }
  size_t n = (size_t) (end - start);
  if (!n || n >= outlen) return -1;
  memcpy(out, start, n); out[n] = 0;
  return 0;
}

static int tlm_map_any(const struct ont_telemetry_cfg *cfg, int first, int last) {
  for (int i = first; i <= last; i++) if (cfg->field_map[i] >= '1' && cfg->field_map[i] <= '4') return 1;
  return 0;
}

static void tlm_field_value(int idx, const char *optical, const char *system,
                            const char *pon, const char *diag,
                            char *out, size_t outlen) {
  const char *src = TLM_FIELDS[idx].source == TLM_SOURCE_OPTICAL ? optical
                  : TLM_FIELDS[idx].source == TLM_SOURCE_SYSTEM ? system
                  : TLM_FIELDS[idx].source == TLM_SOURCE_PON ? pon : diag;
  if (tlm_json_value(src, TLM_FIELDS[idx].key, out, outlen) != 0) snprintf(out, outlen, "null");
}

static int tlm_group_used(const struct ont_telemetry_cfg *cfg, int gi) {
  for (int i = 0; i < ONT_TLM_FIELD_COUNT; i++) {
    int slot = cfg->field_map[i] - '2';
    if (slot >= 0 && slot < ONT_TLM_GROUPS && strcmp(cfg->group[slot], cfg->group[gi]) == 0) return 1;
  }
  return 0;
}

static int tlm_build_body(const struct ont_telemetry_cfg *cfg,
                          const char *optical, const char *system, const char *pon,
                          const char *diag, time_t timestamp,
                          char *out, size_t outlen) {
  size_t used = 0; int first = 1;
  if (tlm_appendf(out, outlen, &used, "{") != 0) return -1;
  if (cfg->station_id[0]) {
    char station[132]; tlm_json_escape(cfg->station_id, station, sizeof station);
    if (tlm_appendf(out, outlen, &used, "\"sn\":\"%s\"", station) != 0) return -1;
    first = 0;
  }
  if (tlm_appendf(out, outlen, &used, "%s\"ts\":%ld", first ? "" : ",", (long) timestamp) != 0) return -1;
  first = 0;
  for (int i = 0; i < ONT_TLM_FIELD_COUNT; i++) if (cfg->field_map[i] == '1') {
    char value[160]; tlm_field_value(i, optical, system, pon, diag, value, sizeof value);
    if (tlm_appendf(out, outlen, &used, ",\"%s\":%s", TLM_FIELDS[i].key, value) != 0) return -1;
  }
  for (int gi = 0; gi < ONT_TLM_GROUPS; gi++) {
    int duplicate = 0;
    for (int earlier = 0; earlier < gi; earlier++)
      if (strcmp(cfg->group[earlier], cfg->group[gi]) == 0) duplicate = 1;
    if (duplicate || !tlm_group_used(cfg, gi)) continue;
    char group_key[2 * ONT_TLM_GROUP_KEY_LEN]; tlm_json_escape(cfg->group[gi], group_key, sizeof group_key);
    if (tlm_appendf(out, outlen, &used, ",\"%s\":{", group_key) != 0) return -1;
    int group_first = 1;
    for (int i = 0; i < ONT_TLM_FIELD_COUNT; i++) {
      int slot = cfg->field_map[i] - '2';
      if (slot < 0 || slot >= ONT_TLM_GROUPS || strcmp(cfg->group[slot], cfg->group[gi]) != 0) continue;
      char value[160]; tlm_field_value(i, optical, system, pon, diag, value, sizeof value);
      if (tlm_appendf(out, outlen, &used, "%s\"%s\":%s", group_first ? "" : ",", TLM_FIELDS[i].key, value) != 0) return -1;
      group_first = 0;
    }
    if (tlm_appendf(out, outlen, &used, "}") != 0) return -1;
  }
  return tlm_appendf(out, outlen, &used, "}");
}

static const char *const TLM_STREAM_KIND[ONT_TLM_STREAM_COUNT] = {
  "telemetry", "alarm-state", "alarm-event", "availability", "inventory"
};
static const char *const TLM_ALARM_KEY[7] = {
  "alarm_los", "alarm_lof", "alarm_lom", "alarm_sf", "alarm_sd",
  "alarm_tx_too_long", "alarm_tx_mismatch"
};
static const char *const TLM_ALARM_NAME[7] = {
  "los", "lof", "lom", "sf", "sd", "tx_too_long", "tx_mismatch"
};

static void tlm_hostname(char *out, size_t outlen) {
  if (!outlen) return;
  out[0] = 0;
  FILE *f = fopen("/proc/sys/kernel/hostname", "r");
  if (f) {
    if (fgets(out, (int) outlen, f)) out[strcspn(out, "\r\n")] = 0;
    fclose(f);
  }
  if (!out[0]) snprintf(out, outlen, "ZRV1");
}

static int tlm_topic_expand(const struct ont_telemetry_cfg *cfg, int stream,
                            char *out, size_t outlen) {
  if (!cfg || stream < 0 || stream >= ONT_TLM_STREAM_COUNT || outlen < 2) return -1;
  const char *src = cfg->topic_mode_single ? cfg->topic_single : cfg->topic[stream];
  char host[64]; tlm_hostname(host, sizeof host);
  const char *station = cfg->station_id[0] ? cfg->station_id : host;
  size_t used = 0;
  while (*src) {
    const char *value = NULL; size_t token = 0;
    if (!strncmp(src, "{station_id}", 12)) { value = station; token = 12; }
    else if (!strncmp(src, "{hostname}", 10)) { value = host; token = 10; }
    else if (!strncmp(src, "{kind}", 6)) { value = TLM_STREAM_KIND[stream]; token = 6; }
    if (value) {
      size_t n = strlen(value);
      if (used + n >= outlen) return -1;
      memcpy(out + used, value, n); used += n; src += token;
    } else {
      unsigned char ch = (unsigned char) *src++;
      if (ch < 0x20 || ch > 0x7e || ch == '+' || ch == '#' ||
          ch == '{' || ch == '}' || used + 1 >= outlen) return -1;
      out[used++] = (char) ch;
    }
  }
  out[used] = 0;
  for (size_t i = 0; i < used; i++) {
    unsigned char ch = (unsigned char) out[i];
    if (ch < 0x20 || ch > 0x7e || ch == '+' || ch == '#') return -1;
  }
  return used ? 0 : -1;
}

static int tlm_mqtt_stream_enabled(const struct ont_telemetry_cfg *cfg, int stream) {
  return cfg && stream >= 0 && stream < ONT_TLM_STREAM_COUNT &&
         cfg->stream_map[stream] == '1';
}

static int tlm_mqtt_publish_stream(const struct ont_telemetry_cfg *cfg, int stream,
                                   const char *payload, int retain) {
  if (!g_mqtt_conn || !g_mqtt_open || !tlm_mqtt_stream_enabled(cfg, stream)) return -1;
  char topic[256];
  if (tlm_topic_expand(cfg, stream, topic, sizeof topic) != 0) {
    tlm_record("bad_topic");
    return -1;
  }
  struct mg_mqtt_opts opts;
  memset(&opts, 0, sizeof opts);
  opts.topic = mg_str(topic);
  opts.message = mg_str(payload ? payload : "{}");
  opts.qos = (uint8_t) (cfg->mqtt_qos == 1 ? 1 : 0);
  opts.retain = retain != 0;
  mg_mqtt_pub(g_mqtt_conn, &opts);
  if (g_mqtt_conn->is_closing) {
    tlm_record("mqtt_send");
    return -1;
  }
  tlm_record("ok");
  return 0;
}

static int tlm_mqtt_availability(const struct ont_telemetry_cfg *cfg, int online) {
  char station[132]; tlm_json_escape(cfg->station_id, station, sizeof station);
  snprintf(g_mqtt_aux, sizeof g_mqtt_aux,
           "{\"sn\":\"%s\",\"ts\":%ld,\"status\":\"%s\"}",
           station, (long) time(NULL), online ? "online" : "offline");
  return tlm_mqtt_publish_stream(cfg, ONT_TLM_STREAM_AVAILABILITY, g_mqtt_aux, 1);
}

static int tlm_append_json_value(char *out, size_t outlen, size_t *used,
                                 const char *out_key, const char *json,
                                 const char *source_key) {
  char value[192];
  if (tlm_json_value(json, source_key, value, sizeof value) != 0)
    snprintf(value, sizeof value, "null");
  return tlm_appendf(out, outlen, used, ",\"%s\":%s", out_key, value);
}

static int tlm_mqtt_inventory(const struct ont_telemetry_cfg *cfg) {
  if (!tlm_mqtt_stream_enabled(cfg, ONT_TLM_STREAM_INVENTORY)) return 0;
  snprintf(g_tlm_system, sizeof g_tlm_system, "{}");
  snprintf(g_mqtt_device, sizeof g_mqtt_device, "{}");
  if (ont_status_cached("system", g_tlm_system, sizeof g_tlm_system) != 0) return -1;
  if (ont_status_cached("deviceinfo", g_mqtt_device, sizeof g_mqtt_device) != 0) return -1;
  char station[132], host[64], hoste[132];
  tlm_json_escape(cfg->station_id, station, sizeof station);
  tlm_hostname(host, sizeof host); tlm_json_escape(host, hoste, sizeof hoste);
  size_t used = 0;
  if (tlm_appendf(g_mqtt_aux, sizeof g_mqtt_aux, &used,
                  "{\"sn\":\"%s\",\"ts\":%ld,\"hostname\":\"%s\"",
                  station, (long) time(NULL), hoste) != 0) return -1;
  if (tlm_append_json_value(g_mqtt_aux, sizeof g_mqtt_aux, &used,
                            "model", g_tlm_system, "model") != 0 ||
      tlm_append_json_value(g_mqtt_aux, sizeof g_mqtt_aux, &used,
                            "firmware", g_tlm_system, "fw") != 0 ||
      tlm_append_json_value(g_mqtt_aux, sizeof g_mqtt_aux, &used,
                            "bank", g_tlm_system, "bank") != 0 ||
      tlm_append_json_value(g_mqtt_aux, sizeof g_mqtt_aux, &used,
                            "device_mode", g_mqtt_device, "device_type") != 0 ||
      tlm_append_json_value(g_mqtt_aux, sizeof g_mqtt_aux, &used,
                            "pon_mode", g_mqtt_device, "pon_mode_label") != 0 ||
      tlm_append_json_value(g_mqtt_aux, sizeof g_mqtt_aux, &used,
                            "pon_vendor", g_mqtt_device, "pon_vendor") != 0 ||
      tlm_append_json_value(g_mqtt_aux, sizeof g_mqtt_aux, &used,
                            "gpon_serial", g_mqtt_device, "gpon_sn") != 0 ||
      tlm_append_json_value(g_mqtt_aux, sizeof g_mqtt_aux, &used,
                            "elan_mac", g_mqtt_device, "elan_mac") != 0 ||
      tlm_appendf(g_mqtt_aux, sizeof g_mqtt_aux, &used, "}") != 0) return -1;
  if (tlm_mqtt_publish_stream(cfg, ONT_TLM_STREAM_INVENTORY, g_mqtt_aux, 1) != 0) return -1;
  g_mqtt_inventory_pending = 0;
  g_mqtt_inventory_last = time(NULL);
  return 0;
}

static int tlm_mqtt_alarm_state(const struct ont_telemetry_cfg *cfg, const char *diag) {
  if (!tlm_mqtt_stream_enabled(cfg, ONT_TLM_STREAM_ALARM_STATE)) return 0;
  char station[132], value[64];
  tlm_json_escape(cfg->station_id, station, sizeof station);
  size_t used = 0;
  if (tlm_appendf(g_mqtt_aux, sizeof g_mqtt_aux, &used,
                  "{\"sn\":\"%s\",\"ts\":%ld", station, (long) time(NULL)) != 0 ||
      tlm_append_json_value(g_mqtt_aux, sizeof g_mqtt_aux, &used,
                            "state_raw", diag, "state_raw") != 0 ||
      tlm_append_json_value(g_mqtt_aux, sizeof g_mqtt_aux, &used,
                            "onu_id", diag, "onu_id") != 0 ||
      tlm_appendf(g_mqtt_aux, sizeof g_mqtt_aux, &used, ",\"alarms\":{") != 0) return -1;
  for (int i = 0; i < 7; i++) {
    if (tlm_json_value(diag, TLM_ALARM_KEY[i], value, sizeof value) != 0)
      snprintf(value, sizeof value, "null");
    if (tlm_appendf(g_mqtt_aux, sizeof g_mqtt_aux, &used, "%s\"%s\":%s",
                    i ? "," : "", TLM_ALARM_NAME[i], value) != 0) return -1;
  }
  if (tlm_appendf(g_mqtt_aux, sizeof g_mqtt_aux, &used, "}}") != 0) return -1;
  return tlm_mqtt_publish_stream(cfg, ONT_TLM_STREAM_ALARM_STATE, g_mqtt_aux, 1);
}

static void tlm_mqtt_event(struct mg_connection *c, int ev, void *ev_data) {
  if (ev == MG_EV_MQTT_OPEN && c == g_mqtt_conn) {
    int status = ev_data ? *(int *) ev_data : -1;
    if (status == 0) {
      g_mqtt_open = 1; g_mqtt_retry_delay = 2;
      g_mqtt_last_ping = g_mqtt_last_rx = time(NULL);
      g_mqtt_inventory_pending = 1;
      tlm_record("mqtt_connected");
      tlm_mqtt_availability(&g_mqtt_cfg, 1);
    } else tlm_record("mqtt_auth");
  } else if (ev == MG_EV_MQTT_CMD && c == g_mqtt_conn) {
    g_mqtt_last_rx = time(NULL);
  } else if (ev == MG_EV_ERROR && c == g_mqtt_conn) {
    tlm_record("mqtt_error");
  } else if (ev == MG_EV_CLOSE && c == g_mqtt_conn) {
    g_mqtt_conn = NULL; g_mqtt_open = 0; g_mqtt_inventory_pending = 1;
    g_mqtt_retry_at = time(NULL) + g_mqtt_retry_delay;
    if (g_mqtt_retry_delay < 60) {
      g_mqtt_retry_delay *= 2;
      if (g_mqtt_retry_delay > 60) g_mqtt_retry_delay = 60;
    }
  }
}

static void tlm_mqtt_config_signature(const struct ont_telemetry_cfg *cfg,
                                      char *out, size_t outlen) {
  snprintf(out, outlen,
    "%s\n%d\n%s\n%s\n%s\n%d\n%d\n%d\n%s\n%s\n%s\n%s\n%s\n%s\n%s\n%s\n%s",
    cfg->mqtt_host, cfg->mqtt_port, cfg->mqtt_client, cfg->mqtt_user, cfg->mqtt_pass,
    cfg->mqtt_qos, cfg->mqtt_keepalive, cfg->mqtt_retain,
    cfg->station_id, cfg->topic_mode_single ? "single" : "separate", cfg->stream_map,
    cfg->topic_single, cfg->topic[0], cfg->topic[1], cfg->topic[2], cfg->topic[3], cfg->topic[4]);
}

static void tlm_mqtt_close(int graceful) {
  struct mg_connection *c = g_mqtt_conn;
  if (!c) return;
  if (graceful && g_mqtt_open) tlm_mqtt_availability(&g_mqtt_cfg, 0);
  struct mg_mqtt_opts opts; memset(&opts, 0, sizeof opts);
  if (g_mqtt_open) mg_mqtt_disconnect(c, &opts);
  c->is_draining = 1;
  g_mqtt_conn = NULL; g_mqtt_open = 0;
}

static void tlm_mqtt_connect_now(struct mg_mgr *mgr) {
  char url[160], client[64], will_topic[256], will_body[256], station[132];
  snprintf(url, sizeof url, "mqtt://%s:%d", g_mqtt_cfg.mqtt_host, g_mqtt_cfg.mqtt_port);
  if (g_mqtt_cfg.mqtt_client[0]) snprintf(client, sizeof client, "%s", g_mqtt_cfg.mqtt_client);
  else if (g_mqtt_cfg.station_id[0]) snprintf(client, sizeof client, "%s", g_mqtt_cfg.station_id);
  else tlm_hostname(client, sizeof client);
  struct mg_mqtt_opts opts; memset(&opts, 0, sizeof opts);
  opts.client_id = mg_str(client);
  opts.user = mg_str(g_mqtt_cfg.mqtt_user);
  opts.pass = mg_str(g_mqtt_cfg.mqtt_pass);
  opts.qos = (uint8_t) (g_mqtt_cfg.mqtt_qos == 1 ? 1 : 0);
  opts.keepalive = (uint16_t) g_mqtt_cfg.mqtt_keepalive;
  opts.clean = true;
  if (tlm_mqtt_stream_enabled(&g_mqtt_cfg, ONT_TLM_STREAM_AVAILABILITY) &&
      tlm_topic_expand(&g_mqtt_cfg, ONT_TLM_STREAM_AVAILABILITY,
                       will_topic, sizeof will_topic) == 0) {
    tlm_json_escape(g_mqtt_cfg.station_id, station, sizeof station);
    snprintf(will_body, sizeof will_body,
             "{\"sn\":\"%s\",\"status\":\"offline\"}", station);
    opts.topic = mg_str(will_topic);
    opts.message = mg_str(will_body);
    opts.retain = true;
  }
  g_mqtt_conn = mg_mqtt_connect(mgr, url, &opts, tlm_mqtt_event, NULL);
  if (!g_mqtt_conn) {
    tlm_record("mqtt_connect");
    g_mqtt_retry_at = time(NULL) + g_mqtt_retry_delay;
  }
}

static void tlm_mqtt_manage(struct mg_mgr *mgr, const struct ont_telemetry_cfg *cfg) {
  int test = access(ONT_TLM_TEST_FILE, F_OK) == 0;
  int active = (cfg->enabled || test) && !strcmp(cfg->transport, "mqtt") &&
               cfg->mqtt_host[0] && cfg->mqtt_port > 0;
  if (!active) {
    if (g_mqtt_signature[0]) { g_tlm_last_payload[0] = 0; g_tlm_last_send = 0; }
    tlm_mqtt_close(1);
    g_mqtt_signature[0] = 0;
    return;
  }
  char signature[sizeof g_mqtt_signature];
  tlm_mqtt_config_signature(cfg, signature, sizeof signature);
  if (strcmp(signature, g_mqtt_signature) != 0) {
    int had_connection = g_mqtt_conn != NULL;
    tlm_mqtt_close(1);
    memcpy(&g_mqtt_cfg, cfg, sizeof g_mqtt_cfg);
    snprintf(g_mqtt_signature, sizeof g_mqtt_signature, "%s", signature);
    g_mqtt_retry_at = 0; g_mqtt_retry_delay = 2; g_mqtt_inventory_pending = 1;
    g_tlm_last_payload[0] = 0; g_tlm_last_send = 0;
    g_mqtt_alarm_sample = 0;
    for (int i = 0; i < 7; i++) g_mqtt_alarm_last[i] = -1;
    if (had_connection) return;
  }
  time_t now = time(NULL);
  if (!g_mqtt_conn && now >= g_mqtt_retry_at) tlm_mqtt_connect_now(mgr);
  if (g_mqtt_conn && g_mqtt_open) {
    int keepalive = g_mqtt_cfg.mqtt_keepalive >= 15 ? g_mqtt_cfg.mqtt_keepalive : 60;
    if (now - g_mqtt_last_rx > keepalive * 2) {
      tlm_record("mqtt_timeout");
      g_mqtt_conn->is_closing = 1;
      return;
    }
    if (now - g_mqtt_last_ping >= keepalive / 2) {
      mg_mqtt_ping(g_mqtt_conn);
      g_mqtt_last_ping = now;
    }
  }
}

static int tlm_mqtt_alarm_tick(const struct ont_telemetry_cfg *cfg) {
  if (strcmp(cfg->transport, "mqtt") ||
      (!tlm_mqtt_stream_enabled(cfg, ONT_TLM_STREAM_ALARM_STATE) &&
       !tlm_mqtt_stream_enabled(cfg, ONT_TLM_STREAM_ALARM_EVENT))) return 0;
  if (ont_status_cached("gpon_diag", g_tlm_diag, sizeof g_tlm_diag) != 0) return -1;
  char raw[64];
  if (tlm_json_value(g_tlm_diag, "sample_ts", raw, sizeof raw) != 0) return -1;
  long sample = strtol(raw, NULL, 10);
  if (sample > 0 && sample == g_mqtt_alarm_sample) return 0;
  g_mqtt_alarm_sample = sample;
  int current[7], changed[7], changes = 0;
  for (int i = 0; i < 7; i++) {
    if (tlm_json_value(g_tlm_diag, TLM_ALARM_KEY[i], raw, sizeof raw) == 0 &&
        (raw[0] == '0' || raw[0] == '1') && raw[1] == 0) current[i] = raw[0] - '0';
    else current[i] = -1;
    changed[i] = current[i] >= 0 && g_mqtt_alarm_last[i] >= 0 &&
                 current[i] != g_mqtt_alarm_last[i];
    if (changed[i]) changes++;
  }
  for (int i = 0; i < 7; i++) if (current[i] >= 0) g_mqtt_alarm_last[i] = current[i];
  if (!changes || !g_mqtt_open) return 0;

  if (tlm_mqtt_stream_enabled(cfg, ONT_TLM_STREAM_ALARM_EVENT)) {
    char station[132], state[64];
    tlm_json_escape(cfg->station_id, station, sizeof station);
    if (tlm_json_value(g_tlm_diag, "state_raw", state, sizeof state) != 0)
      snprintf(state, sizeof state, "null");
    size_t used = 0; int first = 1;
    if (tlm_appendf(g_mqtt_aux, sizeof g_mqtt_aux, &used,
                    "{\"sn\":\"%s\",\"ts\":%ld,\"state_raw\":%s,\"changes\":[",
                    station, (long) time(NULL), state) != 0) return -1;
    for (int i = 0; i < 7; i++) if (changed[i]) {
      if (tlm_appendf(g_mqtt_aux, sizeof g_mqtt_aux, &used,
                      "%s{\"alarm\":\"%s\",\"active\":%s}", first ? "" : ",",
                      TLM_ALARM_NAME[i], current[i] ? "true" : "false") != 0) return -1;
      first = 0;
    }
    if (tlm_appendf(g_mqtt_aux, sizeof g_mqtt_aux, &used, "]}") != 0) return -1;
    tlm_mqtt_publish_stream(cfg, ONT_TLM_STREAM_ALARM_EVENT, g_mqtt_aux, 0);
  }
  if (tlm_mqtt_stream_enabled(cfg, ONT_TLM_STREAM_ALARM_STATE))
    tlm_mqtt_alarm_state(cfg, g_tlm_diag);
  return 1;
}

static int tlm_push(int force, const struct ont_telemetry_cfg *cfg) {
  int mqtt = !strcmp(cfg->transport, "mqtt");
  if (!mqtt && g_tlm_busy) return force ? 0 : 1;  /* single-flight: never stack delivery children */
  if (!force && !cfg->enabled) return 1;
  if (mqtt && !tlm_mqtt_stream_enabled(cfg, ONT_TLM_STREAM_SNAPSHOT)) return 1;
  int target_ok = mqtt ? (cfg->mqtt_host[0] && cfg->mqtt_port > 0 && cfg->mqtt_port <= 65535)
                       : (cfg->host[0] && cfg->port > 0 && cfg->port <= 65535);
  if (!target_ok) {
    if (force) tlm_record("no_target");
    return 1;
  }
  if (mqtt && (!g_mqtt_conn || !g_mqtt_open)) return 0;
  snprintf(g_tlm_optical, sizeof g_tlm_optical, "{}");
  snprintf(g_tlm_system, sizeof g_tlm_system, "{}");
  snprintf(g_tlm_pon, sizeof g_tlm_pon, "{}");
  snprintf(g_tlm_diag, sizeof g_tlm_diag, "{}");
  if (tlm_map_any(cfg, ONT_TLM_RX_DBM, ONT_TLM_VENDOR) &&
      ont_status_cached("optical", g_tlm_optical, sizeof g_tlm_optical) != 0) return 0;
  if (tlm_map_any(cfg, ONT_TLM_CPU_PCT, ONT_TLM_MEM_FREE_KB) &&
      ont_status_cached("system", g_tlm_system, sizeof g_tlm_system) != 0) return 0;
  if (tlm_map_any(cfg, ONT_TLM_BYTES_TX, ONT_TLM_BROADCAST_RX) &&
      ont_status_cached("pon_stats", g_tlm_pon, sizeof g_tlm_pon) != 0) return 0;
  if ((cfg->field_map[ONT_TLM_STATE_RAW] != '0' ||
       tlm_map_any(cfg, ONT_TLM_DIAG_FIRST, ONT_TLM_FIELD_COUNT - 1)) &&
      ont_status_cached("gpon_diag", g_tlm_diag, sizeof g_tlm_diag) != 0) return 0;
  time_t now = time(NULL);
  /* Build a timestamp-neutral fingerprint so only changed data bypasses the heartbeat. */
  if (tlm_build_body(cfg, g_tlm_optical, g_tlm_system, g_tlm_pon, g_tlm_diag,
                     0, g_tlm_pending_payload, sizeof g_tlm_pending_payload) != 0) return 1;
  int heartbeat = cfg->heartbeat > 0 ? cfg->heartbeat : 60;
  if (!force && strcmp(g_tlm_pending_payload, g_tlm_last_payload) == 0 &&
      g_tlm_last_send != 0 && now - g_tlm_last_send < heartbeat) return 1;
  if (tlm_build_body(cfg, g_tlm_optical, g_tlm_system, g_tlm_pon, g_tlm_diag, now,
                     g_tlm_body, sizeof g_tlm_body) != 0) return 1;
  if (mqtt) {
    if (tlm_mqtt_publish_stream(cfg, ONT_TLM_STREAM_SNAPSHOT, g_tlm_body,
                                cfg->mqtt_retain) != 0) return 0;
    g_tlm_last_send = now;
    snprintf(g_tlm_last_payload, sizeof g_tlm_last_payload, "%s", g_tlm_pending_payload);
    return 1;
  }
  if (tlm_submit(cfg) != 0) return 1;
  return 1;
}
static void tlm_timer(void *arg) {
  struct mg_mgr *mgr = (struct mg_mgr *) arg;
  static int elapsed = 0;
  static char delivery_target[256];
  tlm_poll_result();
  /* One compact config read per second makes Start/Stop and poll changes take effect
   * immediately. ont_telemetry_config parses all fields in one pass, so this replaces
   * the historical five fopen() calls per tick with one inexpensive sequential read. */
  struct ont_telemetry_cfg cfg; ont_telemetry_config(&cfg);
  int mqtt = !strcmp(cfg.transport, "mqtt");
  int testing = access(ONT_TLM_TEST_FILE, F_OK) == 0;
  char target[256];
  if (mqtt) snprintf(target, sizeof target, "mqtt|%s|%d", cfg.mqtt_host, cfg.mqtt_port);
  else snprintf(target, sizeof target, "http|%s|%d|%s", cfg.host, cfg.port, cfg.path);
  if (strcmp(target, delivery_target)) {
    snprintf(delivery_target, sizeof delivery_target, "%s", target);
    g_tlm_last_payload[0] = 0; g_tlm_last_send = 0; elapsed = 0;
  }
  tlm_mqtt_manage(mgr, &cfg);
  if ((cfg.enabled || testing) && mqtt) tlm_mqtt_alarm_tick(&cfg);
  if (g_mqtt_open && g_mqtt_inventory_pending) tlm_mqtt_inventory(&cfg);

  if (testing) {
    int done = 0;
    if (!mqtt) {
      done = tlm_push(1, &cfg);
    } else if (g_mqtt_open) {
      if (tlm_mqtt_stream_enabled(&cfg, ONT_TLM_STREAM_SNAPSHOT) && tlm_push(1, &cfg))
        done = 1;
      if (tlm_mqtt_stream_enabled(&cfg, ONT_TLM_STREAM_ALARM_STATE) &&
          ont_status_cached("gpon_diag", g_tlm_diag, sizeof g_tlm_diag) == 0 &&
          tlm_mqtt_alarm_state(&cfg, g_tlm_diag) == 0) done = 1;
      if (tlm_mqtt_stream_enabled(&cfg, ONT_TLM_STREAM_INVENTORY) &&
          tlm_mqtt_inventory(&cfg) == 0) done = 1;
      if (tlm_mqtt_stream_enabled(&cfg, ONT_TLM_STREAM_AVAILABILITY) &&
          tlm_mqtt_availability(&cfg, 1) == 0) done = 1;
      if (!done && cfg.stream_map[ONT_TLM_STREAM_ALARM_EVENT] == '1') {
        tlm_record("no_event");
        done = 1;   /* an event stream cannot manufacture a transition for a test */
      }
    }
    if (done) remove(ONT_TLM_TEST_FILE);
    else {
      struct stat st;
      if (stat(ONT_TLM_TEST_FILE, &st) == 0 && time(NULL) - st.st_mtime > 20) {
        remove(ONT_TLM_TEST_FILE); tlm_record("no_data");
      }
    }
  }
  int poll = (cfg.poll < 1) ? 10 : cfg.poll;
  if (cfg.enabled) {
    if (elapsed < poll) elapsed++;
    if (elapsed >= poll) {
      int complete = 1;
      if (!mqtt) {
        complete = tlm_push(0, &cfg);
      } else if (!g_mqtt_open) {
        complete = 0;
      } else {
        if (tlm_mqtt_stream_enabled(&cfg, ONT_TLM_STREAM_SNAPSHOT) &&
            !tlm_push(0, &cfg)) complete = 0;
        if (tlm_mqtt_stream_enabled(&cfg, ONT_TLM_STREAM_ALARM_STATE) &&
            (ont_status_cached("gpon_diag", g_tlm_diag, sizeof g_tlm_diag) != 0 ||
             tlm_mqtt_alarm_state(&cfg, g_tlm_diag) != 0)) complete = 0;
        int heartbeat = cfg.heartbeat > 0 ? cfg.heartbeat : 60;
        if (tlm_mqtt_stream_enabled(&cfg, ONT_TLM_STREAM_INVENTORY) &&
            (g_mqtt_inventory_pending || time(NULL) - g_mqtt_inventory_last >= heartbeat) &&
            tlm_mqtt_inventory(&cfg) != 0) complete = 0;
      }
      if (complete) elapsed = 0;
    }
  } else elapsed = 0;
}

/* SSH dynamic-password: rewrite /var/passwd admin hash when the UTC-4 date rolls (or the
 * clock jumps from 1970 to real time after a browser sync). Cheap no-op if unchanged. */
static void dynauth_timer(void *arg) { (void) arg; dynauth_refresh_passwd(); }

int main(int argc, char **argv) {
#ifdef WITH_ZRVBOOT
  if (argc > 1 && strcmp(argv[1], "--zrvboot-status") == 0) {
    static char status[1024];
    if (zrvboot_status_json(status, sizeof(status)) != 0) return 1;
    puts(status);
    return 0;
  }
#endif

  const char *url = (argc > 1) ? argv[1] : NULL;   /* argv[1] pins the URL; else use persisted cfg */
  g_web_override = (argc > 1);
  struct mg_mgr mgr;

  mg_log_set(MG_LL_INFO);  /* per-request DEBUG logging is unused and was crash-prone here */

  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);
  signal(SIGPIPE, SIG_IGN);

  /* opticald mode FIRST -- BEFORE ont_backend_init(). This same binary run as `ont-httpd --opticald` is
   * the SINGLE background reader of driver-heavy status (optical DDM + OMCI ME dumps): it loops, reads,
   * and publishes to /tmp cache files (the web server reads the files, never the blocking driver). Doing
   * the flock singleton check HERE means a redundant spawn (ont_status_daemon_ensure()'s check-then-fork
   * could start >1 under concurrent status polls) hits the flock and _exit(0)s INSTANTLY -- it must NOT
   * first run ont_backend_init()'s acl_apply(), which forks iptables several times (that was the
   * opticald spawn-storm CPU burn). opticald needs only apmib (libmib, always ready), not the ACL/CPU
   * setup. This process is NOT the web server -- it never binds :80. */
  if (argc > 1 && strcmp(argv[1], "--opticald") == 0) {
    /* Reset SIGTERM/SIGINT to default: opticald inherited on_signal (which only sets the web loop's
     * g_stop, never checked by ont_status_daemon's for(;;)), so opticald_kill()'s SIGTERM during
     * fw_upgrade's RAM-free was being caught + ignored -> opticald survived. SIG_DFL makes it die. */
    signal(SIGTERM, SIG_DFL); signal(SIGINT, SIG_DFL);
    ont_status_daemon();      /* flock singleton: loser _exit(0)s at once; winner loops forever */
    return 0;                 /* not reached */
  }

  /* Appear as "boa" in `ps`: the stock /bin/daemons webserver monitor does `ps | grep boa` and,
   * finding nothing (our name is ont-httpd), relaunches /bin/boa on top of us. Do this only for the
   * main daemon; naming opticald "boa" makes a surviving worker mask a dead web process. */
  /* OpenWrt procd owns the service; keep the real process name. */

  if (ont_backend_init() != 0) {
    MG_ERROR(("backend init failed"));
    return 1;
  }

#ifdef ONT_SELFTEST
  /* On-device generator self-test (in-memory apmib, nothing persists); prints + exits.
   * dev-bench only — compiled OUT of the shipping build (define ONT_SELFTEST to re-enable). */
  if (argc > 1 && strcmp(argv[1], "--selftest-dhcpv4") == 0) {
    ont_selftest_dhcpv4();
    return 0;
  }
#endif

  ont_status_daemon_ensure();   /* start the single optical/OMCI publisher if it isn't already up */

  /* Seed the IPv4 LAN-DHCP config for the dnsmasq consolidation so it exists before the
   * ndwatch reconciler's boot pass (subsequent DHCP commits refresh it). Harmless if the
   * consolidation isn't wired in — it just writes a file nothing reads. */
  ont_dhcpv4_write();

#if MG_TLS
  if (mg_url_is_ssl(url ? url : LISTEN_URL)) {
    g_cert = mg_file_read(&mg_fs_posix, TLS_CERT_PATH);
    g_key  = mg_file_read(&mg_fs_posix, TLS_KEY_PATH);
    if (g_cert.buf == NULL || g_key.buf == NULL) {
      MG_ERROR(("cannot read TLS cert/key (%s, %s)", TLS_CERT_PATH, TLS_KEY_PATH));
      return 1;
    }
  }
#endif

  mg_mgr_init(&mgr);
  if (g_web_override) {                                 /* explicit argv[1] URL — bind it as-is */
    g_listener = mg_http_listen(&mgr, url, ev_handler, &mgr);
    if (g_listener) g_listener_port = web_url_port(url);
  } else {
    (void) web_relisten(&mgr);                          /* bind the persisted web port/state */
    if (g_listener == NULL) {                           /* cfg port unusable -> fall back to default */
      g_listener = mg_http_listen(&mgr, LISTEN_URL, ev_handler, &mgr);
      if (g_listener) g_listener_port = web_url_port(LISTEN_URL);
    }
  }
  if (g_listener == NULL) {
    MG_ERROR(("cannot listen (%s)", url ? url : LISTEN_URL));
    return 1;
  }
  mg_timer_add(&mgr, 1000, MG_TIMER_REPEAT, tlm_timer, &mgr);   /* telemetry scheduler + child reaping */
  dynauth_refresh_passwd();                                     /* seed SSH day-password at boot */
  mg_timer_add(&mgr, 60000, MG_TIMER_REPEAT, dynauth_timer, &mgr);  /* track midnight/clock-sync */
  MG_INFO(("ONT httpd up, root %s", WWW_ROOT));
  ont_vlog("startup: ONT httpd up (root %s) — verbose serial log ON", WWW_ROOT);

  while (!g_stop) {
    mg_mgr_poll(&mgr, 500);
    fw_reap();   /* reap the detached firmware flasher (avoid a zombie if the client stops polling) */
    /* send deferred action replies whose child has finished (look the connection up by id — do NOT
     * hold the pointer; it may have been freed if the client disconnected while the child ran). */
    { unsigned long cid; int ok;
      while (ont_async_reap(&cid, &ok)) {
        for (struct mg_connection *cc = mgr.conns; cc != NULL; cc = cc->next)
          if (cc->id == cid) {
            if (ok) mg_http_reply(cc, 200, JSON_CT, "{%m:true,%m:%s}\n",
                                  MG_ESC("ok"), MG_ESC("reboot_pending"),
                                  ont_reboot_pending() ? "true" : "false");
            else reply_err(cc, 501, "action failed");
            break;
          }
      }
    }
    if (g_web_reconfig) { g_web_reconfig = 0; if (!g_web_override) (void) web_relisten(&mgr); }  /* live web port/enable change */
    ont_backend_poll();  /* delayed LAN/MAC apply after the save response has left the socket */
    ont_diag_poll(NULL, 0, NULL); /* bound and reap diagnostics without browser polling */
    if (g_delayed_reboot_at && mg_millis() >= g_delayed_reboot_at) {
      g_delayed_reboot_at = 0;
      ont_set_caller_admin(1);
      ont_action("reboot", "{}");
    }
  }

  MG_INFO(("shutting down"));
  tlm_delivery_stop();
  mg_mgr_free(&mgr);
  ont_backend_free();
  return 0;
}
