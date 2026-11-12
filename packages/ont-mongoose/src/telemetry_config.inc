/* Portable telemetry logic retained from the user firmware. */
static const char *telemetry_conf_key(const char *key) {
  if (strncmp(key, "telemetry.", 10) != 0) return NULL;
  const char *s = key + 10;
  if (!strcmp(s, "enabled")) return "ENABLED";
  if (!strcmp(s, "host"))      return "HOST";
  if (!strcmp(s, "port"))      return "PORT";
  if (!strcmp(s, "path"))      return "RUTA";
  if (!strcmp(s, "sn"))        return "SN";
  if (!strcmp(s, "poll"))      return "POLL";
  if (!strcmp(s, "heartbeat")) return "HEARTBEAT";
  if (!strcmp(s, "mingap"))    return "MIN_GAP";
  if (!strcmp(s, "timeout"))   return "TIMEOUT";
  if (!strcmp(s, "fieldmap"))  return "FIELD_MAP";
  if (!strcmp(s, "group1"))    return "GROUP1";
  if (!strcmp(s, "group2"))    return "GROUP2";
  if (!strcmp(s, "group3"))    return "GROUP3";
  if (!strcmp(s, "transport")) return "TRANSPORT";
  if (!strcmp(s, "mqtt_host")) return "MQTT_HOST";
  if (!strcmp(s, "mqtt_port")) return "MQTT_PORT";
  if (!strcmp(s, "mqtt_client")) return "MQTT_CLIENT";
  if (!strcmp(s, "mqtt_user")) return "MQTT_USER";
  if (!strcmp(s, "mqtt_pass")) return "MQTT_PASS";
  if (!strcmp(s, "mqtt_qos")) return "MQTT_QOS";
  if (!strcmp(s, "mqtt_keepalive")) return "MQTT_KEEPALIVE";
  if (!strcmp(s, "mqtt_retain")) return "MQTT_RETAIN";
  if (!strcmp(s, "topic_mode")) return "TOPIC_MODE";
  if (!strcmp(s, "streammap")) return "STREAM_MAP";
  if (!strcmp(s, "topic_single")) return "TOPIC_SINGLE";
  if (!strcmp(s, "topic_snapshot")) return "TOPIC_SNAPSHOT";
  if (!strcmp(s, "topic_alarm_state")) return "TOPIC_ALARM_STATE";
  if (!strcmp(s, "topic_alarm_event")) return "TOPIC_ALARM_EVENT";
  if (!strcmp(s, "topic_availability")) return "TOPIC_AVAILABILITY";
  if (!strcmp(s, "topic_inventory")) return "TOPIC_INVENTORY";
  return NULL;
}
static int telemetry_map_valid(const char *s) {
  if (!s || strlen(s) != ONT_TLM_FIELD_COUNT) return 0;
  for (int i = 0; i < ONT_TLM_FIELD_COUNT; i++) if (s[i] < '0' || s[i] > '4') return 0;
  return 1;
}
/* The five retired PON error/pause fields occupied the tail of the historical
 * 25-slot map. Preserve the first 20 selections from both legacy layouts and
 * initialize every newly added diagnostic field to "off". */
