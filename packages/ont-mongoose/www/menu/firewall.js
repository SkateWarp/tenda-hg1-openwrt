/* ===== "FIREWALL" top-menu pages =====
 * Edit THIS file to add/change/remove pages under the "firewall" menu.
 * Each page is one ONT_PAGES.push({...}). Reload the browser after editing. */
window.ONT_PAGES = window.ONT_PAGES || [];

ONT_PAGES.push({
  "id": "fw-portfw",
  "cat": "firewall",
  "title": "Port Forwarding / DMZ",
  "poll": 8000,
  "desc": "Port forwarding rules and DMZ host.",
  "sections": [
    {
      "kind": "toggles",
      "title": "NAT",
      "span2": true,
      "group": "portfw",
      "items": [
        {
          "label": "Port forwarding enabled",
          "path": "enabled",
          "action": "portfw_enable",
          "argName": "enabled",
          "lockWhenEmpty": {
            "group": "portfw",
            "paths": ["rules"],
            "text": "Add at least one forwarding rule before enabling port forwarding."
          }
        }
      ]
    },
    {
      "kind": "table",
      "title": "Rules",
      "hint": "External ranges may not overlap another rule that uses the same protocol.",
      "group": "portfw",
      "listPath": "rules",
      "rowKey": "idx",
      "columns": [
        {
          "label": "#",
          "path": "idx"
        },
        {
          "label": "Comment",
          "path": "comment"
        },
        {
          "label": "Proto",
          "path": "proto"
        },
        {
          "label": "From",
          "path": "from"
        },
        {
          "label": "To",
          "path": "to"
        },
        {
          "label": "Internal IP",
          "path": "ip"
        }
      ],
      "add": {
        "action": "portfw_add",
        "label": "Add rule",
        "fields": [
          {
            "label": "Comment",
            "name": "comment",
            "type": "text",
            "maxLength": 39
          },
          {
            "label": "Protocol",
            "name": "proto",
            "type": "select",
            "options": [
              [
                "TCP",
                "TCP"
              ],
              [
                "UDP",
                "UDP"
              ],
              [
                "BOTH",
                "BOTH"
              ]
            ],
            "default": "TCP"
          },
          {
            "label": "From port",
            "name": "from",
            "type": "number",
            "min": 1,
            "max": 65535,
            "required": true
          },
          {
            "label": "To port",
            "name": "to",
            "type": "number",
            "min": 1,
            "max": 65535,
            "required": true
          },
          {
            "label": "Internal IP",
            "name": "ip",
            "type": "text",
            "validate": "ipv4-unicast",
            "required": true
          }
        ]
      },
      "editAction": "portfw_update",
      "del": {
        "action": "portfw_delete",
        "argName": "idx",
        "confirm": "Delete this rule?"
      }
    },
    {
      "kind": "actionform",
      "title": "DMZ",
      "span2": true,
      "togglePosition": "heading",
      "action": "dmz_set",
      "load": { "group": "portfw" },
      "submit": "Apply DMZ",
      "fields": [
        {
          "label": "DMZ enabled",
          "name": "enabled",
          "type": "checkbox",
          "loadKey": "dmz_enabled"
        },
        {
          "label": "DMZ host",
          "name": "host",
          "type": "text",
          "loadKey": "dmz_host",
          "validate": "ipv4-unicast"
        }
      ]
    }
  ]
});

