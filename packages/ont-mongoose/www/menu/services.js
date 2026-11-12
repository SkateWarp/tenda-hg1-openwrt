/* ===== "SERVICES" top-menu pages =====
 * Edit THIS file to add/change/remove pages under the "services" menu.
 * Each page is one ONT_PAGES.push({...}). Reload the browser after editing. */
window.ONT_PAGES = window.ONT_PAGES || [];

ONT_PAGES.push({
  "id": "svc-telemetry",
  "cat": "services",
  "title": "Push Telemetry",
  "poll": 5000,
  "desc": "Configure remote delivery and choose the JSON payload.",
  "sections": [
    {
      "kind": "telemetrydelivery",
      "title": "Delivery",
      "hint": "Choose HTTP or MQTT; the payload, station ID, and sampling schedule stay the same.",
      "sampleHostname": "ZRV1",
      "sharedFields": [
        {
          "label": "Station ID",
          "key": "telemetry.sn",
          "type": "text",
          "maxLength": 63,
          "placeholder": "blank = device GPON serial number",
          "default": "ZRV100000001"
        },
        {
          "label": "Sample interval (s)",
          "key": "telemetry.poll",
          "type": "number",
          "placeholder": "10",
          "min": 1,
          "max": 3600,
          "required": true,
          "default": "10"
        },
        {
          "label": "Heartbeat (s)",
          "key": "telemetry.heartbeat",
          "type": "number",
          "placeholder": "60",
          "min": 1,
          "max": 86400,
          "required": true,
          "default": "60"
        }
      ],
      "httpFields": [
        {
          "label": "Collector IP",
          "key": "telemetry.host",
          "type": "text",
          "placeholder": "192.168.1.2",
          "validate": "ipv4-unicast",
          "required": true,
          "default": "192.168.1.2"
        },
        {
          "label": "Port",
          "key": "telemetry.port",
          "type": "number",
          "placeholder": "9999",
          "min": 1,
          "max": 65535,
          "required": true,
          "default": "9999"
        },
        {
          "label": "Path",
          "key": "telemetry.path",
          "type": "text",
          "placeholder": "/",
          "validate": "path",
          "maxLength": 95,
          "required": true,
          "default": "/"
        }
      ],
      "mqttFields": [
        {
          "label": "Broker",
          "key": "telemetry.mqtt_host",
          "type": "text",
          "placeholder": "192.168.1.2",
          "validate": "host-or-ip",
          "required": true,
          "maxLength": 63,
          "default": "192.168.1.2"
        },
        {
          "label": "Port",
          "key": "telemetry.mqtt_port",
          "type": "number",
          "min": 1,
          "max": 65535,
          "required": true,
          "default": "1883"
        },
        {
          "label": "Client ID",
          "key": "telemetry.mqtt_client",
          "type": "text",
          "maxLength": 63,
          "placeholder": "blank = station ID",
          "default": ""
        },
        {
          "label": "Username",
          "key": "telemetry.mqtt_user",
          "type": "text",
          "maxLength": 63,
          "default": ""
        },
        {
          "label": "Password",
          "key": "telemetry.mqtt_pass",
          "type": "password",
          "maxLength": 63,
          "default": ""
        },
        {
          "label": "QoS",
          "key": "telemetry.mqtt_qos",
          "type": "select",
          "options": [
            ["0", "QoS 0"],
            ["1", "QoS 1"]
          ],
          "default": "0"
        },
        {
          "label": "Keepalive (s)",
          "key": "telemetry.mqtt_keepalive",
          "type": "number",
          "min": 15,
          "max": 3600,
          "required": true,
          "default": "60"
        }
      ],
      "mqttRetain": {
        "label": "Retain latest snapshot",
        "key": "telemetry.mqtt_retain",
        "type": "checkbox",
        "default": "1"
      },
      "topicMode": {
        "label": "Topic layout",
        "key": "telemetry.topic_mode",
        "type": "select",
        "options": [
          ["separate", "Separate topics"],
          ["single", "Single template"]
        ],
        "default": "separate"
      },
      "topicHint": "Choose routes here. Snapshot data is configured below. Variables: {station_id}, {hostname}, {kind}.",
      "singleTopic": {
        "label": "All streams",
        "key": "telemetry.topic_single",
        "kind": "telemetry",
        "default": "openpon/{station_id}/{kind}"
      },
      "streamMapKey": "telemetry.streammap",
      "defaultStreamMap": "11111",
      "topics": [
        {
          "label": "Snapshot",
          "description": "Configured in Snapshot payload",
          "key": "telemetry.topic_snapshot",
          "kind": "telemetry",
          "default": "openpon/{station_id}/telemetry"
        },
        {
          "label": "Alarm state",
          "description": "Current GPON alarms",
          "key": "telemetry.topic_alarm_state",
          "kind": "alarm-state",
          "default": "openpon/{station_id}/alarm-state"
        },
        {
          "label": "Alarm event",
          "description": "Alarm transitions",
          "key": "telemetry.topic_alarm_event",
          "kind": "alarm-event",
          "default": "openpon/{station_id}/alarm-event"
        },
        {
          "label": "Availability",
          "description": "Online and offline state",
          "key": "telemetry.topic_availability",
          "kind": "availability",
          "default": "openpon/{station_id}/availability"
        },
        {
          "label": "Inventory",
          "description": "Identity and version data",
          "key": "telemetry.topic_inventory",
          "kind": "inventory",
          "default": "openpon/{station_id}/inventory"
        }
      ]
    },
    {
      "kind": "status",
      "title": "Status",
      "span2": true,
      "wide": true,
      "group": "telemetry",
      "buttons": [
        {
          "statePath": "running",
          "inactiveLabel": "Start",
          "activeLabel": "Stop",
          "inactiveAction": "telemetry_start",
          "activeAction": "telemetry_stop",
          "dangerWhenActive": true
        },
        {
          "label": "Test push",
          "action": "telemetry_test"
        }
      ],
      "fields": [
        {
          "label": "Running",
          "path": "running",
          "fmt": "bool",
          "tag": true
        },
        {
          "label": "Last push",
          "path": "last_push"
        },
        {
          "label": "Transport",
          "path": "transport"
        },
        {
          "label": "Destination",
          "path": "target"
        },
        {
          "label": "Payload ID",
          "path": "sn"
        },
        {
          "label": "Sample / heartbeat",
          "path": "schedule"
        },
        {
          "label": "Selected fields",
          "path": "payload_fields",
          "fmt": "num"
        },
        {
          "label": "JSON groups",
          "path": "payload_groups",
          "fmt": "num"
        }
      ]
    },
    {
      "kind": "payloadmap",
      "title": "Snapshot payload",
      "hint": "Choose the data sent by HTTP or on the MQTT Snapshot stream. Omit a field, place it at the top level, or place it in a named JSON group. Unavailable readings are sent as null.",
      "defaultMap": "111111100000000000000000000000000000000000000000000000000000000000000",
      "sampleSn": "ZRV100000001",
      "sampleTs": 1783891200,
      "jsonGroups": [
        { "label": "JSON group 1", "key": "telemetry.group1", "value": "optical" },
        { "label": "JSON group 2", "key": "telemetry.group2", "value": "system" },
        { "label": "JSON group 3", "key": "telemetry.group3", "value": "pon" }
      ],
      "categories": [
        {
          "title": "PON link",
          "fields": [
            { "label": "Raw PON state", "key": "state_raw", "sample": 5 }
          ]
        },
        {
          "title": "Optical",
          "fields": [
            { "label": "Receive power", "key": "rx_dbm", "sample": -18.42 },
            { "label": "Transmit power", "key": "tx_dbm", "sample": 2.13 },
            { "label": "Temperature", "key": "temp_c", "sample": 41.6 },
            { "label": "Supply voltage", "key": "volt", "sample": 3.29 },
            { "label": "Laser bias", "key": "bias_ma", "sample": 8.7 },
            { "label": "Transceiver vendor", "key": "vendor", "sample": "GN25L95" }
          ]
        },
        {
          "title": "System",
          "fields": [
            { "label": "CPU usage", "key": "cpu_pct", "sample": 7 },
            { "label": "Uptime", "key": "uptime_s", "sample": 86420 },
            { "label": "Free memory", "key": "mem_free_kb", "sample": 41348 }
          ]
        },
        {
          "title": "PON traffic statistics",
          "wide": true,
          "hint": "Counters are sampled only when at least one field below is selected.",
          "fields": [
            { "label": "Bytes transmitted", "key": "bytes_tx", "sample": 2458000 },
            { "label": "Bytes received", "key": "bytes_rx", "sample": 7821000 },
            { "label": "Packets transmitted", "key": "packets_tx", "sample": 14582 },
            { "label": "Packets received", "key": "packets_rx", "sample": 32610 },
            { "label": "Unicast transmitted", "key": "unicast_tx", "sample": 13920 },
            { "label": "Unicast received", "key": "unicast_rx", "sample": 31040 },
            { "label": "Multicast transmitted", "key": "multicast_tx", "sample": 612 },
            { "label": "Multicast received", "key": "multicast_rx", "sample": 1420 },
            { "label": "Broadcast transmitted", "key": "broadcast_tx", "sample": 50 },
            { "label": "Broadcast received", "key": "broadcast_rx", "sample": 150 }
          ]
        },
        {
          "title": "GPON assignment",
          "fields": [
            { "label": "ONU ID", "key": "onu_id", "sample": 5 }
          ]
        },
        {
          "title": "GPON alarms",
          "wide": true,
          "hint": "Current alarm states. MQTT Alarm event publishes only transitions.",
          "fields": [
            { "label": "Loss of signal", "key": "alarm_los", "sample": 0 },
            { "label": "Loss of frame", "key": "alarm_lof", "sample": 0 },
            { "label": "Loss of GEM channel", "key": "alarm_lom", "sample": 0 },
            { "label": "Signal fail", "key": "alarm_sf", "sample": 0 },
            { "label": "Signal degrade", "key": "alarm_sd", "sample": 0 },
            { "label": "Transmit too long", "key": "alarm_tx_too_long", "sample": 0 },
            { "label": "Transmit mismatch", "key": "alarm_tx_mismatch", "sample": 0 }
          ]
        },
        {
          "title": "Activation",
          "fields": [
            { "label": "Serial number requests", "key": "activation_sn_requests", "sample": 4 },
            { "label": "Ranging requests", "key": "activation_ranging_requests", "sample": 2 }
          ]
        },
        {
          "title": "Downstream PLOAM",
          "fields": [
            { "label": "Messages received", "key": "ds_ploam_received", "sample": 18240 },
            { "label": "CRC errors", "key": "ds_ploam_crc_errors", "sample": 0 },
            { "label": "Messages processed", "key": "ds_ploam_processed", "sample": 18240 },
            { "label": "Overflow", "key": "ds_ploam_overflow", "sample": 0 },
            { "label": "Unknown messages", "key": "ds_ploam_unknown", "sample": 0 }
          ]
        },
        {
          "title": "Downstream bandwidth map",
          "fields": [
            { "label": "Maps received", "key": "ds_bwmap_received", "sample": 36480 },
            { "label": "CRC errors", "key": "ds_bwmap_crc_errors", "sample": 0 },
            { "label": "Overflow", "key": "ds_bwmap_overflow", "sample": 0 },
            { "label": "Invalid type 0", "key": "ds_bwmap_invalid_0", "sample": 0 },
            { "label": "Invalid type 1", "key": "ds_bwmap_invalid_1", "sample": 0 }
          ]
        },
        {
          "title": "Downstream GEM",
          "fields": [
            { "label": "Loss events", "key": "ds_gem_los", "sample": 0 },
            { "label": "Non-idle frames", "key": "ds_gem_non_idle", "sample": 126440 },
            { "label": "Over-interleaved frames", "key": "ds_gem_over_interleave", "sample": 0 },
            { "label": "Length mismatches", "key": "ds_gem_packet_length_mismatch", "sample": 0 },
            { "label": "Multiple flow matches", "key": "ds_gem_multiple_flow_match", "sample": 0 }
          ]
        },
        {
          "title": "Downstream Ethernet",
          "fields": [
            { "label": "Unicast frames", "key": "ds_eth_unicast", "sample": 286100 },
            { "label": "Multicast frames", "key": "ds_eth_multicast", "sample": 4420 },
            { "label": "Multicast forwarded", "key": "ds_eth_multicast_forwarded", "sample": 4388 },
            { "label": "Multicast leaked", "key": "ds_eth_multicast_leaked", "sample": 0 },
            { "label": "FCS errors", "key": "ds_eth_fcs_errors", "sample": 0 }
          ]
        },
        {
          "title": "Downstream OMCI",
          "fields": [
            { "label": "Downstream messages", "key": "ds_omci_received", "sample": 986 },
            { "label": "Downstream CRC errors", "key": "ds_omci_crc_errors", "sample": 0 },
            { "label": "Downstream processed", "key": "ds_omci_processed", "sample": 986 },
            { "label": "Downstream bytes", "key": "ds_omci_bytes", "sample": 47328 }
          ]
        },
        {
          "title": "Upstream scheduling and PLOAM",
          "wide": true,
          "fields": [
            { "label": "DBRu reports", "key": "us_dbr_dbru", "sample": 9120 },
            { "label": "Messages transmitted", "key": "us_ploam_transmitted", "sample": 618 },
            { "label": "Messages processed", "key": "us_ploam_processed", "sample": 618 },
            { "label": "Urgent messages", "key": "us_ploam_urgent", "sample": 4 },
            { "label": "Urgent processed", "key": "us_ploam_urgent_processed", "sample": 4 },
            { "label": "Normal messages", "key": "us_ploam_normal", "sample": 614 },
            { "label": "Normal processed", "key": "us_ploam_normal_processed", "sample": 614 },
            { "label": "Serial number messages", "key": "us_ploam_serial_number", "sample": 1 }
          ]
        },
        {
          "title": "Upstream GEM",
          "fields": [
            { "label": "Blocks transmitted", "key": "us_gem_blocks", "sample": 62400 },
            { "label": "Bytes transmitted", "key": "us_gem_bytes", "sample": 2995200 }
          ]
        },
        {
          "title": "Upstream OMCI",
          "fields": [
            { "label": "Messages processed", "key": "us_omci_processed", "sample": 980 },
            { "label": "Messages transmitted", "key": "us_omci_transmitted", "sample": 980 },
            { "label": "Bytes transmitted", "key": "us_omci_bytes", "sample": 47040 }
          ]
        },
        {
          "title": "Rogue transmission counters",
          "fields": [
            { "label": "Transmit too long", "key": "rogue_tx_too_long", "sample": 0 },
            { "label": "Transmit mismatch", "key": "rogue_tx_mismatch", "sample": 0 }
          ]
        }
      ]
    }
  ]
});

