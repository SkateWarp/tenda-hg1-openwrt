/* Test-only shadow fixture. Never compiled into the OpenWrt package. */
#include <shadow.h>
#include <stdio.h>
#include <crypt.h>
#include <string.h>
struct spwd *fixture_getspnam(const char *user) {
  static struct spwd entry;
  static char hash[256];
  if (strcmp(user, "root") && strcmp(user, "ontuser")) return 0;
  snprintf(hash, sizeof hash, "%s", crypt("qualification-test-password", "$6$fixture$"));
  memset(&entry, 0, sizeof entry);
  entry.sp_namp = "root";
  entry.sp_pwdp = hash;
  return &entry;
}