ONT_PAGES.push({
  "id": "fw-ipfilter",
  "cat": "firewall",
  "title": "IP / Port Filtering",
  "poll": 8000,
  "desc": "Default in/out filter action and IP/port filter rules (IP_PORT_FILTER_TBL).",
  "sections": [
    {
      "kind": "actionform",
      "title": "Default action",
      "span2": true,
      "hint": "Choose what happens to unmatched inbound and outbound traffic.",
      "action": "ipfilter_default",
      "load": { "group": "ipfilter" },
      "submit": "Apply default",
      "fields": [
        {
          "label": "Outbound",
          "name": "out",
          "loadKey": "out_action",
          "type": "select",
          "options": [
            [
              "allow",
              "Allow"
            ],
            [
              "deny",
              "Deny"
            ]
          ],
          "default": "allow"
        },
        {
          "label": "Inbound",
          "name": "in",
          "loadKey": "in_action",
          "type": "select",
          "options": [
            [
              "allow",
              "Allow"
            ],
            [
              "deny",
              "Deny"
            ]
          ],
          "default": "allow"
        }
      ]
    },
    {
      "kind": "table",
      "title": "Filter rules",
      "group": "ipfilter",
      "listPath": "rules",
      "rowKey": "idx",
      "columns": [
        {
          "label": "#",
          "path": "idx"
        },
        {
          "label": "Proto",
          "path": "proto"
        },
        {
          "label": "Src IP",
          "path": "src_ip"
        },
        {
          "label": "Src mask",
          "path": "src_mask"
        },
        {
          "label": "Src port",
          "path": "src_from"
        },
        {
          "label": "Dst IP",
          "path": "dst_ip"
        },
        {
          "label": "Dst mask",
          "path": "dst_mask"
        },
        {
          "label": "Dst port",
          "path": "dst_from"
        }
      ],
      "add": {
        "action": "ipfilter_add",
        "label": "Add filter rule",
        "fields": [
          {
            "label": "Protocol",
            "name": "proto",
            "type": "select",
            "options": [
              [
                "ANY",
                "Any"
              ],
              [
                "BOTH",
                "TCP+UDP"
              ],
              [
                "TCP",
                "TCP"
              ],
              [
                "UDP",
                "UDP"
              ],
              [
                "ICMP",
                "ICMP"
              ]
            ],
            "default": "BOTH"
          },
          {
            "label": "Rule action",
            "name": "verdict",
            "type": "select",
            "options": [
              [ "deny", "Deny" ],
              [ "allow", "Allow" ]
            ],
            "default": "deny"
          },
          {
            "label": "Source IP",
            "name": "src_ip",
            "type": "text",
            "validate": "ipv4"
          },
          {
            "label": "Source mask",
            "name": "src_mask",
            "type": "text",
            "validate": "ipv4-mask"
          },
          {
            "label": "Source port from",
            "name": "src_from",
            "type": "number",
            "min": 0,
            "max": 65535,
            "showIf": {
              "proto": [
                "BOTH",
                "TCP",
                "UDP"
              ]
            }
          },
          {
            "label": "Source port to",
            "name": "src_to",
            "type": "number",
            "min": 0,
            "max": 65535,
            "showIf": {
              "proto": [
                "BOTH",
                "TCP",
                "UDP"
              ]
            }
          },
          {
            "label": "Dest IP",
            "name": "dst_ip",
            "type": "text",
            "validate": "ipv4"
          },
          {
            "label": "Dest mask",
            "name": "dst_mask",
            "type": "text",
            "validate": "ipv4-mask"
          },
          {
            "label": "Dest port from",
            "name": "dst_from",
            "type": "number",
            "min": 0,
            "max": 65535,
            "showIf": {
              "proto": [
                "BOTH",
                "TCP",
                "UDP"
              ]
            }
          },
          {
            "label": "Dest port to",
            "name": "dst_to",
            "type": "number",
            "min": 0,
            "max": 65535,
            "showIf": {
              "proto": [
                "BOTH",
                "TCP",
                "UDP"
              ]
            }
          }
        ]
      },
      "del": {
        "action": "ipfilter_delete",
        "argName": "idx",
        "confirm": "Delete this filter rule?"
      }
    },
    {
      "kind": "toggles",
      "title": "Port-based DHCP filter",
      "span2": true,
      "hint": "Block all DHCP traffic in BOTH directions on the LAN port (server replies + client requests) — stops the port from getting an address via DHCP and from serving it, e.g. a rogue DHCP server plugged in.",
      "group": "portbasefilter",
      "items": [
        {
          "label": "Block DHCP on the LAN port",
          "path": "enabled",
          "action": "portbasefilter_set",
          "argName": "enabled"
        }
      ]
    }
  ]
});

