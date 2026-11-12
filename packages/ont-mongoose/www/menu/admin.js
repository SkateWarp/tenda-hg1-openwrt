/* ===== "ADMIN" top-menu pages =====
 * Edit THIS file to add/change/remove pages under the "admin" menu.
 * Each page is one ONT_PAGES.push({...}). Reload the browser after editing. */
window.ONT_PAGES = window.ONT_PAGES || [];

ONT_PAGES.push({
  "id": "admin-tools",
  "cat": "admin",
  "role": "user",
  "title": "Maintenance",
  "desc": "Device lifecycle: re-provision, reboot, factory reset, config backup/restore and firmware upgrade.",
  "descUser": "Restart the ONT when needed.",
  "sections": [
    {
      "kind": "actions",
      "title": "Actions",
      "span2": true,
      "userWrite": true,
      "buttons": [
        {
          "label": "Re-provision OMCI",
          "action": "omci_reprovision",
          "role": "admin",
          "confirmTitle": "Re-provision OMCI?",
          "confirmLabel": "Re-provision",
          "confirm": "The optical link and WAN service will be interrupted briefly while the ONT registers again."
        },
        {
          "label": "Reboot device",
          "action": "reboot",
          "danger": true,
          "reboots": true,
          "confirmTitle": "Reboot device?",
          "confirmLabel": "Reboot",
          "confirm": "Management and network service will be unavailable while the device restarts."
        },
        {
          "label": "Factory reset",
          "action": "factory_reset",
          "danger": true,
          "reboots": true,
          "role": "admin",
          "confirmTitle": "Restore factory defaults?",
          "confirmLabel": "Factory reset",
          "confirm": "All current configuration will be erased and the device will restart with its factory defaults."
        }
      ]
    },
    {
      "kind": "form",
      "title": "Device identity",
      "role": "admin",
      "hint": "Hostname used on the LAN and shell prompt.",
      "details": "Applied immediately and restored from the persistent device-name setting at boot.",
      "save": true,
      "fields": [
        {
          "label": "Hostname",
          "key": "system.hostname",
          "type": "text",
          "placeholder": "ONT",
          "validate": "hostname",
          "maxLength": 15,
          "required": true
        }
      ]
    },
    {
      "kind": "backup",
      "title": "Backup / Restore",
      "role": "admin"
    },
    {
      "kind": "fwupgrade",
      "title": "Firmware Upgrade",
      "role": "admin"
    },
    {
      "kind": "bootsecurity",
      "title": "Boot Security",
      "role": "admin",
      "span2": true
    }
  ]
});

ONT_PAGES.push({
  "id": "admin-mypassword",
  "cat": "admin",
  "title": "My Password",
  "role": "user",
  "userOnly": true,
  "userWrite": true,
  "desc": "Change your own account login password.",
  "sections": [
    {
      "kind": "actionform",
      "title": "Change password",
      "span2": true,
      "action": "passwd_self",
      "submit": "Change password",
      "fields": [
        {
          "label": "Current password",
          "name": "old",
          "type": "password"
        },
        {
          "label": "New password",
          "name": "new",
          "type": "password"
        },
        {
          "label": "Confirm new password",
          "name": "confirm",
          "type": "password"
        }
      ]
    }
  ]
});

