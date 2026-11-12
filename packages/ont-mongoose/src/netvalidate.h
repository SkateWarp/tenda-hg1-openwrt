#ifndef ONT_NETVALIDATE_H
#define ONT_NETVALIDATE_H

#include <stddef.h>

int ont_parse_uint(const char *text, unsigned long min_value,
                   unsigned long max_value, unsigned long *value);
int ont_parse_ipv4(const char *text, unsigned char address[4]);
int ont_ipv4_mask_prefix(const char *text, int allow_zero,
                         unsigned char *prefix, unsigned char mask[4]);
int ont_ipv4_compare(const unsigned char left[4], const unsigned char right[4]);
int ont_ipv4_is_zero(const unsigned char address[4]);
int ont_ipv4_is_unicast(const unsigned char address[4]);
int ont_parse_ipv6(const char *text, unsigned char address[16]);
int ont_ipv6_compare(const unsigned char left[16], const unsigned char right[16]);
int ont_ipv6_same_prefix(const unsigned char left[16], const unsigned char right[16],
                         unsigned int prefix);
int ont_parse_mac(const char *text, unsigned char address[6]);
int ont_valid_hostname(const char *text);
int ont_valid_host_or_ip(const char *text);

#endif
