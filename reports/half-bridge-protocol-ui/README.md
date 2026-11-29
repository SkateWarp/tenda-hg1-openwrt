# PPPoE half bridge in the Interfaces editor

The paired Ethernet base already included the netifd `pppoe_half` backend from port-policy 23. Its Interfaces editor could load the standard PPPoE protocol but received HTTP 404 for `protocol/pppoe_half.js`. The full image carried that file inside the optional optical LuCI app. Both observations were checked against the files and native package databases from the signed image pair.

The standalone `luci-proto-pppoe-half` package supplies the existing form through the standard LuCI protocol directory. Its dependencies are the network editor, the standard PPP protocol package, the port-policy backend and libc. The shared source recipe preserves APK file ownership through upgrades. The Ethernet build selects the package, and version 40 of the optional LuCI app depends on it. Routed PPPoE stays in its standard `luci-proto-ppp` package.

The target-native package manager installed the 1,477-byte package into a copy of the exact Ethernet rootfs. It added one package, kept the optical module and provisioning software absent and reopened the package database successfully. On a full rootfs copy, the test first installed the signed port-policy 24 and LuCI app 39 predecessors. A normal APK transaction transferred the single protocol file to the standalone package while upgrading the app to 40. Removing the optional app afterwards preserved the form and its ownership. The transferred file matched the previous version byte for byte. The OpenWrt rootfs copies were managed by the native APK tool on the host with guest scripts disabled.

A JavaScript fixture executed the transferred module and checked WAN eligibility, the Ethernet client MAC fields and the registered backend. Browser interaction with the newly packaged protocol and an end-to-end PPP session were outside this packaging test. The published paired images retain their original contents. [Rootfs ownership and upgrade receipt](ownership-and-upgrade.json)

## Integrated Ethernet image

On the integrated Ethernet image two independent Windows Chrome sessions opened the WAN editor under Network → Interfaces. Both the standard PPPoE and PPPoE half bridge were present. Selecting the half-bridge entry displayed the protocol switch control. The guest retained DHCP throughout this read and select trial. The GPON kernel module and its LuCI application were absent. The [integrated browser receipt](integrated-interfaces.json) records the image, substitute MIPS kernel, browser versions, protocol modules and network RPC methods.

## Saving and applying the WAN protocol

The Ethernet base also passed a complete edit on a fresh guest. Starting with DHCP, the browser selected PPPoE half bridge, entered a synthetic Ethernet client MAC, and saved and applied the form. After a page reload, the editor retained the half-bridge protocol and client MAC. The guest console independently confirmed both committed UCI values. Switching the same WAN back to ordinary PPPoE also persisted after reloading the page. The change preserved the stored handoff MAC for the next use of half bridge. Both checks found zero pending UCI changes. The [save and apply receipt](integrated-save-apply.json) records the configuration transitions and independent readbacks. PPP session negotiation and traffic were outside this test.