ONT_PAGES.push({
  "id": "fw-urlblock",
  "cat": "firewall",
  "title": "URL Blocking",
  "poll": 8000,
  "desc": "Block website access by FQDN (and view keyword filters).",
  "sections": [
    {
      "kind": "toggles",
      "title": "URL filtering",
      "span2": true,
      "group": "urlblock",
      "items": [
        {
          "label": "URL blocking enabled",
          "path": "enabled",
          "action": "urlblock_enable",
          "argName": "enabled",
          "lockWhenEmpty": {
            "group": "urlblock",
            "paths": ["fqdns", "keywords"],
            "text": "Add at least one FQDN or keyword before enabling URL filtering."
          }
        }
      ]
    },
    {
      "kind": "table",
      "title": "Blocked FQDNs",
      "group": "urlblock",
      "listPath": "fqdns",
      "rowKey": "idx",
      "columns": [
        {
          "label": "#",
          "path": "idx"
        },
        {
          "label": "FQDN",
          "path": "url"
        }
      ],
      "add": {
        "action": "urlblock_add",
        "label": "Add FQDN",
        "fields": [
          {
            "label": "FQDN (e.g. example.com)",
            "name": "url",
            "type": "text",
            "validate": "hostname",
            "maxLength": 125,
            "required": true
          }
        ]
      },
      "del": {
        "action": "urlblock_delete",
        "argName": "idx",
        "confirm": "Remove this blocked FQDN?"
      }
    },
    {
      "kind": "table",
      "title": "Blocked keywords",
      "group": "urlblock",
      "listPath": "keywords",
      "rowKey": "idx",
      "columns": [
        {
          "label": "#",
          "path": "idx"
        },
        {
          "label": "Keyword",
          "path": "keyword"
        }
      ],
      "add": {
        "action": "urlkw_add",
        "label": "Add keyword",
        "fields": [
          { "label": "Keyword (≤19 chars)", "name": "keyword", "type": "text", "maxlength": 19, "placeholder": "any URL containing this is blocked" }
        ]
      },
      "del": {
        "action": "urlkw_delete",
        "argName": "idx",
        "confirm": "Delete this keyword?"
      }
    }
  ]
});

ONT_PAGES.push({
  "id": "fw-macfilter",
  "cat": "firewall",
  "role": "user",
  "userWrite": true,
  "title": "MAC Filtering",
  "poll": 8000,
  "desc": "Filter LAN devices by MAC address.",
  "sections": [
    {
      "kind": "toggles",
      "title": "MAC filter",
      "span2": true,
      "group": "macfilter",
      "items": [
        {
          "label": "MAC filtering enabled",
          "path": "enabled",
          "action": "macfilter_enable",
          "argName": "enabled",
          "lockWhenEmpty": {
            "group": "macfilter",
            "paths": ["rules"],
            "text": "Add at least one MAC rule before enabling MAC filtering."
          }
        }
      ]
    },
    {
      "kind": "actionform",
      "title": "Filter mode",
      "span2": true,
      "action": "macfilter_default",
      "load": { "group": "macfilter" },
      "submit": "Apply",
      "fields": [
        { "label": "Mode", "name": "mode", "type": "select", "options": [["white", "White-list (allow only listed MACs)"], ["black", "Black-list (block listed MACs)"]], "default": "black" }
      ]
    },
    {
      "kind": "table",
      "title": "Rules",
      "group": "macfilter",
      "listPath": "rules",
      "rowKey": "idx",
      "columns": [
        {
          "label": "#",
          "path": "idx"
        },
        {
          "label": "MAC",
          "path": "mac"
        }
      ],
      "add": {
        "action": "macfilter_add",
        "label": "Add MAC",
        "fields": [
          {
            "label": "MAC address",
            "name": "mac",
            "type": "text",
            "validate": "mac",
            "required": true
          }
        ]
      },
      "del": {
        "action": "macfilter_delete",
        "argName": "idx",
        "confirm": "Delete this MAC rule?"
      }
    }
  ]
});
