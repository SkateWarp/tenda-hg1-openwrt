/* ===== "STATUS" top-menu pages =====
 * Edit THIS file to add/change/remove pages under the "status" menu.
 * Each page is one ONT_PAGES.push({...}). Reload the browser after editing. */
window.ONT_PAGES = window.ONT_PAGES || [];

ONT_PAGES.push({
  "id": "status-device",
  "cat": "status",
  "title": "Device Status",
  "role": "user",
  "poll": 5000,
  "hideStatusRail": true,
  "desc": "Live system and interface status mapped to the rear panel.",
  "sections": [
    {
      "kind": "deviceMap",
      "asset": "/assets/tenda_rear_status.svg?v=108",
      "callouts": [
        {
          "id": "system",
          "title": "System",
          "groups": ["system", "zrvboot"],
          "poll": 5000,
          "health": { "path": "uptime_s", "present": true },
          "summary": [
            { "path": "cpu_pct", "fmt": "pct", "prefix": "CPU " },
            { "path": "uptime_s", "fmt": "uptimeShort" }
          ],
          "fields": [
            { "label": "Mode", "path": "mode" },
            { "label": "Model", "path": "model" },
            { "label": "Firmware", "path": "fw" },
            { "label": "Active bank", "path": "bank" },
            { "label": "Uptime", "path": "uptime_s", "fmt": "uptime" },
            { "label": "CPU", "path": "cpu_pct", "fmt": "pct" },
            { "label": "Free RAM", "path": "mem_free_kb", "fmt": "kb" },
            { "label": "DNS", "path": "dns" },
            { "label": "ZRVBoot", "path": "zrvboot_version" },
            {
              "label": "Boot protection",
              "path": "zrvboot_status",
              "tag": {
                "Locked": "ok",
                "Legacy mode": "warn",
                "Unlocked": "warn",
                "Invalid": "bad",
                "Not installed": "bad",
                "Unknown": "warn"
              }
            },
            { "label": "Bootloader built", "path": "zrvboot_build_epoch", "fmt": "iso8601" },
            { "label": "Last startup check", "path": "zrvboot_last_result", "fmt": "zrvbootResult" }
          ]
        },
        {
          "id": "lan",
          "title": "LAN",
          "groups": ["system"],
          "poll": 5000,
          "health": { "path": "lan_link", "good": ["up"], "bad": ["down"] },
          "summary": [
            { "path": "lan_speed" },
            { "path": "lan_duplex" }
          ],
          "fields": [
            { "label": "Link", "path": "lan_link", "fmt": "link", "tag": { "up": "ok", "down": "bad" } },
            { "label": "Speed", "path": "lan_speed" },
            { "label": "Duplex", "path": "lan_duplex" },
            { "label": "IP", "path": "lan_ip" },
            { "label": "Mask", "path": "lan_mask" },
            { "label": "DHCP", "path": "lan_dhcp", "fmt": "onoff" },
            { "label": "MAC", "path": "lan_mac" }
          ]
        },
        {
          "id": "pon",
          "title": "PON / Optical",
          "groups": ["omci", "optical"],
          "poll": 8000,
          "health": { "path": "los", "good": ["false"], "bad": ["true"] },
          "summary": [
            { "path": "state" },
            { "path": "temp_c", "fmt": "fixed1", "unit": "°C" }
          ],
          "fields": [
            { "label": "PON state", "path": "state" },
            { "label": "ONU-ID", "path": "onu_id", "fmt": "num" },
            { "label": "LOS", "path": "los", "fmt": "bool", "tag": { "true": "bad", "false": "ok" } },
            { "label": "RX (dBm)", "path": "rx_dbm", "fmt": "fixed1" },
            { "label": "TX (dBm)", "path": "tx_dbm", "fmt": "fixed1" },
            { "label": "Temp (°C)", "path": "temp_c", "fmt": "fixed1" }
          ]
        },
        {
          "id": "wan",
          "title": "WAN",
          "groups": ["wan"],
          "poll": 5000,
          "health": { "path": "link", "good": ["up", "connected", "online"], "bad": ["down", "disconnected"] },
          "summary": [
            { "path": "mode_label" },
            { "path": "link" }
          ],
          "fields": [
            { "label": "Mode", "path": "mode_label" },
            { "label": "Link", "path": "link" },
            { "label": "VLAN", "path": "vlan_label" },
            { "label": "IPv4", "path": "ipv4" }
          ]
        },
        {
          "id": "omci",
          "title": "OMCI / OLT",
          "groups": ["omci_info", "omci"],
          "poll": 30000,
          "health": { "path": "mib_sync", "good": ["true"], "bad": ["false"] },
          "summary": [
            { "path": "olt_vendor" },
            { "path": "omcc_ver", "prefix": "OMCC " }
          ],
          "fields": [
            { "label": "OMCC configured", "path": "omcc_cfg" },
            { "label": "OMCC live", "path": "omcc_ver" },
            { "label": "OLT vendor", "path": "olt_vendor" },
            { "label": "Equipment ID", "path": "equip_id" },
            { "label": "Vendor ID", "path": "vendor_id" },
            { "label": "MIB sync", "path": "mib_sync", "fmt": "bool", "tag": true }
          ]
        }
      ]
    }
  ]
});