ONT_PAGES.push({
  "id": "routing-static",
  "cat": "services",
  "title": "Static Routes",
  "poll": 8000,
  "desc": "Send selected IPv4 networks through a gateway or PON connection.",
  "sections": [
    {
      "kind": "table",
      "title": "Static routes",
      "hint": "Choose Automatic when the gateway determines the path, or select a configured PON connection. Routes apply immediately.",
      "group": "static_route",
      "listPath": "routes",
      "rowKey": "idx",
      "editAction": "route_update",
      "columns": [
        {
          "label": "#",
          "path": "idx"
        },
        {
          "label": "Destination",
          "path": "dst"
        },
        {
          "label": "Mask",
          "path": "mask"
        },
        {
          "label": "Gateway",
          "path": "gw"
        },
        {
          "label": "Metric",
          "path": "metric"
        },
        {
          "label": "Interface",
          "path": "ifindex"
        },
        {
          "label": "Enabled",
          "path": "enabled",
          "fmt": "bool"
        }
      ],
      "add": {
        "action": "route_add",
        "label": "Add route",
        "togglePosition": "heading",
        "fields": [
          {
            "label": "Destination",
            "name": "dst",
            "type": "text",
            "validate": "ipv4",
            "required": true
          },
          {
            "label": "Subnet mask",
            "name": "mask",
            "type": "text",
            "placeholder": "255.255.255.0",
            "validate": "ipv4-mask",
            "required": true
          },
          {
            "label": "Gateway",
            "name": "gw",
            "type": "text",
            "validate": "ipv4-unicast"
          },
          {
            "label": "Metric",
            "name": "metric",
            "type": "number",
            "placeholder": "1",
            "min": 0,
            "max": 16,
            "step": 1
          },
          {
            "label": "Outgoing interface",
            "name": "ifindex",
            "type": "select",
            "default": "65535",
            "optionsSource": {
              "group": "wan_list",
              "path": "connections",
              "value": "itf_id",
              "valueMode": "low16",
              "prepend": [["65535", "Automatic"]]
            }
          },
          {
            "label": "Enabled",
            "name": "enabled",
            "type": "checkbox",
            "default": "1"
          }
        ]
      },
      "del": {
        "action": "route_delete",
        "argName": "idx",
        "confirm": "Delete this static route?"
      }
    }
  ]
});