ONT_PAGES.push({
  "id": "admin-password",
  "cat": "admin",
  "title": "Accounts & Passwords",
  "desc": "Manage administrator and user credentials.",
  "sections": [
    {
      "kind": "status",
      "title": "Accounts",
      "span2": true,
      "wide": true,
      "group": "accounts",
      "fields": [
        {
          "label": "Administrator",
          "path": "admin_name"
        },
        {
          "label": "Administrator authentication",
          "path": "admin_auth_mode"
        },
        {
          "label": "User",
          "path": "user_name"
        }
      ]
    },
    {
      "kind": "actionform",
      "title": "Rename accounts",
      "span2": true,
      "action": "rename_accounts",
      "submit": "Rename",
      "hint": "Change the login usernames. Passwords are not affected: the administrator keeps its selected dynamic/static mode, and the user keeps its current password.",
      "load": { "group": "accounts" },
      "fields": [
        { "label": "Administrator username", "name": "admin_name" },
        { "label": "User username", "name": "user_name" }
      ]
    },
    {
      "kind": "actionform",
      "title": "Administrator authentication",
      "span2": true,
      "action": "admin_auth_set",
      "submit": "Apply authentication mode",
      "hint": "Dynamic mode uses the per-device daily password. Static mode uses the password you set here. The selected credential applies to both the web interface and SSH immediately.",
      "details": "Only the administrator account is permitted over SSH in either mode. The setting and static password persist across reboot and firmware-bank changes.",
      "load": { "group": "accounts" },
      "fields": [
        {
          "label": "Use a static administrator password",
          "name": "static",
          "loadKey": "admin_auth_static",
          "type": "checkbox"
        },
        {
          "label": "Current administrator password",
          "name": "current",
          "type": "password",
          "maxLength": 30,
          "showIf": { "static": "1" }
        },
        {
          "label": "New static password",
          "name": "new",
          "type": "password",
          "maxLength": 30,
          "showIf": { "static": "1" }
        },
        {
          "label": "Confirm static password",
          "name": "confirm",
          "type": "password",
          "maxLength": 30,
          "showIf": { "static": "1" }
        }
      ]
    },
    {
      "kind": "actionform",
      "title": "Change user password",
      "span2": true,
      "action": "passwd_user",
      "submit": "Change password",
      "fields": [
        {
          "label": "Current password",
          "name": "old",
          "type": "password"
        },
        {
          "label": "New password",
          "name": "new",
          "type": "password"
        },
        {
          "label": "Confirm new password",
          "name": "confirm",
          "type": "password"
        }
      ]
    }
  ]
});

ONT_PAGES.push({
  "id": "admin-acl",
  "cat": "admin",
  "role": "user",
  "title": "Access Control (ACL)",
  "poll": 8000,
  "maxColumns": 2,
  "desc": "Control management access by interface, source, service and policy.",
  "sections": [
    {
      "kind": "toggles",
      "title": "Master switch",
      "role": "admin",
      "span2": true,
      "group": "acl",
      "items": [
        {
          "label": "ACL enforcement enabled",
          "path": "enabled",
          "action": "acl_cap_set",
          "argName": "enabled"
        }
      ]
    },
    {
      "kind": "service",
      "title": "Remote shell (SSH / SFTP — dropbear)",
      "role": "admin",
      "span2": false,
      "hint": "Start or stop SSH/SFTP, or change its listening port.",
      "details": "Changing the port restarts SSH immediately. The service state and port persist through rc33. SSH and web management cannot share a listening port.",
      "group": "ssh",
      "action": "ssh_set",
      "portLabel": "SSH port",
      "warn": "Stop the SSH server? SSH and SFTP will remain unavailable until you start it again from this page."
    },
    {
      "kind": "service",
      "title": "Web management server",
      "role": "admin",
      "span2": false,
      "hint": "Change the listening port for this web interface.",
      "details": "Changing the port restarts the web server and reconnects this page automatically. SSH and web management cannot share a listening port.",
      "group": "web",
      "action": "web_set",
      "reconnect": true,
      "portLabel": "Web port"
    },
    {
      "kind": "table",
      "title": "Rules",
      "userWrite": true,
      "userProtectedTcpPorts": [22, 80],
      "hint": "Limited users may manage ACL rules except TCP ports 22 and 80, which require an administrator.",
      "group": "acl",
      "listPath": "rules",
      "rowKey": "idx",
      "columns": [
        {
          "label": "Interface",
          "path": "iface"
        },
        {
          "label": "From (start)",
          "path": "src_start"
        },
        {
          "label": "From (end)",
          "path": "src_end"
        },
        {
          "label": "Proto",
          "path": "proto"
        },
        {
          "label": "Port",
          "path": "port"
        },
        {
          "label": "Action",
          "path": "action"
        }
      ],
      "add": {
        "action": "acl_add",
        "label": "Add rule",
        "fields": [
          {
            "label": "Interface",
            "name": "iface",
            "type": "select",
            "options": [
              [
                "any",
                "All interfaces"
              ],
              [
                "br0",
                "LAN only"
              ],
              [
                "nas0_0",
                "PON / WAN only"
              ]
            ],
            "default": "any"
          },
          {
            "label": "Service",
            "name": "service",
            "type": "select",
            "options": [
              [
                "custom",
                "Custom"
              ],
              [
                "web",
                "HTTP (80, admin only)"
              ],
              [
                "https",
                "HTTPS (443)"
              ],
              [
                "ssh",
                "SSH (22, admin only)"
              ],
              [
                "ftp",
                "FTP (21)"
              ],
              [
                "snmp",
                "SNMP (161/udp)"
              ],
              [
                "ping",
                "Ping (icmp)"
              ]
            ],
            "default": "custom"
          },
          {
            "label": "Protocol",
            "name": "proto",
            "type": "select",
            "options": [
              [
                "tcp",
                "TCP"
              ],
              [
                "udp",
                "UDP"
              ],
              [
                "icmp",
                "ICMP"
              ]
            ],
            "default": "tcp",
            "showIf": {
              "service": "custom"
            }
          },
          {
            "label": "Port",
            "name": "port",
            "type": "number",
            "min": 1,
            "max": 65535,
            "placeholder": "e.g. 8080",
            "required": true,
            "showIf": {
              "service": "custom"
            }
          },
          {
            "label": "From IP (start)",
            "name": "src_start",
            "type": "text",
            "placeholder": "0.0.0.0 = any",
            "validate": "ipv4"
          },
          {
            "label": "From IP (end)",
            "name": "src_end",
            "type": "text",
            "placeholder": "blank = same as start",
            "validate": "ipv4"
          },
          {
            "label": "Action",
            "name": "verdict",
            "type": "select",
            "options": [
              [
                "accept",
                "Allow"
              ],
              [
                "drop",
                "Deny"
              ]
            ],
            "default": "accept"
          }
        ]
      },
      "del": {
        "action": "acl_delete",
        "argName": "idx",
        "confirm": "Delete this ACL rule?"
      }
    }
  ]
});

