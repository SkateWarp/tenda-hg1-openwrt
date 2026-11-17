# Factory reset with installed package retention

The image was built from signed source 9809328e1ee8fc180a2cd5a86307d5273c0fca37. The same SquashFS was tested with a MIPS Malta control kernel and an isolated 1 MiB JFFS2 overlay. Physical factory reset remains to be checked on the ONT.

The test installed two successive versions of a signed optional package, edited its settings and invoked the LuCI reset command through the file RPC. The reboot restored the defaults of the installed version, management settings and the project configuration. The APK database, requested package list, executable and kernel module files retained the same hashes. A simulated power interruption stopped the real apply loop after it removed an edited setting. The next boot completed the operation. The button handler used the same reset and left an explicitly removed package absent.

The test is in tools/qemu_factory_reset.py. Its interruption checkpoint exists only in a disposable QEMU overlay and restores the exact reset library before cutting power to the VM.

GLM 5.3 reviewed scoped SIP NAT at maximum effort through OpenCode Go. After checking the exact kernel and OpenWrt sources, the follow-up review specified a test that requires the first INVITE to create a media expectation. It also covers successful inbound RTP and rejection of traffic from an unapproved signaling address and an unrelated media endpoint. SIP data-plane validation remains pending. [Linux conntrack implementation](https://github.com/torvalds/linux/blob/v6.18/net/netfilter/nf_conntrack_proto.c#L137) [Pinned OpenWrt module recipe](https://github.com/alphaonex86/openwrt/blob/17e9e8348e529798e09430a290796ec37ebb1290/package/kernel/linux/modules/netfilter.mk)
