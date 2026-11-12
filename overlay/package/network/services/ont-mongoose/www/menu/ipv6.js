/* ===== "IPV6" top-menu pages =====
 * Edit THIS file to add/change/remove pages under the "ipv6" menu.
 * Each page is one ONT_PAGES.push({...}). Reload the browser after editing. */
window.ONT_PAGES = window.ONT_PAGES || [];

ONT_PAGES.push({
  "id": "status-ipv6",
  "cat": "ipv6",
  "title": "IPv6 Status",
  "role": "user",
  "poll": 8000,
  "desc": "IPv6 addresses per interface.",
  "sections": [
    {
      "kind": "rowtable",
      "title": "IPv6 addresses",
      "group": "ipv6",
      "path": "addrs",
      "excludeRows": [
        { "path": "iface", "values": ["lo"] }
      ],
      "columns": [
        {
          "label": "Interface",
          "path": "iface"
        },
        {
          "label": "Address",
          "path": "addr"
        },
        {
          "label": "Prefix",
          "path": "prefix"
        },
        {
          "label": "Scope",
          "path": "scope"
        }
      ]
    }
  ]
});

ONT_PAGES.push({
  "id": "svc-radvd",
  "cat": "ipv6",
  "title": "IPv6 Settings",
  "poll": 8000,
  "desc": "Configure IPv6 router advertisements, timing, prefixes, and DNS.",
  "sections": [
    {
      "kind": "toggles",
      "title": "IPv6",
      "span2": true,
      "group": "ipv6cfg",
      "items": [
        {
          "label": "IPv6 enabled",
          "path": "enabled",
          "action": "ipv6_set",
          "argName": "enabled"
        }
      ]
    },
    {
      "kind": "status",
      "title": "Current router advertisements",
      "span2": true,
      "wide": true,
      "group": "radvd",
      "fields": [
        {
          "label": "Default lifetime",
          "path": "def_lifetime"
        },
        {
          "label": "Reachable time",
          "path": "reachable"
        },
        {
          "label": "Retransmission timer",
          "path": "retrans"
        }
      ]
    },
    {
      "kind": "actionform",
      "title": "Router advertisement settings",
      "span2": true,
      "hint": "Configure router advertisements, the advertised IPv6 prefix and DNS servers. Changes apply immediately and persist.",
      "action": "radvd_apply",
      "load": { "group": "radvd" },
      "submit": "Apply",
      "fields": [
        {
          "label": "Maximum interval, seconds",
          "name": "max_int",
          "type": "number",
          "placeholder": "600",
          "min": 4,
          "max": 1800
        },
        {
          "label": "Minimum interval, seconds",
          "name": "min_int",
          "type": "number",
          "placeholder": "198",
          "min": 3,
          "max": 1350
        },
        {
          "label": "Assign addresses with DHCPv6",
          "name": "managed",
          "type": "checkbox"
        },
        {
          "label": "Provide other settings with DHCPv6",
          "name": "other_config",
          "type": "checkbox"
        },
        { "label": "Prefix mode", "name": "prefix_mode", "type": "select", "options": [["0", "Automatic from delegated prefix"], ["1", "Manual"]], "default": "0" },
        { "label": "Advertised IPv6 prefix", "name": "prefix_ip", "type": "text", "placeholder": "2001:db8:1::", "validate": "ipv6", "required": true, "showIf": { "prefix_mode": "1" } },
        { "label": "Prefix length", "name": "prefix_len", "type": "number", "placeholder": "64", "min": 1, "max": 128, "required": true, "showIf": { "prefix_mode": "1" } },
        { "label": "Valid lifetime, seconds", "name": "valid", "type": "number", "placeholder": "86400", "min": 0, "max": 4294967295 },
        { "label": "Preferred lifetime, seconds", "name": "preferred", "type": "number", "placeholder": "14400", "min": 0, "max": 4294967295 },
        { "label": "Treat prefix as on-link", "name": "onlink", "type": "checkbox" },
        { "label": "Allow automatic IPv6 addressing", "name": "autonomous", "type": "checkbox" },
        { "label": "IPv6 DNS server 1", "name": "rdnss1", "type": "text", "placeholder": "2001:4860:4860::8888", "validate": "ipv6" },
        { "label": "IPv6 DNS server 2", "name": "rdnss2", "type": "text", "placeholder": "2606:4700:4700::1111", "validate": "ipv6" },
        { "label": "Advertise local IPv6 prefix", "name": "ula_enable", "type": "checkbox" },
        { "label": "Local IPv6 prefix", "name": "ula_prefix", "type": "text", "placeholder": "fd00:1234:5678::", "validate": "ipv6", "required": true, "showIf": { "ula_enable": "1" } },
        { "label": "Local prefix length", "name": "ula_len", "type": "number", "placeholder": "64", "min": 48, "max": 64, "required": true, "showIf": { "ula_enable": "1" } },
        { "label": "Local prefix valid lifetime, seconds", "name": "ula_valid", "type": "number", "placeholder": "86400", "min": 0, "max": 4294967295, "showIf": { "ula_enable": "1" } },
        { "label": "Local prefix preferred lifetime, seconds", "name": "ula_preferred", "type": "number", "placeholder": "14400", "min": 0, "max": 4294967295, "showIf": { "ula_enable": "1" } }
      ]
    }
  ]
});