ONT_PAGES.push({
  "id": "status-pon",
  "cat": "status",
  "title": "PON / Optical",
  "role": "user",
  "poll": 10000,
  "desc": "Optical signal (DDM), GPON/OMCI status and OMCI VLAN provisioning.",
  "sections": [
    {
      "kind": "signal",
      "title": "PON / Optical summary",
      "groups": ["optical", "omci"],
      "ariaLabel": "Current PON and optical readings",
      "hint": "Live optical-module diagnostics and the ONU identifier assigned by the OLT. Expand the sections below for module identity, electrical readings and operating references.",
      "primary": [
        {
          "label": "TX power",
          "path": "tx_dbm",
          "fmt": "fixed1",
          "unit": "dBm",
          "context": "Transmit / 1310 nm",
          "range": [0.5, 5],
          "lowLabel": "Low transmit power",
          "highLabel": "High transmit power"
        },
        {
          "label": "RX power",
          "path": "rx_dbm",
          "fmt": "fixed1",
          "unit": "dBm",
          "context": "Receive / 1490 nm",
          "range": [-27, -8],
          "lowLabel": "Weak receive signal",
          "highLabel": "Receive power too high"
        },
        {
          "label": "Temperature",
          "path": "temp_c",
          "fmt": "fixed1",
          "unit": "°C",
          "context": "Optical module",
          "range": [-10, 85]
        },
        {
          "label": "ONU-ID",
          "path": "onu_id",
          "fmt": "num",
          "context": "GPON registration",
          "okLabel": "Assigned by OLT"
        }
      ],
      "extraLabel": "Module details",
      "extraHint": "Vendor, laser bias and supply voltage",
      "extra": [
        {
          "label": "Module vendor",
          "path": "vendor"
        },
        {
          "label": "Laser bias current",
          "path": "bias_ma",
          "fmt": "fixed2",
          "unit": "mA"
        },
        {
          "label": "Supply voltage",
          "path": "volt",
          "fmt": "fixed2",
          "unit": "V"
        }
      ],
      "referenceNote": "Typical GPON operating references. Module-specific alarm thresholds take precedence when available.",
      "reference": [
        {
          "label": "TX optical power",
          "path": "tx_dbm",
          "fmt": "fixed1",
          "unit": "dBm",
          "range": [0.5, 5],
          "rangeLabel": "0.5 to 5 dBm"
        },
        {
          "label": "RX optical power",
          "path": "rx_dbm",
          "fmt": "fixed1",
          "unit": "dBm",
          "range": [-27, -8],
          "rangeLabel": "-27 to -8 dBm"
        },
        {
          "label": "Supply voltage",
          "path": "volt",
          "fmt": "fixed2",
          "unit": "V",
          "range": [3.1, 3.5],
          "rangeLabel": "3.10 to 3.50 V"
        },
        {
          "label": "Laser bias current",
          "path": "bias_ma",
          "fmt": "fixed2",
          "unit": "mA",
          "range": [0, 90],
          "rangeLabel": "0 to 90 mA"
        },
        {
          "label": "Module temperature",
          "path": "temp_c",
          "fmt": "fixed1",
          "unit": "°C",
          "range": [-10, 85],
          "rangeLabel": "-10 to 85 °C"
        }
      ]
    },
    {
      "kind": "status",
      "title": "OMCI / PON",
      "groups": ["omci", "omci_info"],
      "span2": true,
      "wide": true,
      "fields": [
        {
          "label": "State",
          "path": "state"
        },
        {
          "label": "MIB sync",
          "path": "mib_sync",
          "fmt": "bool",
          "tag": true
        },
        {
          "label": "LOS",
          "path": "los",
          "fmt": "bool",
          "tag": {
            "true": "bad",
            "false": "ok"
          }
        },
        {
          "label": "OLT Vendor ID",
          "path": "olt_vendor"
        },
        {
          "label": "Equipment ID",
          "path": "equip_id"
        },
        {
          "label": "Vendor ID",
          "path": "vendor_id"
        },
        {
          "label": "OMCC configured",
          "path": "omcc_cfg"
        },
        {
          "label": "OMCC live",
          "path": "omcc_ver"
        },
        {
          "label": "SW version 1",
          "path": "sw_ver1"
        },
        {
          "label": "SW version 2",
          "path": "sw_ver2"
        },
        {
          "label": "TM option",
          "path": "tm_opt"
        }
      ]
    },
    {
      "kind": "rowtable",
      "title": "VLAN Tagging Filter — ME 84",
      "group": "omci_vlan",
      "poll": 30000,
      "path": "vlan_filter",
      "hint": "Per-entity VLAN filter list + forwarding operation pushed by the OLT.",
      "columns": [
        {
          "label": "Entity ID",
          "path": "entity"
        },
        {
          "label": "Forward Op",
          "path": "fwdop"
        },
        {
          "label": "Filter VLANs",
          "path": "vids"
        }
      ]
    },
    {
      "kind": "rowtable",
      "title": "Extended VLAN Tagging — ME 171",
      "group": "omci_vlan",
      "poll": 30000,
      "path": "ext_vlan",
      "hint": "Per-UNI rule: match (filter) → tag action (treatment). 4096 = wildcard/any, decoded here.",
      "columns": [
        {
          "label": "Entity",
          "path": "entity"
        },
        {
          "label": "UNI",
          "path": "uni",
          "mono": false
        },
        {
          "label": "Filter",
          "path": "filter"
        },
        {
          "label": "Treatment",
          "path": "treatment"
        }
      ]
    },
    {
      "kind": "statpairs",
      "title": "PON statistics",
      "group": "pon_stats",
      "txLabel": "Sent",
      "rxLabel": "Received",
      "pairs": [
        { "label": "Bytes",         "tx": "bytes_tx",     "rx": "bytes_rx" },
        { "label": "Packets",       "tx": "packets_tx",   "rx": "packets_rx" },
        { "label": "Unicast",       "tx": "unicast_tx",   "rx": "unicast_rx" },
        { "label": "Multicast",     "tx": "multicast_tx", "rx": "multicast_rx" },
        { "label": "Broadcast",     "tx": "broadcast_tx", "rx": "broadcast_rx" }
      ]
    }
  ]
});