ONT_PAGES.push({
  "id": "services-ddns",
  "cat": "services",
  "title": "Dynamic DNS",
  "poll": 12000,
  "desc": "Dynamic DNS provider accounts (DDNS_TBL 369, byte-validated against boa). DynDNS / TZO / No-IP.",
  "sections": [
    {
      "kind": "table",
      "title": "DDNS services",
      "hint": "A password or update key is required when adding an account. Leave it blank while editing to keep the current secret.",
      "group": "ddns",
      "listPath": "services",
      "rowKey": "idx",
      "editAction": "ddns_update",
      "columns": [
        {
          "label": "#",
          "path": "idx"
        },
        {
          "label": "Provider",
          "path": "provider_label"
        },
        {
          "label": "Hostname",
          "path": "host"
        },
        {
          "label": "Username",
          "path": "user"
        },
        {
          "label": "Enabled",
          "path": "enabled",
          "fmt": "bool"
        }
      ],
      "add": {
        "action": "ddns_add",
        "label": "Add DDNS service",
        "togglePosition": "heading",
        "fields": [
          {
            "label": "Provider",
            "name": "provider",
            "type": "select",
            "options": [
              [
                "dyndns",
                "DynDNS"
              ],
              [
                "tzo",
                "TZO"
              ],
              [
                "noip",
                "No-IP"
              ]
            ],
            "default": "dyndns"
          },
          {
            "label": "Hostname",
            "name": "host",
            "type": "text",
            "maxLength": 35,
            "validate": "hostname",
            "required": true
          },
          {
            "label": "Username",
            "name": "user",
            "type": "text",
            "maxLength": 35,
            "showIf": {
              "provider": [
                "dyndns",
                "noip"
              ]
            }
          },
          {
            "label": "Password",
            "name": "pass",
            "type": "password",
            "maxLength": 35,
            "showIf": {
              "provider": [
                "dyndns",
                "noip"
              ]
            }
          },
          {
            "label": "Email",
            "name": "email",
            "type": "text",
            "maxLength": 35,
            "showIf": {
              "provider": "tzo"
            }
          },
          {
            "label": "Update Key",
            "name": "key",
            "type": "password",
            "maxLength": 35,
            "showIf": {
              "provider": "tzo"
            }
          },
          {
            "label": "Update through",
            "name": "iface",
            "type": "select",
            "default": "Any",
            "optionsSource": {
              "group": "wan_list",
              "path": "connections",
              "valueMode": "ifname",
              "prepend": [["Any", "Any WAN interface"]]
            }
          },
          {
            "label": "Enabled",
            "name": "enabled",
            "type": "checkbox",
            "default": "1"
          }
        ]
      },
      "del": {
        "action": "ddns_delete",
        "argName": "idx",
        "confirm": "Delete this DDNS service?"
      }
    }
  ]
});

