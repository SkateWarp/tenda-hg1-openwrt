/* ===== "DIAGNOSTICS" top-menu pages =====
 * Edit THIS file to add/change/remove pages under the "diagnostics" menu.
 * Each page is one ONT_PAGES.push({...}). Reload the browser after editing. */
window.ONT_PAGES = window.ONT_PAGES || [];

ONT_PAGES.push({
  "id": "diag",
  "cat": "diagnostics",
  "title": "Network Diagnostics",
  "role": "user",
  "desc": "Ping and traceroute (IPv4/IPv6).",
  "sections": [
    {
      "kind": "diag"
    }
  ]
});

ONT_PAGES.push({
  "id": "svc-mirror",
  "cat": "diagnostics",
  "title": "Port Mirror",
  "poll": 8000,
  "desc": "Diagnostic port mirroring.",
  "sections": [
    {
      "kind": "actionform",
      "title": "Set mirror",
      "span2": true,
      "action": "mirror_set",
      "load": { "group": "mirror" },
      "submit": "Apply",
      "hint": "Copy monitored traffic to the LAN port for packet capture. Changes apply immediately.",
      "details": "Including OMCI also mirrors OLT-to-ONT management frames through the RTL OMCI driver; ordinary switch mirroring cannot see those frames.",
      "togglePosition": "bottom",
      "fields": [
        {
          "label": "Mirror traffic to",
          "name": "port",
          "type": "select",
          "options": [
            [ "0", "Off (disabled)" ],
            [ "1", "LAN port" ]
          ]
        },
        {
          "label": "Include OMCI management frames",
          "name": "omci",
          "type": "checkbox"
        }
      ]
    }
  ]
});
