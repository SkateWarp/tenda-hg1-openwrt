/* ===== "ABOUT" top-menu page ===== */
window.ONT_PAGES = window.ONT_PAGES || [];

ONT_PAGES.push({
  "id": "about-zeravla",
  "cat": "about",
  "title": "About...",
  "role": "user",
  "desc": "Project information, and version details.",
  "sections": [
    {
      "kind": "about",
      "title": "Firmware project",
      "mark": "🐶",
      "lead": "Independent firmware for RTL9602C-based optical network terminals.",
      "body": "Its responsive management interface provides native controls for WAN, PON, OMCI, networking, security, and recovery. Hardware information stays clear, stock behavior remains reliable, and everyday operation is faster and easier to verify.",
      "facts": [
        {
          "label": "Platform",
          "value": "RTL9602C | 32 MB DDR2 | 8Mbit"
        },
        {
          "label": "Project version",
          "value": "1.9.0-ZRV1 — DO"
        },
        {
          "label": "Based on",
          "value": "Mongoose Web server 7.23"
        },
        {
          "label": "Author",
          "value": "Zeravlá",
          "href": "https://zerav.la"
        }
      ],
      "foundation": {
        "logo": "/assets/open-pon-foundation.svg?v=131",
        "alt": "Open PON Foundation — Opening the future of network connectivity",
        "title": "Part of the Open PON Foundation",
        "body": "This firmware and its management interface are developed as part of the Open PON Foundation."
      },
      "note": "Built through hardware research, reverse engineering, measurement, and testing on real optical networks."
    }
  ]
});
