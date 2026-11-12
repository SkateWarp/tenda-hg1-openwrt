#include "netvalidate.h"

#include <arpa/inet.h>
#include <limits.h>
#include <string.h>

int ont_parse_uint(const char *text, unsigned long min_value,
                   unsigned long max_value, unsigned long *value) {
  unsigned long parsed = 0;
  if (!text || !text[0] || min_value > max_value) return 0;
  for (const unsigned char *p = (const unsigned char *) text; *p; p++) {
    unsigned long digit;
    if (*p < '0' || *p > '9') return 0;
    digit = (unsigned long) (*p - '0');
    if (parsed > max_value / 10UL ||
        (parsed == max_value / 10UL && digit > max_value % 10UL)) return 0;
    parsed = parsed * 10UL + digit;
  }
  if (parsed < min_value || parsed > max_value) return 0;
  if (value) *value = parsed;
  return 1;
}

int ont_parse_ipv4(const char *text, unsigned char address[4]) {
  const unsigned char *p = (const unsigned char *) text;
  unsigned char parsed[4];
  if (!p || !*p) return 0;
  for (int part = 0; part < 4; part++) {
    unsigned int value = 0, digits = 0;
    while (*p >= '0' && *p <= '9') {
      value = value * 10U + (unsigned int) (*p - '0');
      if (value > 255U || ++digits > 3U) return 0;
      p++;
    }
    if (!digits) return 0;
    parsed[part] = (unsigned char) value;
    if (part < 3) {
      if (*p != '.') return 0;
      p++;
    } else if (*p != 0) {
      return 0;
    }
  }
  if (address) memcpy(address, parsed, sizeof parsed);
  return 1;
}

int ont_ipv4_mask_prefix(const char *text, int allow_zero,
                         unsigned char *prefix, unsigned char mask[4]) {
  unsigned char parsed[4];
  unsigned int count = 0;
  int saw_zero = 0;
  if (!ont_parse_ipv4(text, parsed)) return 0;
  for (int byte = 0; byte < 4; byte++) {
    for (int bit = 7; bit >= 0; bit--) {
      int one = (parsed[byte] >> bit) & 1;
      if (one && saw_zero) return 0;
      if (one) count++;
      else saw_zero = 1;
    }
  }
  if (!allow_zero && count == 0) return 0;
  if (prefix) *prefix = (unsigned char) count;
  if (mask) memcpy(mask, parsed, sizeof parsed);
  return 1;
}

int ont_ipv4_compare(const unsigned char left[4], const unsigned char right[4]) {
  return memcmp(left, right, 4);
}

int ont_ipv4_is_zero(const unsigned char address[4]) {
  return address && !(address[0] | address[1] | address[2] | address[3]);
}

int ont_ipv4_is_unicast(const unsigned char address[4]) {
  if (!address || ont_ipv4_is_zero(address)) return 0;
  if (address[0] == 0 || address[0] == 127 || address[0] >= 224) return 0;
  return !(address[0] == 255 && address[1] == 255 &&
           address[2] == 255 && address[3] == 255);
}

int ont_parse_ipv6(const char *text, unsigned char address[16]) {
  unsigned char parsed[16];
  if (!text || !text[0] || strchr(text, '%') ||
      inet_pton(AF_INET6, text, parsed) != 1) return 0;
  if (address) memcpy(address, parsed, sizeof parsed);
  return 1;
}

int ont_ipv6_compare(const unsigned char left[16], const unsigned char right[16]) {
  return memcmp(left, right, 16);
}

int ont_ipv6_same_prefix(const unsigned char left[16], const unsigned char right[16],
                         unsigned int prefix) {
  unsigned int bytes, bits;
  unsigned char mask;
  if (!left || !right || prefix > 128U) return 0;
  bytes = prefix / 8U;
  bits = prefix % 8U;
  if (bytes && memcmp(left, right, bytes) != 0) return 0;
  if (!bits) return 1;
  mask = (unsigned char) (0xffU << (8U - bits));
  return (left[bytes] & mask) == (right[bytes] & mask);
}

static int hex_value(unsigned char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

int ont_parse_mac(const char *text, unsigned char address[6]) {
  unsigned char parsed[6];
  const unsigned char *p = (const unsigned char *) text;
  if (!p) return 0;
  for (int part = 0; part < 6; part++) {
    int high = hex_value(p[0]), low = hex_value(p[1]);
    if (high < 0 || low < 0) return 0;
    parsed[part] = (unsigned char) ((high << 4) | low);
    p += 2;
    if (part < 5) {
      if (*p != ':') return 0;
      p++;
    } else if (*p != 0) {
      return 0;
    }
  }
  if (address) memcpy(address, parsed, sizeof parsed);
  return 1;
}

int ont_valid_hostname(const char *text) {
  size_t length, label_length = 0;
  unsigned char first = 0, previous = 0;
  if (!text || !(length = strlen(text)) || length > 253U) return 0;
  if (text[length - 1] == '.') length--;
  if (!length) return 0;
  for (size_t i = 0; i < length; i++) {
    unsigned char c = (unsigned char) text[i];
    int alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    int digit = c >= '0' && c <= '9';
    if (c == '.') {
      if (!label_length || previous == '-') return 0;
      label_length = 0; first = previous = 0;
      continue;
    }
    if (!alpha && !digit && c != '-') return 0;
    if (!label_length) {
      first = c;
      if (c == '-') return 0;
    }
    if (++label_length > 63U) return 0;
    previous = c;
  }
  return label_length && first != '-' && previous != '-';
}

int ont_valid_host_or_ip(const char *text) {
  int numeric_ipv4 = 1;
  unsigned char address[16];
  if (!text || !text[0]) return 0;
  if (strchr(text, ':')) return ont_parse_ipv6(text, address);
  for (const unsigned char *p = (const unsigned char *) text; *p; p++) {
    if ((*p < '0' || *p > '9') && *p != '.') { numeric_ipv4 = 0; break; }
  }
  if (numeric_ipv4) return ont_parse_ipv4(text, address);
  return ont_valid_hostname(text);
}