ONT_PAGES.push({
  "id": "admin-time",
  "cat": "admin",
  "role": "user",
  "userWrite": true,
  "title": "Time / NTP",
  "poll": 10000,
  "desc": "System clock and NTP servers.",
  "sections": [
    {
      "kind": "status",
      "title": "Clock",
      "span2": true,
      "wide": true,
      "group": "time",
      "fields": [
        {
          "label": "Current time",
          "path": "time"
        },
        {
          "label": "NTP",
          "path": "ntp_enabled",
          "fmt": "bool",
          "tag": true
        },
        {
          "label": "DST",
          "path": "dst",
          "fmt": "bool",
          "tag": true
        }
      ]
    },
    {
      "kind": "actionform",
      "title": "NTP settings",
      "span2": true,
      "action": "ntp_apply",
      "load": { "group": "time" },
      "browserTimezone": true,
      "submit": "Apply",
      "fields": [
        {
          "label": "Enable NTP",
          "name": "ntp_enabled",
          "type": "checkbox"
        },
        {
          "label": "Daylight saving (DST)",
          "name": "dst",
          "type": "checkbox"
        },
        {
          "label": "Timezone",
          "name": "tz_index",
          "type": "select",
          "options": [["0","Eniwetok Island (UTC-12:00)"],["1","Samoa (UTC-11:00)"],["2","Hawaii (UTC-10:00)"],["3","Marquesas Islands (UTC-09:30)"],["4","Alaska (UTC-09:00)"],["5","San Francisco (UTC-08:00)"],["6","Denver (UTC-07:00)"],["7","Chicago/Winnipeg (UTC-06:00)"],["8","New York/Ottawa (UTC-05:00)"],["9","Chile (UTC-04:00)"],["10","St Johns (UTC-03:30)"],["11","Miquelon/Brazil (UTC-03:00)"],["12","Mid-Atlantic (UTC-02:00)"],["13","Azores (UTC-01:00)"],["14","Greenwich Mean Time (UTC+00:00)"],["15","Germany/France/Belgium (UTC+01:00)"],["16","Kaliningrad (UTC+02:00)"],["17","Moscow/St.Petersburg (UTC+03:00)"],["18","Tehran (UTC+03:30)"],["19","Oman/Mauritania/Reunion (UTC+04:00)"],["20","Kabul (UTC+04:30)"],["21","Pakistan/Maldives (UTC+05:00)"],["22","Chennai/Kolkata/Mumbai/New Delhi (UTC+05:30)"],["23","Kathmandu (UTC+05:45)"],["24","Colombo (UTC+06:00)"],["25","Yangon (UTC+06:30)"],["26","Bangkok/Jakarta (UTC+07:00)"],["27","Beijing/Hong Kong/Taipei (UTC+08:00)"],["28","Eucla (UTC+08:45)"],["29","Tokyo/Pyongyang (UTC+09:00)"],["30","Adelaide (UTC+09:30)"],["31","Sydney/Guam (UTC+10:00)"],["32","Lord Howe Island (UTC+10:30)"],["33","Norfolk (UTC+11:00)"],["34","Wellington (UTC+12:00)"],["35","Chatham (UTC+12:45)"],["36","Apia (UTC+13:00)"],["37","Christmas Island (UTC+14:00)"]]
        },
        {
          "label": "Primary server",
          "name": "server_id",
          "type": "select",
          "options": [
            [
              "0",
              "Server 1"
            ],
            [
              "1",
              "Server 2"
            ]
          ]
        },
        {
          "label": "NTP server 1",
          "name": "server1",
          "type": "text",
          "placeholder": "pool.ntp.org",
          "validate": "host-or-ip",
          "maxLength": 78
        },
        {
          "label": "NTP server 2",
          "name": "server2",
          "type": "text",
          "validate": "host-or-ip",
          "maxLength": 78
        },
        {
          "label": "Source interface",
          "name": "ext_itf",
          "type": "select",
          "default": "65535",
          "optionsSource": {
            "group": "wan_list",
            "path": "connections",
            "value": "itf_id",
            "prepend": [["65535", "Any WAN interface"]]
          }
        }
      ]
    },
    {
      "kind": "actionform",
      "title": "Set clock manually",
      "span2": true,
      "action": "set_time",
      "submit": "Set time",
      "fields": [
        {
          "label": "Year",
          "name": "year",
          "type": "number",
          "placeholder": "2026",
          "min": 2000,
          "max": 2099,
          "required": true
        },
        {
          "label": "Month",
          "name": "month",
          "type": "number",
          "placeholder": "1-12",
          "min": 1,
          "max": 12,
          "required": true
        },
        {
          "label": "Day",
          "name": "day",
          "type": "number",
          "placeholder": "1-31",
          "min": 1,
          "max": 31,
          "required": true
        },
        {
          "label": "Hour",
          "name": "hour",
          "type": "number",
          "placeholder": "0-23",
          "min": 0,
          "max": 23,
          "required": true
        },
        {
          "label": "Minute",
          "name": "minute",
          "type": "number",
          "placeholder": "0-59",
          "min": 0,
          "max": 59,
          "required": true
        },
        {
          "label": "Second",
          "name": "second",
          "type": "number",
          "placeholder": "0-59",
          "min": 0,
          "max": 59,
          "required": true
        }
      ]
    }
  ]
});