ONT_PAGES.push({
  "id": "lan-dhcpdv6",
  "cat": "ipv6",
  "title": "DHCPv6 Server",
  "poll": 8000,
  "desc": "DHCPv6 server, relay, address pools and active leases.",
  "sections": [
    {
      "kind": "actionform",
      "title": "DHCPv6 server",
      "hint": "Manual mode reveals the pool fields.",
      "span2": true,
      "action": "dhcpdv6_apply",
      "load": { "group": "dhcpdv6" },
      "submit": "Apply",
      "fields": [
        { "label": "Mode", "name": "mode", "type": "select", "options": [["none","None"],["relay","Relay"],["server-manual","DHCP Server (Manual)"],["server-auto","DHCP Server (Auto / PD)"]], "default": "server-auto" },
        {
          "label": "Relay through",
          "name": "upper_if",
          "type": "select",
          "default": "65535",
          "showIf": { "mode": "relay" },
          "optionsSource": {
            "group": "wan_list",
            "path": "connections",
            "value": "itf_id",
            "prepend": [["65535", "Any WAN interface"]]
          }
        },
        { "label": "Pool start", "name": "range_start", "type": "text", "placeholder": "3ffe:501:ffff:100::10", "validate": "ipv6", "required": true, "showIf": { "mode": "server-manual" } },
        { "label": "Pool end", "name": "range_end", "type": "text", "placeholder": "3ffe:501:ffff:100::100", "validate": "ipv6", "required": true, "showIf": { "mode": "server-manual" } },
        { "label": "Prefix length", "name": "prefix_len", "type": "number", "placeholder": "64", "min": 1, "max": 128, "required": true, "showIf": { "mode": "server-manual" } },
        { "label": "Valid lifetime (s)", "name": "valid", "type": "number", "placeholder": "20000", "min": 0, "max": 4294967295, "showIf": { "mode": "server-manual" } },
        { "label": "Preferred lifetime (s)", "name": "preferred", "type": "number", "placeholder": "16000", "min": 0, "max": 4294967295, "showIf": { "mode": "server-manual" } },
        { "label": "Renew time (s)", "name": "renew", "type": "number", "placeholder": "5000", "min": 0, "max": 4294967295, "showIf": { "mode": "server-manual" } },
        { "label": "Rebind time (s)", "name": "rebind", "type": "number", "placeholder": "10000", "min": 0, "max": 4294967295, "showIf": { "mode": "server-manual" } },
        { "label": "Client DUID", "name": "duid", "type": "text", "maxLength": 41, "showIf": { "mode": "server-manual" } }
      ]
    },
    {
      "kind": "table",
      "title": "DHCPv6 name servers",
      "group": "dhcpdv6",
      "listPath": "name_servers",
      "rowKey": "idx",
      "editable": false,
      "columns": [
        { "label": "#", "path": "idx" },
        { "label": "IPv6 address", "path": "address" }
      ],
      "add": {
        "action": "dhcpv6_ns_add",
        "label": "Add name server",
        "fields": [ { "label": "IPv6 address", "name": "address", "type": "text", "placeholder": "2001:4860:4860::8888", "validate": "ipv6", "required": true } ]
      },
      "del": { "action": "dhcpv6_ns_delete", "argName": "idx", "confirm": "Delete this DHCPv6 name server?" }
    },
    {
      "kind": "table",
      "title": "Domain search list",
      "group": "dhcpdv6",
      "listPath": "domains",
      "rowKey": "idx",
      "editable": false,
      "columns": [
        { "label": "#", "path": "idx" },
        { "label": "Domain", "path": "domain" }
      ],
      "add": {
        "action": "dhcpv6_domain_add",
        "label": "Add domain",
        "fields": [ { "label": "Domain", "name": "domain", "type": "text", "placeholder": "example.net", "validate": "hostname", "maxLength": 119, "required": true } ]
      },
      "del": { "action": "dhcpv6_domain_delete", "argName": "idx", "confirm": "Delete this search domain?" }
    },
    {
      "kind": "rowtable",
      "title": "Leases",
      "group": "dhcpv6_leases",
      "path": "leases",
      "columns": [
        {
          "label": "IP",
          "path": "ip"
        },
        {
          "label": "DUID",
          "path": "duid"
        },
        {
          "label": "Expires",
          "path": "expires"
        }
      ]
    }
  ]
});
