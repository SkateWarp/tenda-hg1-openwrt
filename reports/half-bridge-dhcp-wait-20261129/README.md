# Half-bridge DHCP readiness

Port policy 21 checked for the DHCP process up to 30 times with a fractional sleep between checks. Both the full and Ethernet-base MIPS images use a BusyBox build with fractional durations disabled. In both guests, an absent process caused all 30 sleeps to fail. A cold start could therefore exhaust the polling loop before procd launched dnsmasq. Shutdown had the same timing problem while a process was still exiting.

Port policy 22 checks the service immediately and retries once per second for up to three seconds. An already established state returns on the first check. The process check still verifies that the PID belongs to the dnsmasq instance using the half-bridge configuration.

Both r19 filesystems were booted under a substitute MIPS Malta kernel. In an isolated service instance, procd was first asked to start dnsmasq after a one-second delay, then asked to stop it after the same delay. The corrected function observed the cold start, stop and a subsequent restart in both images. Ten deterministic shell cases cover immediate transitions, the last allowed check, a state that never arrives and a failed timer for both directions. The qualification used synthetic settings and left the physical device untouched.