ONT_PAGES.push({
  "id": "admin-deviceinfo",
  "cat": "admin",
  "role": "user",
  "title": "Device Info / Cloning",
  "titleUser": "Device Info",
  "titleLegacy": "Device Info",
  "descUser": "Device identity, GPON registration and operating mode.",
  "desc": "Identity, PON protocol, GPON authentication and OLT compatibility settings.",
  "descLegacy": "Read-only identity status and operational controls available in Legacy mode.",
  "sections": [
    {
      "kind": "status",
      "title": "Current identity and registration",
      "groups": [ "deviceinfo", "gpon" ],
      "span2": true,
      "wide": true,
      "fields": [
        {
          "label": "Device type",
          "path": "device_type"
        },
        {
          "label": "Configured PON protocol",
          "path": "pon_mode_label"
        },
        {
          "label": "Vendor",
          "path": "vendor"
        },
        {
          "label": "Serial (SN)",
          "path": "sn"
        },
        {
          "label": "ELAN MAC",
          "path": "elan_mac"
        },
        {
          "label": "PON state",
          "path": "state"
        },
        {
          "label": "Firmware",
          "path": "fw_version"
        },
        {
          "label": "Authentication",
          "path": "auth"
        }
      ]
    },
    {
      "kind": "actionset",
      "title": "Device identity",
      "hideInLegacy": true,
      "columns": 2,
      "items": [
        {
          "title": "Serial number and MAC",
          "hint": "Both values apply live and persist. A MAC change briefly reconnects the LAN after the save response.",
          "action": "deviceinfo_set",
          "load": { "group": "deviceinfo" },
          "fields": [
            {
              "label": "GPON SN",
              "name": "gpon_sn",
              "type": "text",
              "placeholder": "TDTCxxxxxxxx"
            },
            {
              "label": "ELAN MAC (xx:xx:..)",
              "name": "elan_mac",
              "type": "text",
              "placeholder": "00:11:22:33:44:55"
            }
          ]
        },
        {
          "title": "ONU vendor ID (OMCI)",
          "hint": "Four-character vendor ID reported through OMCI.",
          "details": "Stored as PON_VENDOR_ID and written to the running ME 256 Vendor ID with readback verification.",
          "action": "pon_vendor_set",
          "load": { "group": "deviceinfo" },
          "fields": [
            {
              "label": "PON vendor ID (4 chars)",
              "name": "pon_vendor",
              "type": "text",
              "placeholder": "e.g. HWTC"
            }
          ]
        }
      ]
    },
    {
      "kind": "actionset",
      "title": "GPON authentication",
      "hideInLegacy": true,
      "columns": 2,
      "items": [
        {
          "title": "LOID credentials",
          "hint": "Logical ONU ID and password the OLT authenticates the ONU with.",
          "action": "gpon_set_loid",
          "load": { "group": "gpon_auth" },
          "fields": [
            {
              "label": "LOID",
              "name": "loid",
              "type": "text"
            },
            {
              "label": "LOID password",
              "name": "password",
              "type": "text"
            }
          ]
        },
        {
          "title": "PLOAM password",
          "action": "gpon_set_ploam",
          "load": { "group": "gpon_ploam" },
          "fields": [
            {
              "label": "PLOAM password (ASCII, max 10 chars)",
              "name": "password",
              "type": "text"
            }
          ]
        }
      ]
    },
    {
      "kind": "actionset",
      "title": "Operating modes",
      "columns": 2,
      "items": [
        {
          "title": "Special ISP profile",
          "hideInLegacy": true,
          "hint": "Apply or remove an OLT compatibility profile. Changes persist and are applied to the running OMCI MIB.",
          "details": "AS6400 overrides ME 280 rate descriptors 1-5. It requires GPON and selects Hybrid Device Mode when needed; both modes remain pinned until the profile is cleared. None restores the stock OMCI seed and unlocks both selectors.",
          "action": "isp_omci",
          "load": { "group": "ispcfg" },
          "reviewWarning": {
            "field": "isp",
            "value": "as6400",
            "text": "AS6400 overrides OMCI MIB/ME 280 instances 1-5. It requires GPON, sets Device Mode to Hybrid when needed, and pins both modes until this profile is cleared."
          },
          "fields": [
            {
              "label": "ISP profile",
              "name": "isp",
              "type": "select",
              "options": [["none", "None (default)"], ["as6400", "AS6400"]]
            }
          ]
        },
        {
          "role": "admin",
          "title": "PON protocol",
          "hint": "Optical access stack selected at the next reboot.",
          "details": "GPON loads OMCI; EPON loads MPCP/OAM. P2P Ethernet loads neither PON stack. xPON describes the dual-protocol hardware and its detector, not another selectable protocol.",
          "action": "pon_mode_set",
          "reboot": true,
          "load": { "group": "deviceinfo" },
          "lockWhen": {
            "path": "pon_mode_pinned",
            "tooltip": true,
            "text": "Pinned to GPON by the active AS6400 profile. Clear that profile before changing the PON protocol."
          },
          "fields": [
            {
              "label": "Protocol (PON_MODE)",
              "name": "pon_mode",
              "type": "select",
              "options": [
                [ "1", "GPON / OMCI (1)" ],
                [ "2", "EPON / MPCP + OAM (2)" ],
                [ "3", "P2P Ethernet / media converter (3)" ]
              ]
            }
          ]
        },
        {
          "title": "Device mode",
          "userWrite": true,
          "hint": "The OMCI mode changes live and persists; reboot completes any forwarding-stack transition.",
          "details": "SFU, HGU and Hybrid update the running OMCI datapath immediately. Some vendor driver state is selected during boot, so a reboot remains required for a complete mode transition.",
          "action": "set_devmode",
          "reboot": true,
          "load": { "group": "deviceinfo" },
          "lockWhen": {
            "path": "mode_pinned",
            "tooltip": true,
            "text": "Pinned to Hybrid by the active AS6400 profile. Clear that profile before changing Device Mode."
          },
          "fields": [
            {
              "label": "Device mode (DEVICE_TYPE)",
              "name": "mode",
              "type": "select",
              "options": [
                [ "sfu", "SFU / bridge (0)" ],
                [ "hgu", "HGU / router (1)" ],
                [ "hybrid", "Hybrid (2)" ]
              ]
            }
          ]
        },
        {
          "role": "admin",
          "title": "Fiber / SerDes mode",
          "hint": "Ethernet negotiation/rate used only when PON protocol is P2P.",
          "details": "The value always persists. If P2P is already active, saving retunes the live SerDes and briefly interrupts the link; in GPON or EPON it is stored for the next P2P start.",
          "action": "fiber_mode_set",
          "load": { "group": "fibermode" },
          "fields": [
            {
              "label": "P2P line mode (FIBER_MODE)",
              "name": "val",
              "type": "select",
              "options": [
                [ "0", "Board default (0)" ],
                [ "1", "1 Gbit/s autonegotiation (1)" ],
                [ "2", "Automatic rate (2)" ],
                [ "3", "Forced 1 Gbit/s (3)" ],
                [ "4", "Forced 100 Mbit/s (4)" ]
              ]
            }
          ]
        }
      ]
    },
    {
      "kind": "actionset",
      "title": "OMCI identity and compatibility",
      "hideInLegacy": true,
      "columns": 2,
      "layout": "omci-identity",
      "items": [
        {
          "title": "Software and model clone",
          "hint": "Software versions, model and traffic-management profile reported to the OLT.",
          "details": "Software versions map to ME 7 and the model/profile to ME 256/257. Supplying a software version selects Customized mode. Leaving both blank restores firmware defaults with a brief OMCI MIB rebuild. Changes are saved first, then applied and verified live.",
          "action": "omci_clone_set",
          "load": { "group": "omci_clone" },
          "fields": [
            { "label": "Software version 1", "name": "sw_ver1", "type": "text", "placeholder": "blank = firmware version (e.g. RP2522)" },
            { "label": "Software version 2", "name": "sw_ver2", "type": "text", "placeholder": "blank = firmware version (e.g. RP2523)" },
            { "label": "ONU model", "name": "model", "type": "text", "placeholder": "e.g. HG8546M" },
            { "label": "Traffic-mgmt option", "name": "tm_opt", "type": "select", "options": [ [ "0", "0 — priority" ], [ "1", "1 — rate" ], [ "2", "2 — priority + rate" ] ] }
          ]
        },
        {
          "title": "OMCC version (ONU2-G)",
          "hint": "OMCI protocol version reported to the OLT.",
          "details": "This is ME 257 ONU2-G OMCCVer. The running ME and persistent value update immediately; an already-registered OLT re-reads it only after re-registration.",
          "action": "omcc_set",
          "load": { "group": "omci_info" },
          "applyLive": {
            "action": "omcc_apply_live",
            "confirm": "OMCC saved. Apply it on the OLT now?\n\nThis re-registers the ONU so the OLT re-reads the new OMCC. Your connection drops briefly — internet for a few seconds, and this page may hang ~5–10 s while the switch reprograms, then it reconnects. It is NOT a reboot.\n\nCancel = the value still applies on the next reboot/registration."
          },
          "fields": [
            {
              "label": "OMCC version",
              "name": "omcc_ver",
              "loadKey": "omcc_cfg",
              "type": "select",
              "options": [
                [ "0x80", "0x80 (G.984.4, 2008)" ],
                [ "0x85", "0x85 (G.984.4 Amd.3)" ],
                [ "0x86", "0x86 (G.988, 2010)" ],
                [ "0xA0", "0xA0 (G.988, 2010)" ],
                [ "0xA1", "0xA1 (G.988 Amd.1, 2011)" ],
                [ "0xA2", "0xA2 (G.988 Amd.2, 2012)" ],
                [ "0xA3", "0xA3 (G.988, 2012)" ],
                [ "0xB0", "0xB0 (G.988, 2017)" ]
              ]
            }
          ]
        }
      ]
    },
    {
      "kind": "actionset",
      "title": "OMCI behavior and diagnostics",
      "columns": 2,
      "items": [
        {
          "title": "Result override",
          "hint": "Override OMCI result handling immediately and persist the choice.",
          "action": "omci_fake_set",
          "load": { "group": "omcifake" },
          "fields": [
            { "label": "Report successful OMCI results", "name": "enabled", "type": "checkbox" }
          ]
        },
        {
          "title": "Transparent VLAN",
          "hint": "Pass subscriber traffic without applying OLT VLAN rules.",
          "details": "This ignores ME 171 extended-VLAN rules by selecting Realtek transparent VLAN mode. It changes the data path immediately and persists.",
          "action": "omci_trans_set",
          "load": { "group": "omci_trans" },
          "fields": [
            { "label": "Pass VLANs transparently", "name": "enabled", "type": "checkbox" }
          ]
        },
        {
          "title": "OLT firmware protection",
          "hint": "Reject incompatible firmware images pushed by the OLT.",
          "details": "The OMCI download path reads this setting for each incoming transfer, so the next OLT push uses it without a restart. Local web upgrades are unaffected and the setting persists.",
          "action": "fwlock_set",
          "load": { "group": "fwlock" },
          "fields": [
            { "label": "Block incompatible OLT firmware", "name": "on", "type": "checkbox" }
          ]
        },
        {
          "title": "Debug tracing",
          "hint": "Higher levels log more OLT/ONU traffic and consume temporary storage.",
          "action": "omci_debug_set",
          "load": { "group": "omcidbg" },
          "fields": [
            { "label": "Debug level", "name": "level", "type": "select", "options": [ [ "0", "0 — off" ], [ "1", "1 — error" ], [ "2", "2 — warn" ], [ "3", "3 — info" ], [ "4", "4 — debug" ] ] }
          ]
        }
      ]
    }
  ]
});

