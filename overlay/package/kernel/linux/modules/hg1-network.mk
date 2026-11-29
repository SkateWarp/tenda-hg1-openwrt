# SPDX-License-Identifier: GPL-2.0-only
# HG1 bank-size variant. IPv6, bridge and packet sockets remain as modules.
# Built by the main kernel; this file does not build a second kernel tree.

define KernelPackage/hg1-network
  SUBMENU:=Network Support
  TITLE:=Tenda HG1 modular IPv6, bridge and packet sockets
  DEPENDS:=@TARGET_realtek_luna_taroko @IPV6
  KCONFIG:= \
	CONFIG_IPV6=m \
	CONFIG_BRIDGE=m \
	CONFIG_PACKET=m
  FILES:= \
	$(LINUX_DIR)/net/ipv6/ipv6.ko \
	$(LINUX_DIR)/net/bridge/bridge.ko \
	$(LINUX_DIR)/net/packet/af_packet.ko \
	$(if $(filter m,$(CONFIG_CRYPTO_LIB_SHA1)),$(LINUX_DIR)/lib/crypto/libsha1.ko) \
	$(if $(filter m,$(CONFIG_LLC)),$(LINUX_DIR)/net/llc/llc.ko) \
	$(if $(filter m,$(CONFIG_STP)),$(LINUX_DIR)/net/802/stp.ko)
  AUTOLOAD:=$(call AutoLoad,08,ipv6 bridge af_packet $(if $(filter m,$(CONFIG_CRYPTO_LIB_SHA1)),libsha1) $(if $(filter m,$(CONFIG_LLC)),llc) $(if $(filter m,$(CONFIG_STP)),stp),1)
endef

define KernelPackage/hg1-network/description
 Preserve IPv6, software bridge and packet socket support while moving
 their code from the bounded HG1 kernel partition to SquashFS. The boot
 module loader resolves dependencies before preinit and netifd, including
 packet sockets used by DHCP and PPPoE discovery. LLC/STP are included only
 when the final kernel configuration builds them as modules.
 Requires the accompanying HG1-specific KERNEL_IPV6 Kconfig adjustment.
endef

define KernelPackage/hg1-network/install
	@test "$(CONFIG_IPV6)" = m || { echo "HG1 network: CONFIG_IPV6 must be m; check top KERNEL_IPV6 override" >&2; exit 1; }
	@test "$(CONFIG_BRIDGE)" = m || { echo "HG1 network: CONFIG_BRIDGE must be m" >&2; exit 1; }
	@test "$(CONFIG_PACKET)" = m || { echo "HG1 network: CONFIG_PACKET must be m; check HG1 kernel fragment" >&2; exit 1; }
endef

$(eval $(call KernelPackage,hg1-network))

define KernelPackage/hg1-gpon
  SUBMENU:=Network Support
  TITLE:=GPON MAC, optical control and OMCI
  VERSION:=$(subst -rc,_rc,$(LINUX_VERSION))-r21
  DEPENDS:=@TARGET_realtek_luna_taroko @TARGET_DEVICE_realtek_luna_taroko_DEVICE_tenda_hg1 +gpon-emergency-state
  KCONFIG:=CONFIG_LUNA_GPON=m CONFIG_LUNA_HG1_OPTICS=y
  FILES:=$(LINUX_DIR)/drivers/net/ethernet/realtek/luna_gpon.ko
  MODPARAMS:=serdes_txpll_relock=0
  AUTOLOAD:=$(call AutoLoad,06,luna_gpon)
endef

define KernelPackage/hg1-gpon/description
 Load the optical MAC and its protocol core when this package is installed.
 The built-in Ethernet driver handles management and holds the transmitter
 off before the module attaches. The module remains loaded until reboot.
endef

define KernelPackage/hg1-gpon/install
	@test "$(CONFIG_LUNA_GPON)" = m || { echo "HG1 GPON: CONFIG_LUNA_GPON must be m" >&2; exit 1; }
	$(INSTALL_DIR) $(1)/etc/init.d $(1)/usr/share/hg1/factory-defaults/kmod-hg1-gpon
	$(INSTALL_BIN) $(TOPDIR)/package/kernel/linux/files/hg1-gpon.init $(1)/etc/init.d/luna-gpon
	printf '%s\n' luna-gpon > $(1)/usr/share/hg1/factory-defaults/kmod-hg1-gpon/services
endef

$(eval $(call KernelPackage,hg1-gpon))

# Only the packet editor is needed in addition to the standard VLAN/flower
# packages; avoid pulling every optional scheduler into this small NOR image.
define KernelPackage/hg1-vlan
  SUBMENU:=Network Support
  TITLE:=HG1 VLAN translation packet editor
  DEPENDS:=@TARGET_realtek_luna_taroko +kmod-sched-flower +kmod-sched-act-vlan
  KCONFIG:=CONFIG_NET_ACT_PEDIT
  FILES:=$(LINUX_DIR)/net/sched/act_pedit.ko
  AUTOLOAD:=$(call AutoProbe,act_pedit)
endef

$(eval $(call KernelPackage,hg1-vlan))

define KernelPackage/hg1-sip-nat
  SUBMENU:=Netfilter Extensions
  TITLE:=SIP signaling and media translation
  DEPENDS:=@TARGET_realtek_luna_taroko @!PACKAGE_kmod-nf-nathelper-extra +kmod-nf-nat +tenda-hg1-gateway-services
  KCONFIG:=CONFIG_NF_CONNTRACK_SIP CONFIG_NF_NAT_SIP
  FILES:=$(LINUX_DIR)/net/netfilter/nf_conntrack_sip.ko $(LINUX_DIR)/net/netfilter/nf_nat_sip.ko
  AUTOLOAD:=$(call AutoProbe,nf_conntrack_sip nf_nat_sip)
endef

define Package/kmod-hg1-sip-nat/postinst
#!/bin/sh
[ -z "$${IPKG_INSTROOT:-}" ] || exit 0
[ "$$(uci -q get hg1.main.mode)" = router ] &&
    [ "$$(uci -q get hg1_services.voice.enabled)" = 1 ] &&
    [ "$$(uci -q get hg1_services.voice.sip_mode)" = nat ] || exit 0
/etc/init.d/hg1-network reload || logger -t hg1-sip-nat 'Could not apply the saved SIP NAT profile'
endef

define Package/kmod-hg1-sip-nat/postrm
#!/bin/sh
[ -z "$${IPKG_INSTROOT:-}" ] || exit 0
[ "$$(uci -q get firewall.hg1_sip_helper)" = rule ] || exit 0
/etc/init.d/hg1-network reload || logger -t hg1-sip-nat 'Could not withdraw the SIP NAT policy'
endef

$(eval $(call KernelPackage,hg1-sip-nat))
