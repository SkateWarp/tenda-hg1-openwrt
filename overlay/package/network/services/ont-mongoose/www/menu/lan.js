/* ===== "LAN" top-menu pages =====
 * Edit THIS file to add/change/remove pages under the "lan" menu.
 * Each page is one ONT_PAGES.push({...}). Reload the browser after editing. */
window.ONT_PAGES = window.ONT_PAGES || [];

ONT_PAGES.push({
  "id": "lan-setup",
  "cat": "lan",
  "title": "LAN Settings",
  "poll": 8000,
  "desc": "Router IP, subnet mask, local DHCP server and static MAC reservations.",
  "sections": [
    {
      "kind": "form",
      "title": "LAN interface",
      "hint": "Applies after Save and persists. If the address changes, reconnect to the new IP; DHCP and DNS are reconciled automatically.",
      "save": true,
      "fields": [
        {
          "label": "IP address",
          "key": "lan.ip",
          "type": "text",
          "validate": "ipv4-unicast",
          "required": true
        },
        {
          "label": "Subnet mask",
          "key": "lan.mask",
          "type": "text",
          "validate": "ipv4-mask",
          "required": true
        }
      ]
    },
    {
      "kind": "actionform",
      "title": "DHCP server",
      "hint": "Mode reveals the relevant fields.",
      "span2": true,
      "action": "dhcp_apply",
      "load": { "group": "dhcpd" },
      "submit": "Apply",
      "fields": [
        {
          "label": "Mode",
          "name": "mode",
          "type": "select",
          "options": [
            [
              "server",
              "DHCP Server"
            ],
            [
              "relay",
              "DHCP Relay"
            ],
            [
              "disabled",
              "Disabled"
            ]
          ],
          "default": "server"
        },
        {
          "label": "Pool start",
          "name": "pool_start",
          "type": "text",
          "placeholder": "192.168.1.2",
          "validate": "ipv4-unicast",
          "required": true,
          "showIf": {
            "mode": "server"
          }
        },
        {
          "label": "Pool end",
          "name": "pool_end",
          "type": "text",
          "placeholder": "192.168.1.254",
          "validate": "ipv4-unicast",
          "required": true,
          "showIf": {
            "mode": "server"
          }
        },
        {
          "label": "Subnet mask",
          "name": "mask",
          "type": "text",
          "placeholder": "255.255.255.0",
          "validate": "ipv4-mask",
          "required": true,
          "showIf": {
            "mode": "server"
          }
        },
        {
          "label": "Lease time (s)",
          "name": "lease",
          "type": "number",
          "placeholder": "86400",
          "min": 60,
          "max": 604800,
          "showIf": {
            "mode": "server"
          }
        },
        {
          "label": "Gateway",
          "name": "gateway",
          "type": "text",
          "placeholder": "192.168.1.1",
          "validate": "ipv4-unicast",
          "showIf": {
            "mode": "server"
          }
        },
        {
          "label": "Domain",
          "name": "domain",
          "type": "text",
          "validate": "hostname",
          "showIf": {
            "mode": "server"
          }
        },
        {
          "label": "DNS option",
          "name": "dns_opt",
          "type": "select",
          "options": [
            [
              "0",
              "Auto (from WAN)"
            ],
            [
              "1",
              "Manual"
            ]
          ],
          "default": "0",
          "showIf": {
            "mode": "server"
          }
        },
        {
          "label": "DNS 1",
          "name": "dns1",
          "type": "text",
          "validate": "ipv4-unicast",
          "required": true,
          "showIf": {
            "dns_opt": "1"
          }
        },
        {
          "label": "DNS 2",
          "name": "dns2",
          "type": "text",
          "validate": "ipv4-unicast",
          "showIf": {
            "dns_opt": "1"
          }
        },
        {
          "label": "DNS 3",
          "name": "dns3",
          "type": "text",
          "validate": "ipv4-unicast",
          "showIf": {
            "dns_opt": "1"
          }
        },
        {
          "label": "Relay server IP",
          "name": "relay",
          "type": "text",
          "validate": "ipv4-unicast",
          "required": true,
          "showIf": {
            "mode": "relay"
          }
        }
      ]
    },
    {
      "kind": "table",
      "title": "MAC-based DHCP reservations",
      "group": "macbased",
      "listPath": "entries",
      "rowKey": "idx",
      "columns": [
        { "label": "#", "path": "idx" },
        { "label": "MAC", "path": "mac" },
        { "label": "IP", "path": "ip" }
      ],
      "add": {
        "action": "macbased_add",
        "label": "Add binding",
        "fields": [
          { "label": "MAC", "name": "mac", "type": "text", "validate": "mac", "required": true },
          { "label": "IP", "name": "ip", "type": "text", "validate": "ipv4-unicast", "required": true }
        ]
      },
      "del": {
        "action": "macbased_delete",
        "argName": "idx",
        "confirm": "Delete this binding?"
      }
    }
  ]
});

ONT_PAGES.push({
  "id": "lan-leases",
  "cat": "lan",
  "title": "DHCP Clients",
  "role": "user",
  "poll": 8000,
  "desc": "Active DHCP leases.",
  "sections": [
    {
      "kind": "rowtable",
      "title": "Leases",
      "group": "dhcp_leases",
      "path": "leases",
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
          "label": "Expires",
          "path": "expires"
        }
      ]
    }
  ]
});