ONT_PAGES.push({
  "id": "status-tables",
  "cat": "status",
  "title": "System tables",
  "role": "user",
  "poll": 10000,
  "desc": "ARP, IP routes, the bridge forwarding table and interface counters.",
  "sections": [
    {
      "kind": "rowtable",
      "title": "ARP table",
      "group": "arp",
      "path": "entries",
      "columns": [
        {
          "label": "IP",
          "path": "ip"
        },
        {
          "label": "MAC",
          "path": "mac"
        },
        {
          "label": "Interface",
          "path": "iface"
        }
      ]
    },
    {
      "kind": "rowtable",
      "title": "IP routes",
      "group": "routes",
      "path": "routes",
      "excludeRows": [
        { "path": "dest", "values": ["127.0.0.0", "127.0.0.0/8"] }
      ],
      "columns": [
        {
          "label": "Destination",
          "path": "dest"
        },
        {
          "label": "Mask",
          "path": "mask"
        },
        {
          "label": "Gateway",
          "path": "gateway"
        },
        {
          "label": "Metric",
          "path": "metric"
        },
        {
          "label": "Interface",
          "path": "iface"
        }
      ]
    },
    {
      "kind": "rowtable",
      "title": "Bridge FDB",
      "group": "fdb",
      "path": "entries",
      "columns": [
        {
          "label": "Port",
          "path": "port"
        },
        {
          "label": "MAC",
          "path": "mac"
        },
        {
          "label": "Local",
          "path": "local",
          "fmt": "bool"
        }
      ]
    },
    {
      "kind": "rowtable",
      "title": "Interfaces",
      "group": "ifstats",
      "path": "ifaces",
      "excludeRows": [
        { "path": "iface", "values": ["pon0"] }
      ],
      "buttons": [
        {
          "label": "Reset interface counters",
          "action": "stats_reset",
          "role": "admin",
          "confirm": "Reset all interface counters now?"
        }
      ],
      "columns": [
        {
          "label": "Interface",
          "path": "iface"
        },
        {
          "label": "Type",
          "path": "type",
          "mono": false
        },
        {
          "label": "RX bytes",
          "path": "rx_bytes",
          "fmt": "num"
        },
        {
          "label": "RX pkts",
          "path": "rx_packets",
          "fmt": "num"
        },
        {
          "label": "RX err",
          "path": "rx_errs"
        },
        {
          "label": "RX drop",
          "path": "rx_drop"
        },
        {
          "label": "TX bytes",
          "path": "tx_bytes",
          "fmt": "num"
        },
        {
          "label": "TX pkts",
          "path": "tx_packets",
          "fmt": "num"
        },
        {
          "label": "TX err",
          "path": "tx_errs"
        },
        {
          "label": "TX drop",
          "path": "tx_drop"
        }
      ]
    }
  ]
});