ONT_PAGES.push({
  "id": "network-helpers",
  "cat": "services",
  "title": "Network helpers",
  "poll": 8000,
  "maxColumns": 2,
  "desc": "Per-protocol application-layer gateways (NAT traversal helpers) and IGMP/MLD multicast (proxy + LAN snooping).",
  "sections": [
    {
      "kind": "toggles",
      "title": "Application Layer Gateways",
      "group": "alg",
      "items": [
        {
          "label": "L2TP",
          "path": "l2tp",
          "action": "alg_set",
          "argName": "l2tp"
        },
        {
          "label": "IPSec",
          "path": "ipsec",
          "action": "alg_set",
          "argName": "ipsec"
        },
        {
          "label": "PPTP",
          "path": "pptp",
          "action": "alg_set",
          "argName": "pptp"
        },
        {
          "label": "TFTP",
          "path": "tftp",
          "action": "alg_set",
          "argName": "tftp"
        },
        {
          "label": "H.323",
          "path": "h323",
          "action": "alg_set",
          "argName": "h323"
        },
        {
          "label": "FTP",
          "path": "ftp",
          "action": "alg_set",
          "argName": "ftp"
        }
      ]
    },
    {
      "kind": "toggles",
      "title": "Multicast",
      "items": [
        {
          "label": "MLD/IGMP proxy (IPTV)",
          "group": "mldproxy",
          "path": "enabled",
          "action": "mldproxy_set",
          "argName": "enabled"
        },
        {
          "label": "MLD snooping (LAN)",
          "group": "mldsnoop",
          "path": "enabled",
          "action": "mldsnoop_set",
          "argName": "enabled"
        }
      ]
    }
  ]
});
