/* diag.c — bounded, injection-safe network diagnostics (ping / traceroute).
 *
 * Unlike the stock boa formPing/formTracert handlers (which built a shell
 * command string from the user-supplied host and were the source of a command
 * injection CVE), this runs the tool via fork + execvp with an argv ARRAY and
 * NO shell. The target is also character-whitelisted as defense in depth, the
 * packet/hop counts are capped, and a wall-clock deadline kills any overrun.
 *
 * Shared by both backends (compiled into host and device builds).
 */
#include "apmib.h"
#include "netvalidate.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/select.h>

/* Allow only hostname / IP characters. Anything that could reach a shell or
 * inject an option (`;`, `|`, `$`, backtick, space, leading '-', …) is rejected. */
static int target_ok(const char *t) {
  if (t == NULL || *t == 0) return 0;
  if (strlen(t) > 128) return 0;
  if (t[0] == '-') return 0;                 /* no option injection as the host arg */
  for (const char *p = t; *p; p++) {
    char c = *p;
    int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
             (c >= '0' && c <= '9') || c == '.' || c == ':' || c == '-' || c == '_';
    if (!ok) return 0;
  }
  /* A numeric-looking target must be a real address, not a failed DNS lookup
   * such as 256.256.256.256. Ordinary RFC hostnames remain supported. */
  return ont_valid_host_or_ip(t);
}

/* Async diagnostics. The old ont_diag() forked the tool then BLOCKED the single-threaded mongoose loop
 * in a select()/read() loop for up to 30s — during which no other client, connection or timer ran. This
 * splits it: ont_diag_start() spawns a DETACHED child that writes to DIAG_OUT and returns immediately;
 * ont_diag_poll() does a cheap non-blocking file read + reap. Mirrors the fw_upgrade start/poll model. */
#ifndef DIAG_OUT
#define DIAG_OUT      "/tmp/ont-diag.out"
#endif
#ifndef DIAG_DEADLINE
#define DIAG_DEADLINE 30
#endif
static pid_t g_diag_pid = -1;
static time_t g_diag_start = 0;

/* Map tool -> bounded argv (no shell). Returns arg count, or -1 for an unknown tool. */
static int diag_argv(const char *tool, const char *target, char *argv[16]) {
  int n = 0;
  if (strcmp(tool, "ping") == 0) {
    argv[n++] = "ping";  argv[n++] = "-c"; argv[n++] = "4"; argv[n++] = "-W"; argv[n++] = "2";
  } else if (strcmp(tool, "ping6") == 0) {
    argv[n++] = "ping6"; argv[n++] = "-c"; argv[n++] = "4"; argv[n++] = "-W"; argv[n++] = "2";
  } else if (strcmp(tool, "traceroute") == 0) {
    argv[n++] = "traceroute"; argv[n++] = "-n"; argv[n++] = "-q"; argv[n++] = "1";
    argv[n++] = "-w"; argv[n++] = "1"; argv[n++] = "-m"; argv[n++] = "12";
  } else if (strcmp(tool, "traceroute6") == 0) {
    /* This image has no traceroute6 symlink/applet, but its BusyBox traceroute
     * accepts -6. Calling the missing name silently produced an empty result. */
    argv[n++] = "traceroute"; argv[n++] = "-6"; argv[n++] = "-n"; argv[n++] = "-q"; argv[n++] = "1";
    argv[n++] = "-w"; argv[n++] = "1"; argv[n++] = "-m"; argv[n++] = "12";
  } else return -1;
  argv[n++] = (char *) target;
  argv[n] = NULL;
  return n;
}

/* Start a diagnostic in a detached child (output -> DIAG_OUT). Returns 0 if started, -1 on bad input /
 * spawn failure. Non-blocking: the event loop is never held. Only one diag runs at a time. */
int ont_diag_start(const char *tool, const char *target) {
  if (!target_ok(target)) return -1;
  char *argv[16];
  if (diag_argv(tool, target, argv) < 0) return -1;
  if (g_diag_pid > 0) {
    int st;
    pid_t r = waitpid(g_diag_pid, &st, WNOHANG);
    if (r == 0 || (r < 0 && errno == EINTR)) return ONT_EBUSY;
    g_diag_pid = -1;
  }
  pid_t pid = fork();
  if (pid < 0) return -1;
  if (pid == 0) {
    setsid();
    signal(SIGALRM, SIG_DFL);
    alarm(DIAG_DEADLINE); /* stays armed across exec, even without client polling */
    int fd = open(DIAG_OUT, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); close(fd); }
    execvp(argv[0], argv);
    _exit(127);
  }
  g_diag_pid = pid; g_diag_start = time(NULL);
  return 0;
}

/* Non-blocking poll: sets *running (1 = tool still executing), copies the accumulated raw output into
 * out[outlen] (caller JSON-escapes). Reaps the child when done and SIGKILLs an overrun past DIAG_DEADLINE. */
int ont_diag_poll(char *out, size_t outlen, int *running) {
  if (out && outlen) out[0] = 0;
  int run = 0;
  if (g_diag_pid > 0) {
    int st; pid_t r = waitpid(g_diag_pid, &st, WNOHANG);
    if (r == 0) {
      run = 1;
      if (time(NULL) - g_diag_start >= DIAG_DEADLINE) {   /* hard cap, same as before but off-loop */
        kill(-g_diag_pid, SIGKILL); kill(g_diag_pid, SIGKILL); waitpid(g_diag_pid, &st, 0); g_diag_pid = -1; run = 0;
      }
    } else g_diag_pid = -1;   /* finished + reaped */
  }
  if (out && outlen) {
    int fd = open(DIAG_OUT, O_RDONLY);
    if (fd >= 0) { ssize_t k = read(fd, out, outlen - 1); if (k > 0) out[k] = 0; close(fd); }
  }
  if (running) *running = run;
  return 0;
}

/* Run argv[] with NO shell (fork + execvp), child stdio to /dev/null, bounded
 * wait. Returns the child exit status (0 = success), -1 on spawn/timeout.
 * Used for injection-safe config commands (omcicli / diag). */
/* Run argv[] (no shell), reaping the child once it exits or after deadline_secs.
 * deadline_secs <= 0 means WAIT FOREVER (no SIGKILL) -- required for firmware
 * flashing: erasing+writing ~3.8 MB of SPI NOR takes 60-180 s, far past the 15 s
 * default, and a SIGKILL mid-erase/mid-write leaves the inactive bank corrupt. */
int run_argv_timeout(char *const argv[], long deadline_secs) {
  pid_t pid = fork();
  if (pid < 0) return -1;
  if (pid == 0) {
    int dn = open("/dev/null", O_WRONLY);
    if (dn >= 0) { dup2(dn, 1); dup2(dn, 2); }
    execvp(argv[0], argv);
    _exit(127);
  }
  time_t start = time(NULL);
  for (;;) {
    int st;
    pid_t r = waitpid(pid, &st, WNOHANG);
    if (r == pid) return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    if (r < 0) return -1;
    if (deadline_secs > 0 && time(NULL) - start >= deadline_secs) {
      kill(pid, SIGKILL); waitpid(pid, &st, 0); return -1;
    }
    usleep(100000);
  }
}

/* Default runner: 15 s deadline (fine for quick scripts; NOT for fw flashing). */
int run_argv(char *const argv[]) { return run_argv_timeout(argv, 15); }