ONT_PAGES.push({
  "id": "admin-advanced",
  "cat": "admin",
  "title": "Advanced",
  "advanced": true,
  "hideInLegacy": true,
  "desc": "Low-level identity values used by the platform, CWMP and OMCI at startup.",
  "sections": [
    {
      "kind": "advancedmode",
      "title": "Advanced mode",
      "span2": true
    },
    {
      "kind": "actionform",
      "title": "Raw identity parameters",
      "span2": true,
      "hint": "Values are validated against their real MIB widths. Saving updates the persistent hardware/current-setting regions; reboot to reload every startup consumer.",
      "details": "These fields are intentionally separate from the normal cloning controls. Blank RTK strings clear their optional override. OUI uses three hexadecimal bytes (for example 00,0A,C2), while RTK_DEVID_OUI uses the compact six-digit form (000AC2).",
      "action": "advanced_identity_set",
      "load": { "group": "advanced_identity" },
      "reboot": true,
      "fields": [
        { "label": "HW_CWMP_MANUFACTURER", "name": "hw_cwmp_manufacturer", "type": "text", "maxLength": 63, "placeholder": "e.g. fiberhome" },
        { "label": "HW_CWMP_PRODUCTCLASS", "name": "hw_cwmp_productclass", "type": "text", "maxLength": 20, "placeholder": "e.g. AN5506_04F1A" },
        { "label": "HW_HWVER", "name": "hw_hwver", "type": "text", "maxLength": 14, "placeholder": "e.g. WKE2.134.285F1A" },
        { "label": "OMCI_VEIP_SLOT_ID", "name": "omci_veip_slot_id", "type": "text", "maxLength": 3, "placeholder": "0–255" },
        { "label": "OUI", "name": "oui", "type": "text", "maxLength": 8, "placeholder": "e.g. 00,0A,C2" },
        { "label": "HW_SERIAL_NO", "name": "hw_serial_no", "type": "text", "maxLength": 63, "placeholder": "Hardware serial number" },
        { "label": "RTK_DEVID_MANUFACTURER", "name": "rtk_devid_manufacturer", "type": "text", "maxLength": 63, "placeholder": "e.g. fiberhome" },
        { "label": "RTK_DEVID_OUI", "name": "rtk_devid_oui", "type": "text", "maxLength": 6, "placeholder": "e.g. 000AC2" },
        { "label": "RTK_DEVID_PRODUCTCLASS", "name": "rtk_devid_productclass", "type": "text", "maxLength": 63, "placeholder": "e.g. AN5506_04F1A" },
        { "label": "RTK_DEVINFO_SPECVER", "name": "rtk_devinfo_specver", "type": "text", "maxLength": 63, "placeholder": "e.g. 1.0" },
        { "label": "RTK_DEVINFO_SWVER", "name": "rtk_devinfo_swver", "type": "text", "maxLength": 63, "placeholder": "e.g. RP2615" },
        { "label": "RTK_DEVINFO_HWVER", "name": "rtk_devinfo_hwver", "type": "text", "maxLength": 63, "placeholder": "e.g. WKE2.134.285F1A" }
      ]
    }
  ]
});