static int telemetry_map_normalize(const char *src, char out[ONT_TLM_FIELD_COUNT + 1]) {
  size_t n = src ? strlen(src) : 0;
  if (n != ONT_TLM_FIELD_COUNT && n != 20 && n != 25) return 0;
  for (size_t i = 0; i < n; i++) if (src[i] < '0' || src[i] > '4') return 0;
  memset(out, '0', ONT_TLM_FIELD_COUNT);
  memcpy(out, src, n == ONT_TLM_FIELD_COUNT ? n : 20);
  out[ONT_TLM_FIELD_COUNT] = 0;
  return 1;
}
static int telemetry_group_valid(const char *s) {
  size_t n = s ? strlen(s) : 0;
  if (n < 1 || n >= ONT_TLM_GROUP_KEY_LEN) return 0;
  if (!((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z') || s[0] == '_')) return 0;
  for (size_t i = 1; i < n; i++)
    if (!((s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= 'a' && s[i] <= 'z') ||
          (s[i] >= '0' && s[i] <= '9') || s[i] == '_' || s[i] == '-')) return 0;
  return 1;
}
static int telemetry_plain_text_valid(const char *s, size_t maxlen) {
  size_t n = s ? strlen(s) : 0;
  if (n > maxlen) return 0;
  for (size_t i = 0; i < n; i++) {
    unsigned char c = (unsigned char) s[i];
    if (c < 0x20 || c > 0x7e) return 0;
  }
  return 1;
}
static int telemetry_stream_map_valid(const char *s) {
  if (!s || strlen(s) != ONT_TLM_STREAM_COUNT) return 0;
  int any = 0;
  for (int i = 0; i < ONT_TLM_STREAM_COUNT; i++) {
    if (s[i] != '0' && s[i] != '1') return 0;
    if (s[i] == '1') any = 1;
  }
  return any;
}
static int telemetry_topic_valid(const char *s) {
  size_t n = s ? strlen(s) : 0;
  if (n < 1 || n >= ONT_TLM_TOPIC_LEN) return 0;
  for (size_t i = 0; i < n; i++) {
    unsigned char c = (unsigned char) s[i];
    if (c < 0x20 || c > 0x7e || c == '+' || c == '#') return 0;
    if (c == '{') {
      const char *p = s + i;
      const char *v = !strncmp(p, "{station_id}", 12) ? "{station_id}"
                    : !strncmp(p, "{hostname}", 10) ? "{hostname}"
                    : !strncmp(p, "{kind}", 6) ? "{kind}" : NULL;
      if (!v) return 0;
      i += strlen(v) - 1;
    } else if (c == '}') return 0;
  }
  return 1;
}
static int telemetry_topic_runtime_valid(const char *s, const char *station,
                                         const char *hostname, const char *kind) {
  size_t used = 0;
  while (*s) {
    const char *value = NULL; size_t token = 0;
    if (!strncmp(s, "{station_id}", 12)) { value = station; token = 12; }
    else if (!strncmp(s, "{hostname}", 10)) { value = hostname; token = 10; }
    else if (!strncmp(s, "{kind}", 6)) { value = kind; token = 6; }
    if (value) {
      for (const unsigned char *p = (const unsigned char *) value; *p; p++)
        if (*p < 0x20 || *p > 0x7e || *p == '+' || *p == '#') return 0;
      used += strlen(value); s += token;
    } else {
      used++; s++;
    }
    if (used > 255) return 0;
  }
  return used > 0;
}
static int telemetry_conf_get(const char *ckey, char *out, size_t outlen) {
  if (outlen) out[0] = 0;
  int found = 0;
  FILE *f = fopen(TELEMETRY_CONF, "r");
  if (f != NULL) {
    char line[256]; size_t klen = strlen(ckey);
    while (fgets(line, sizeof line, f)) {
      if (strncmp(line, ckey, klen) == 0 && line[klen] == '=') {
        const char *v = line + klen + 1;
        size_t n = strcspn(v, "\r\n");
        if (n >= outlen) n = outlen ? outlen - 1 : 0;
        memcpy(out, v, n); out[n] = 0; found = 1; break;
      }
    }
    fclose(f);
  }
  if (strcmp(ckey, "FIELD_MAP") == 0 && out[0]) {
    char normalized[ONT_TLM_FIELD_COUNT + 1];
    if (telemetry_map_normalize(out, normalized))
      snprintf(out, outlen, "%s", normalized);
    else out[0] = 0;
  }
  if (out[0] == 0 && strcmp(ckey, "ENABLED") == 0) {
    snprintf(out, outlen, "0"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "HOST") == 0) {
    snprintf(out, outlen, "192.168.1.2"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "PORT") == 0) {
    snprintf(out, outlen, "9999"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "RUTA") == 0) {
    snprintf(out, outlen, "/"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "POLL") == 0) {
    snprintf(out, outlen, "10"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "HEARTBEAT") == 0) {
    snprintf(out, outlen, "60"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "TRANSPORT") == 0) {
    snprintf(out, outlen, "http"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "MQTT_HOST") == 0) {
    snprintf(out, outlen, "192.168.1.2"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "MQTT_PORT") == 0) {
    snprintf(out, outlen, "1883"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "MQTT_QOS") == 0) {
    snprintf(out, outlen, "0"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "MQTT_KEEPALIVE") == 0) {
    snprintf(out, outlen, "60"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "MQTT_RETAIN") == 0) {
    snprintf(out, outlen, "1"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "TOPIC_MODE") == 0) {
    snprintf(out, outlen, "separate"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "STREAM_MAP") == 0) {
    snprintf(out, outlen, "11111"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "TOPIC_SINGLE") == 0) {
    snprintf(out, outlen, "openpon/{station_id}/{kind}"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "TOPIC_SNAPSHOT") == 0) {
    snprintf(out, outlen, "openpon/{station_id}/telemetry"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "TOPIC_ALARM_STATE") == 0) {
    snprintf(out, outlen, "openpon/{station_id}/alarm-state"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "TOPIC_ALARM_EVENT") == 0) {
    snprintf(out, outlen, "openpon/{station_id}/alarm-event"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "TOPIC_AVAILABILITY") == 0) {
    snprintf(out, outlen, "openpon/{station_id}/availability"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "TOPIC_INVENTORY") == 0) {
    snprintf(out, outlen, "openpon/{station_id}/inventory"); found = 1;
  }
  /* Station ID defaults to the device's real GPON serial (e.g. ZRV100000001) when unset */
  if (out[0] == 0 && strcmp(ckey, "SN") == 0) {
    char sn[40] = {0};
    if (factory_sn(sn, sizeof sn) && sn[0]) { snprintf(out, outlen, "%s", sn); found = 1; }
  }
  if (out[0] == 0 && strcmp(ckey, "FIELD_MAP") == 0) {
    snprintf(out, outlen, "%s", ONT_TLM_DEFAULT_MAP); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "GROUP1") == 0) {
    snprintf(out, outlen, "optical"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "GROUP2") == 0) {
    snprintf(out, outlen, "system"); found = 1;
  } else if (out[0] == 0 && strcmp(ckey, "GROUP3") == 0) {
    snprintf(out, outlen, "pon"); found = 1;
  }
  return found;
}
static int telemetry_conf_set(const char *ckey, const char *val) {
  if (val == NULL) return -1;
  if (!strcmp(ckey, "ENABLED")) {
    if (strcmp(val, "0") && strcmp(val, "1")) return -1;
  } else if (!strcmp(ckey, "SN")) {
    if (val[0] && !safe_token(val, 63)) return -1;  /* blank means use the GPON serial */
  } else if (!strcmp(ckey, "HOST")) {
    unsigned char ip[4];
    if (!ont_parse_ipv4(val, ip) || !ont_ipv4_is_unicast(ip)) return -1;
  } else if (!strcmp(ckey, "RUTA")) {
    if (val[0] != '/' || strlen(val) >= 96 || strpbrk(val, " \t\r\n")) return -1;
  } else if (!strcmp(ckey, "PORT") || !strcmp(ckey, "POLL") || !strcmp(ckey, "HEARTBEAT")) {
    unsigned long n = 0;
    unsigned long max = !strcmp(ckey, "PORT") ? 65535UL : !strcmp(ckey, "POLL") ? 3600UL : 86400UL;
    if (!ont_parse_uint(val, 1, max, &n)) return -1;
  } else if (!strcmp(ckey, "FIELD_MAP")) {
    if (!telemetry_map_valid(val)) return -1;
  } else if (!strcmp(ckey, "GROUP1") || !strcmp(ckey, "GROUP2") || !strcmp(ckey, "GROUP3")) {
    if (!telemetry_group_valid(val)) return -1;
  } else if (!strcmp(ckey, "TRANSPORT")) {
    if (strcmp(val, "http") && strcmp(val, "mqtt")) return -1;
  } else if (!strcmp(ckey, "MQTT_HOST")) {
    if (strchr(val, ':') || strlen(val) >= 64 || !ont_valid_host_or_ip(val)) return -1;
  } else if (!strcmp(ckey, "MQTT_PORT")) {
    unsigned long n = 0; if (!ont_parse_uint(val, 1, 65535, &n)) return -1;
  } else if (!strcmp(ckey, "MQTT_QOS")) {
    unsigned long n = 0; if (!ont_parse_uint(val, 0, 1, &n)) return -1;
  } else if (!strcmp(ckey, "MQTT_KEEPALIVE")) {
    unsigned long n = 0; if (!ont_parse_uint(val, 15, 3600, &n)) return -1;
  } else if (!strcmp(ckey, "MQTT_RETAIN")) {
    if (strcmp(val, "0") && strcmp(val, "1")) return -1;
  } else if (!strcmp(ckey, "TOPIC_MODE")) {
    if (strcmp(val, "separate") && strcmp(val, "single")) return -1;
  } else if (!strcmp(ckey, "STREAM_MAP")) {
    if (!telemetry_stream_map_valid(val)) return -1;
  } else if (!strncmp(ckey, "TOPIC_", 6)) {
    if (!telemetry_topic_valid(val)) return -1;
  } else if (!strcmp(ckey, "MQTT_CLIENT") || !strcmp(ckey, "MQTT_USER") ||
             !strcmp(ckey, "MQTT_PASS")) {
    if (!telemetry_plain_text_valid(val, 63)) return -1;
  } else if (!safe_token(val, 120)) return -1;
  char buf[4096]; size_t blen = 0, klen = strlen(ckey); int replaced = 0;
  FILE *f = fopen(TELEMETRY_CONF, "r");
  if (f != NULL) {
    char line[256];
    while (fgets(line, sizeof line, f) && blen < sizeof buf - 256) {
      if (strncmp(line, ckey, klen) == 0 && line[klen] == '=') {
        blen += (size_t) snprintf(buf + blen, sizeof buf - blen, "%s=%s\n", ckey, val); replaced = 1;
      } else {
        blen += (size_t) snprintf(buf + blen, sizeof buf - blen, "%s", line);
      }
    }
    fclose(f);
  }
  if (!replaced && blen < sizeof buf - 256)
    blen += (size_t) snprintf(buf + blen, sizeof buf - blen, "%s=%s\n", ckey, val);
  char tmp[96]; snprintf(tmp, sizeof tmp, "%s.tmp.%ld", TELEMETRY_CONF, (long) getpid());
  f = fopen(tmp, "w");
  if (f == NULL) return -1;
  int ok = fwrite(buf, 1, blen, f) == blen && fflush(f) == 0 && fsync(fileno(f)) == 0;
  if (fclose(f) != 0) ok = 0;
  chmod(tmp, 0600);
  if (!ok || rename(tmp, TELEMETRY_CONF) != 0) { unlink(tmp); return -1; }
  if (!strcmp(ckey, "FIELD_MAP") || !strcmp(ckey, "STREAM_MAP") ||
      !strcmp(ckey, "TRANSPORT")) unlink("/tmp/.st_gpon_diag");
  return 0;
}

static int telemetry_delivery_line(const char *line) {
  static const char *const keys[] = {
    "HOST", "PORT", "RUTA", "SN", "POLL", "HEARTBEAT", "TRANSPORT",
    "MQTT_HOST", "MQTT_PORT", "MQTT_CLIENT", "MQTT_USER", "MQTT_PASS",
    "MQTT_QOS", "MQTT_KEEPALIVE", "MQTT_RETAIN", "TOPIC_MODE", "STREAM_MAP",
    "TOPIC_SINGLE", "TOPIC_SNAPSHOT", "TOPIC_ALARM_STATE", "TOPIC_ALARM_EVENT",
    "TOPIC_AVAILABILITY", "TOPIC_INVENTORY"
  };
  for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
    size_t n = strlen(keys[i]);
    if (!strncmp(line, keys[i], n) && line[n] == '=') return 1;
  }
  return 0;
}

/* Persist the complete delivery configuration in one rename transaction. The
 * UI changes many related MQTT fields at once; one fsync avoids a burst of
 * JFFS2 writes and cannot leave a half-old topic/credential set after power loss. */
int ont_telemetry_delivery_set(const struct ont_telemetry_cfg *cfg) {
  if (!cfg || (strcmp(cfg->transport, "http") && strcmp(cfg->transport, "mqtt")))
    return -1;
  unsigned char ip[4];
  if (!ont_parse_ipv4(cfg->host, ip) || !ont_ipv4_is_unicast(ip) ||
      cfg->port < 1 || cfg->port > 65535 ||
      cfg->path[0] != '/' || strlen(cfg->path) >= sizeof cfg->path ||
      strpbrk(cfg->path, " \t\r\n") ||
      (cfg->station_id[0] && !safe_token(cfg->station_id, 63)) ||
      cfg->poll < 1 || cfg->poll > 3600 ||
      cfg->heartbeat < 1 || cfg->heartbeat > 86400 ||
      strchr(cfg->mqtt_host, ':') || strlen(cfg->mqtt_host) >= sizeof cfg->mqtt_host ||
      !ont_valid_host_or_ip(cfg->mqtt_host) ||
      cfg->mqtt_port < 1 || cfg->mqtt_port > 65535 ||
      (cfg->mqtt_qos != 0 && cfg->mqtt_qos != 1) ||
      cfg->mqtt_keepalive < 15 || cfg->mqtt_keepalive > 3600 ||
      (cfg->mqtt_retain != 0 && cfg->mqtt_retain != 1) ||
      !telemetry_plain_text_valid(cfg->mqtt_client, 63) ||
      !telemetry_plain_text_valid(cfg->mqtt_user, 63) ||
      !telemetry_plain_text_valid(cfg->mqtt_pass, 63) ||
      !telemetry_stream_map_valid(cfg->stream_map) ||
      !telemetry_topic_valid(cfg->topic_single))
    return -1;
  for (int i = 0; i < ONT_TLM_STREAM_COUNT; i++)
    if (!telemetry_topic_valid(cfg->topic[i])) return -1;
  if (!strcmp(cfg->transport, "mqtt")) {
    static const char *const kinds[ONT_TLM_STREAM_COUNT] = {
      "telemetry", "alarm-state", "alarm-event", "availability", "inventory"
    };
    char station[64] = {0}, hostname[64] = {0};
    snprintf(station, sizeof station, "%s", cfg->station_id);
    if (!station[0]) factory_sn(station, sizeof station);
    FILE *hf = fopen("/proc/sys/kernel/hostname", "r");
    if (hf) {
      if (fgets(hostname, sizeof hostname, hf)) hostname[strcspn(hostname, "\r\n")] = 0;
      fclose(hf);
    }
    if (!hostname[0]) gethostname(hostname, sizeof hostname);
    if (!hostname[0]) snprintf(hostname, sizeof hostname, "ZRV1");
    for (int i = 0; i < ONT_TLM_STREAM_COUNT; i++) {
      const char *topic = cfg->topic_mode_single ? cfg->topic_single : cfg->topic[i];
      if (!telemetry_topic_runtime_valid(topic, station, hostname, kinds[i])) return -1;
    }
  }

  char tmp[96]; snprintf(tmp, sizeof tmp, "%s.tmp.%ld", TELEMETRY_CONF, (long) getpid());
  FILE *in = fopen(TELEMETRY_CONF, "r");
  FILE *out = fopen(tmp, "w");
  if (!out) { if (in) fclose(in); return -1; }
  int ok = 1;
  if (in) {
    char line[256];
    while (fgets(line, sizeof line, in)) {
      if (telemetry_delivery_line(line)) continue;
      if (fputs(line, out) < 0) { ok = 0; break; }
    }
    if (ferror(in)) ok = 0;
    fclose(in);
  }
  if (ok && fprintf(out,
      "HOST=%s\nPORT=%d\nRUTA=%s\nSN=%s\nPOLL=%d\nHEARTBEAT=%d\n"
      "TRANSPORT=%s\nMQTT_HOST=%s\nMQTT_PORT=%d\nMQTT_CLIENT=%s\n"
      "MQTT_USER=%s\nMQTT_PASS=%s\nMQTT_QOS=%d\nMQTT_KEEPALIVE=%d\n"
      "MQTT_RETAIN=%d\nTOPIC_MODE=%s\nSTREAM_MAP=%s\nTOPIC_SINGLE=%s\n"
      "TOPIC_SNAPSHOT=%s\nTOPIC_ALARM_STATE=%s\nTOPIC_ALARM_EVENT=%s\n"
      "TOPIC_AVAILABILITY=%s\nTOPIC_INVENTORY=%s\n",
      cfg->host, cfg->port, cfg->path, cfg->station_id, cfg->poll, cfg->heartbeat,
      cfg->transport, cfg->mqtt_host, cfg->mqtt_port, cfg->mqtt_client,
      cfg->mqtt_user, cfg->mqtt_pass, cfg->mqtt_qos, cfg->mqtt_keepalive,
      cfg->mqtt_retain, cfg->topic_mode_single ? "single" : "separate",
      cfg->stream_map, cfg->topic_single, cfg->topic[ONT_TLM_STREAM_SNAPSHOT],
      cfg->topic[ONT_TLM_STREAM_ALARM_STATE], cfg->topic[ONT_TLM_STREAM_ALARM_EVENT],
      cfg->topic[ONT_TLM_STREAM_AVAILABILITY], cfg->topic[ONT_TLM_STREAM_INVENTORY]) < 0)
    ok = 0;
  if (ok && fflush(out) != 0) ok = 0;
  if (ok && fsync(fileno(out)) != 0) ok = 0;
  if (fclose(out) != 0) ok = 0;
  if (chmod(tmp, 0600) != 0) ok = 0;
  if (!ok || rename(tmp, TELEMETRY_CONF) != 0) { unlink(tmp); return -1; }
  unlink("/tmp/.st_gpon_diag");
  return 0;
}

/* Persist the payload map and all three group names as one transaction. Besides
 * reducing four JFFS2 rewrites/fsyncs to one, this prevents a reset between writes
 * from pairing a new field map with stale JSON group names. */
int ont_telemetry_payload_set(const char *field_map, const char *group1,
                              const char *group2, const char *group3) {
  if (!telemetry_map_valid(field_map) || !telemetry_group_valid(group1) ||
      !telemetry_group_valid(group2) || !telemetry_group_valid(group3) ||
      strcmp(group1, group2) == 0 || strcmp(group1, group3) == 0 || strcmp(group2, group3) == 0)
    return -1;
  char tmp[96]; snprintf(tmp, sizeof tmp, "%s.tmp.%ld", TELEMETRY_CONF, (long) getpid());
  FILE *in = fopen(TELEMETRY_CONF, "r");
  FILE *out = fopen(tmp, "w");
  if (!out) { if (in) fclose(in); return -1; }
  int ok = 1;
  if (in) {
    char line[256];
    while (fgets(line, sizeof line, in)) {
      if (strncmp(line, "FIELD_MAP=", 10) == 0 || strncmp(line, "GROUP1=", 7) == 0 ||
          strncmp(line, "GROUP2=", 7) == 0 || strncmp(line, "GROUP3=", 7) == 0) continue;
      if (fputs(line, out) < 0) { ok = 0; break; }
    }
    if (ferror(in)) ok = 0;
    fclose(in);
  }
  if (ok && fprintf(out, "FIELD_MAP=%s\nGROUP1=%s\nGROUP2=%s\nGROUP3=%s\n",
                    field_map, group1, group2, group3) < 0) ok = 0;
  if (ok && fflush(out) != 0) ok = 0;
  if (ok && fsync(fileno(out)) != 0) ok = 0;
  if (fclose(out) != 0) ok = 0;
  if (chmod(tmp, 0600) != 0) ok = 0;
  if (!ok || rename(tmp, TELEMETRY_CONF) != 0) { unlink(tmp); return -1; }
  unlink("/tmp/.st_gpon_diag");   /* the selected raw-counter set changed */
  return 0;
}




/* Read every telemetry option in one pass. This runs in both the HTTP process
 * and opticald, so defaults are installed before the file is opened and a
 * partially-written/manual config can never produce an invalid field map. */
int ont_telemetry_config(struct ont_telemetry_cfg *cfg) {
  if (!cfg) return -1;
  memset(cfg, 0, sizeof *cfg);
  snprintf(cfg->host, sizeof cfg->host, "192.168.1.2");
  cfg->port = 9999;
  snprintf(cfg->path, sizeof cfg->path, "/");
  cfg->poll = 10; cfg->heartbeat = 60;
  snprintf(cfg->field_map, sizeof cfg->field_map, "%s", ONT_TLM_DEFAULT_MAP);
  snprintf(cfg->group[0], sizeof cfg->group[0], "optical");
  snprintf(cfg->group[1], sizeof cfg->group[1], "system");
  snprintf(cfg->group[2], sizeof cfg->group[2], "pon");
  snprintf(cfg->transport, sizeof cfg->transport, "http");
  snprintf(cfg->mqtt_host, sizeof cfg->mqtt_host, "192.168.1.2");
  cfg->mqtt_port = 1883; cfg->mqtt_keepalive = 60; cfg->mqtt_retain = 1;
  snprintf(cfg->stream_map, sizeof cfg->stream_map, "11111");
  snprintf(cfg->topic_single, sizeof cfg->topic_single, "openpon/{station_id}/{kind}");
  snprintf(cfg->topic[ONT_TLM_STREAM_SNAPSHOT], ONT_TLM_TOPIC_LEN,
           "openpon/{station_id}/telemetry");
  snprintf(cfg->topic[ONT_TLM_STREAM_ALARM_STATE], ONT_TLM_TOPIC_LEN,
           "openpon/{station_id}/alarm-state");
  snprintf(cfg->topic[ONT_TLM_STREAM_ALARM_EVENT], ONT_TLM_TOPIC_LEN,
           "openpon/{station_id}/alarm-event");
  snprintf(cfg->topic[ONT_TLM_STREAM_AVAILABILITY], ONT_TLM_TOPIC_LEN,
           "openpon/{station_id}/availability");
  snprintf(cfg->topic[ONT_TLM_STREAM_INVENTORY], ONT_TLM_TOPIC_LEN,
           "openpon/{station_id}/inventory");
  /* SINGLE PASS: this runs on the 1s telemetry timer AND every opticald cycle, so the old 5x
   * fopen(TELEMETRY_CONF) (one per key) was 5 opens/sec for nothing when telemetry is off. Open once,
   * fill every requested field in one scan. */
  FILE *f = fopen(TELEMETRY_CONF, "r");
  if (f == NULL) goto station_fallback;
  char line[256];
  while (fgets(line, sizeof line, f)) {
    const char *eq = strchr(line, '=');
    if (eq == NULL) continue;
    size_t klen = (size_t)(eq - line);
    const char *v = eq + 1; size_t vn = strcspn(v, "\r\n");
    #define TLM_MATCH(K) (klen == strlen(K) && strncmp(line, K, klen) == 0)
    #define TLM_COPY(DST) do { size_t n = vn < sizeof(DST)-1 ? vn : sizeof(DST)-1; memcpy((DST), v, n); (DST)[n]=0; } while (0)
    if (TLM_MATCH("HOST")) { TLM_COPY(cfg->host); }
    else if (TLM_MATCH("RUTA")) { TLM_COPY(cfg->path); }
    else if (TLM_MATCH("SN")) { TLM_COPY(cfg->station_id); }
    else if (TLM_MATCH("PORT")) { cfg->port = atoi(v); }
    else if (TLM_MATCH("POLL")) { cfg->poll = atoi(v); }
    else if (TLM_MATCH("HEARTBEAT")) { cfg->heartbeat = atoi(v); }
    else if (TLM_MATCH("ENABLED")) { cfg->enabled = (v[0] == '1'); }
    else if (TLM_MATCH("TRANSPORT")) {
      if ((vn == 4 && !strncmp(v, "http", 4)) || (vn == 4 && !strncmp(v, "mqtt", 4)))
        TLM_COPY(cfg->transport);
    }
    else if (TLM_MATCH("MQTT_HOST")) {
      char candidate[64]; TLM_COPY(candidate);
      if (!strchr(candidate, ':') && ont_valid_host_or_ip(candidate)) TLM_COPY(cfg->mqtt_host);
    }
    else if (TLM_MATCH("MQTT_CLIENT")) {
      char candidate[64]; TLM_COPY(candidate);
      if (telemetry_plain_text_valid(candidate, 63)) TLM_COPY(cfg->mqtt_client);
    }
    else if (TLM_MATCH("MQTT_USER")) {
      char candidate[64]; TLM_COPY(candidate);
      if (telemetry_plain_text_valid(candidate, 63)) TLM_COPY(cfg->mqtt_user);
    }
    else if (TLM_MATCH("MQTT_PASS")) {
      char candidate[64]; TLM_COPY(candidate);
      if (telemetry_plain_text_valid(candidate, 63)) TLM_COPY(cfg->mqtt_pass);
    }
    else if (TLM_MATCH("MQTT_PORT")) {
      int n = atoi(v); if (n >= 1 && n <= 65535) cfg->mqtt_port = n;
    }
    else if (TLM_MATCH("MQTT_QOS")) {
      int n = atoi(v); if (n == 0 || n == 1) cfg->mqtt_qos = n;
    }
    else if (TLM_MATCH("MQTT_KEEPALIVE")) {
      int n = atoi(v); if (n >= 15 && n <= 3600) cfg->mqtt_keepalive = n;
    }
    else if (TLM_MATCH("MQTT_RETAIN")) cfg->mqtt_retain = (v[0] == '1');
    else if (TLM_MATCH("TOPIC_MODE")) cfg->topic_mode_single = (vn == 6 && !strncmp(v, "single", 6));
    else if (TLM_MATCH("STREAM_MAP")) {
      char candidate[ONT_TLM_STREAM_COUNT + 1]; TLM_COPY(candidate);
      if (telemetry_stream_map_valid(candidate)) TLM_COPY(cfg->stream_map);
    }
    else if (TLM_MATCH("TOPIC_SINGLE")) {
      char candidate[ONT_TLM_TOPIC_LEN]; TLM_COPY(candidate);
      if (telemetry_topic_valid(candidate)) TLM_COPY(cfg->topic_single);
    }
    else if (TLM_MATCH("TOPIC_SNAPSHOT") || TLM_MATCH("TOPIC_ALARM_STATE") ||
             TLM_MATCH("TOPIC_ALARM_EVENT") || TLM_MATCH("TOPIC_AVAILABILITY") ||
             TLM_MATCH("TOPIC_INVENTORY")) {
      int ti = TLM_MATCH("TOPIC_SNAPSHOT") ? ONT_TLM_STREAM_SNAPSHOT
             : TLM_MATCH("TOPIC_ALARM_STATE") ? ONT_TLM_STREAM_ALARM_STATE
             : TLM_MATCH("TOPIC_ALARM_EVENT") ? ONT_TLM_STREAM_ALARM_EVENT
             : TLM_MATCH("TOPIC_AVAILABILITY") ? ONT_TLM_STREAM_AVAILABILITY
             : ONT_TLM_STREAM_INVENTORY;
      char candidate[ONT_TLM_TOPIC_LEN]; TLM_COPY(candidate);
      if (telemetry_topic_valid(candidate)) {
        size_t n = strlen(candidate);
        memcpy(cfg->topic[ti], candidate, n + 1);
      }
    }
    else if (TLM_MATCH("FIELD_MAP")) {
      char candidate[96], normalized[ONT_TLM_FIELD_COUNT + 1]; TLM_COPY(candidate);
      if (telemetry_map_normalize(candidate, normalized))
        snprintf(cfg->field_map, sizeof cfg->field_map, "%s", normalized);
    } else if (TLM_MATCH("GROUP1") || TLM_MATCH("GROUP2") || TLM_MATCH("GROUP3")) {
      int gi = line[5] - '1';
      char candidate[ONT_TLM_GROUP_KEY_LEN]; TLM_COPY(candidate);
      if (gi >= 0 && gi < ONT_TLM_GROUPS && telemetry_group_valid(candidate))
        snprintf(cfg->group[gi], sizeof cfg->group[gi], "%s", candidate);
    }
    #undef TLM_COPY
    #undef TLM_MATCH
  }
  fclose(f);
station_fallback:
  if (cfg->station_id[0] == 0) {
    char sn[40] = {0};
    if (factory_sn(sn, sizeof sn) && sn[0]) snprintf(cfg->station_id, sizeof cfg->station_id, "%s", sn);
  }
  return 0;
}

int ont_telemetry_target(int *enabled, char *host, int hlen, int *port,
                         char *path, int plen, int *poll,
                         char *station_id, int slen, int *heartbeat) {
  struct ont_telemetry_cfg cfg;
  if (ont_telemetry_config(&cfg) != 0) return -1;
  if (enabled) *enabled = cfg.enabled;
  if (port) *port = cfg.port;
  if (poll) *poll = cfg.poll;
  if (heartbeat) *heartbeat = cfg.heartbeat;
  if (host && hlen > 0) snprintf(host, (size_t) hlen, "%s", cfg.host);
  if (path && plen > 0) snprintf(path, (size_t) plen, "%s", cfg.path);
  if (station_id && slen > 0) snprintf(station_id, (size_t) slen, "%s", cfg.station_id);
  return 0;
}

