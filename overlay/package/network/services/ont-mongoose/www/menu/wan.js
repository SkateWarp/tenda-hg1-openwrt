/* ===== "WAN" top-menu pages =====
 * Edit THIS file to add/change/remove pages under the "wan" menu.
 * Each page is one ONT_PAGES.push({...}). Reload the browser after editing. */
window.ONT_PAGES = window.ONT_PAGES || [];

ONT_PAGES.push({
  "id": "wan-conns",
  "cat": "wan",
  "role": "user",
  "userWrite": true,
  "title": "PON WAN connections",
  "poll": 6000,
  "desc": "Create, view and delete WAN connections (ATM_VC).",
  "sections": [
    {
      "kind": "table",
      "title": "Connections",
      "group": "wan_list",
      "listPath": "connections",
      "rowKey": "idx",
      "columns": [
        {
          "label": "#",
          "path": "idx"
        },
        {
          "label": "Mode",
          "path": "mode"
        },
        {
          "label": "NAT",
          "path": "napt",
          "fmt": "bool"
        },
        {
          "label": "Default",
          "path": "default_route",
          "fmt": "bool"
        },
        {
          "label": "VLAN",
          "path": "vid",
          "fmt": "vlan"
        },
        {
          "label": "802.1p",
          "path": "pcp"
        },
        {
          "label": "MTU",
          "path": "mtu"
        },
        {
          "label": "Mcast VLAN",
          "path": "mcast_vlan"
        },
        {
          "label": "MAC",
          "path": "mac"
        },
        {
          "label": "Status",
          "path": "enabled",
          "fmt": "bool"
        }
      ],
      "add": {
        "action": "wan_add",
        "label": "Create connection",
        "fields": [
          {
            "label": "Channel Mode",
            "name": "mode",
            "type": "select",
            "options": [
              [
                "ipoe",
                "IPoE"
              ],
              [
                "bridge",
                "Bridged"
              ],
              [
                "pppoe",
                "PPPoE"
              ]
            ],
            "default": "bridge"
          },
          {
            "label": "Enabled",
            "name": "enabled",
            "type": "checkbox",
            "default": "1"
          },
          {
            "label": "NAT (NAPT)",
            "name": "napt",
            "type": "checkbox",
            "default": "1",
            "showIf": {
              "mode": ["ipoe", "pppoe"]
            }
          },
          {
            "label": "Default route",
            "name": "default_route",
            "type": "checkbox",
            "default": "1",
            "showIf": {
              "mode": ["ipoe", "pppoe"]
            }
          },
          {
            "label": "VLAN",
            "name": "vlan",
            "type": "checkbox",
            "default": "1"
          },
          {
            "label": "VLAN ID",
            "name": "vid",
            "type": "number",
            "placeholder": "100",
            "min": 1,
            "max": 4094,
            "required": true,
            "showIf": { "vlan": "1" }
          },
          {
            "label": "802.1p",
            "name": "pcp",
            "type": "select",
            "options": [
              [
                "0",
                "0"
              ],
              [
                "1",
                "1"
              ],
              [
                "2",
                "2"
              ],
              [
                "3",
                "3"
              ],
              [
                "4",
                "4"
              ],
              [
                "5",
                "5"
              ],
              [
                "6",
                "6"
              ],
              [
                "7",
                "7"
              ]
            ],
            "default": "0",
            "showIf": { "vlan": "1" }
          },
          {
            "label": "MTU",
            "name": "mtu",
            "type": "number",
            "placeholder": "1500",
            "min": 576,
            "max": 1500
          },
          {
            "label": "Mcast VLAN (IPTV)",
            "name": "mcast_vlan",
            "type": "number",
            "placeholder": "0 = none",
            "min": 0,
            "max": 4094
          },
          {
            "label": "IP version",
            "name": "ip_proto",
            "type": "select",
            "options": [["v4", "IPv4"], ["v6", "IPv6"], ["dual", "IPv4 + IPv6"]],
            "default": "v4",
            "showIf": { "mode": ["ipoe", "pppoe"] }
          },
          {
            "label": "WAN IP",
            "name": "wan_ip_type",
            "type": "select",
            "options": [
              [
                "dhcp",
                "DHCP"
              ],
              [
                "fixed",
                "Fixed IP"
              ]
            ],
            "default": "dhcp",
            "showIf": {
              "mode": "ipoe"
            }
          },
          {
            "label": "Local IP",
            "name": "local_ip",
            "type": "text",
            "placeholder": "10.0.0.2",
            "validate": "ipv4-unicast",
            "required": true,
            "showIf": {
              "mode": "ipoe",
              "wan_ip_type": "fixed"
            }
          },
          {
            "label": "Remote IP",
            "name": "remote_ip",
            "type": "text",
            "placeholder": "10.0.0.1",
            "validate": "ipv4-unicast",
            "showIf": {
              "mode": "ipoe",
              "wan_ip_type": "fixed"
            }
          },
          {
            "label": "Subnet",
            "name": "subnet",
            "type": "text",
            "placeholder": "255.255.255.0",
            "validate": "ipv4-mask",
            "required": true,
            "showIf": {
              "mode": "ipoe",
              "wan_ip_type": "fixed"
            }
          },
          {
            "label": "DNS 1",
            "name": "dns1",
            "type": "text",
            "placeholder": "8.8.8.8",
            "validate": "ipv4-unicast",
            "showIf": {
              "mode": "ipoe",
              "wan_ip_type": "fixed"
            }
          },
          {
            "label": "DNS 2",
            "name": "dns2",
            "type": "text",
            "placeholder": "1.1.1.1",
            "validate": "ipv4-unicast",
            "showIf": {
              "mode": "ipoe",
              "wan_ip_type": "fixed"
            }
          },
          {
            "label": "IPv6 addressing",
            "name": "ipv6_mode",
            "type": "select",
            "options": [["slaac", "SLAAC (stateless auto)"], ["dhcpv6", "DHCPv6 client"], ["static", "Static"]],
            "default": "slaac",
            "showIf": { "ip_proto": ["v6", "dual"] }
          },
          {
            "label": "DHCPv6 request",
            "name": "ipv6_req",
            "type": "select",
            "options": [["iana", "Address (IA-NA)"], ["iapd", "Prefix delegation (IA-PD)"], ["both", "Address + Prefix"]],
            "default": "both",
            "showIf": { "ip_proto": ["v6", "dual"], "ipv6_mode": "dhcpv6" }
          },
          {
            "label": "IPv6 address",
            "name": "ipv6_addr",
            "type": "text",
            "placeholder": "2001:db8::2",
            "validate": "ipv6",
            "required": true,
            "showIf": { "ip_proto": ["v6", "dual"], "ipv6_mode": "static" }
          },
          {
            "label": "IPv6 prefix length",
            "name": "ipv6_plen",
            "type": "number",
            "placeholder": "64",
            "min": 1,
            "max": 128,
            "required": true,
            "showIf": { "ip_proto": ["v6", "dual"], "ipv6_mode": "static" }
          },
          {
            "label": "IPv6 gateway",
            "name": "ipv6_gw",
            "type": "text",
            "placeholder": "2001:db8::1",
            "validate": "ipv6",
            "showIf": { "ip_proto": ["v6", "dual"], "ipv6_mode": "static" }
          },
          {
            "label": "IPv6 DNS 1",
            "name": "ipv6_dns1",
            "type": "text",
            "placeholder": "2001:4860:4860::8888",
            "validate": "ipv6",
            "showIf": { "ip_proto": ["v6", "dual"] }
          },
          {
            "label": "IPv6 DNS 2",
            "name": "ipv6_dns2",
            "type": "text",
            "placeholder": "2606:4700:4700::1111",
            "validate": "ipv6",
            "showIf": { "ip_proto": ["v6", "dual"] }
          },
          {
            "label": "PPPoE username",
            "name": "user",
            "type": "text",
            "maxLength": 63,
            "required": true,
            "showIf": {
              "mode": "pppoe"
            }
          },
          {
            "label": "PPPoE password",
            "name": "pass",
            "type": "password",
            "maxLength": 29,
            "placeholder": "blank = keep current when editing",
            "showIf": {
              "mode": "pppoe"
            }
          },
          {
            "label": "AC-Name",
            "name": "acname",
            "type": "text",
            "maxLength": 28,
            "showIf": {
              "mode": "pppoe"
            }
          },
          {
            "label": "Service-Name",
            "name": "service",
            "type": "text",
            "maxLength": 28,
            "showIf": {
              "mode": "pppoe"
            }
          }
        ]
      },
      "del": {
        "action": "wan_delete",
        "argName": "idx",
        "confirm": "Delete this WAN connection?"
      },
      "editAction": "wan_edit",
      "rowToggle": {
        "field": "enabled",
        "onAction": "wan_enable",
        "offAction": "wan_disable",
        "argName": "idx"
      }
    }
  ]
});
