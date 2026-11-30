# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=tenda-hg1-port-policy
PKG_RELEASE:=27
PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/package.mk
include $(TOPDIR)/package/utils/tenda-hg1-factory-reset/factory-settings.mk

define Package/tenda-hg1-port-policy
  SECTION:=base
  CATEGORY:=Base system
  TITLE:=Tenda HG1 network policy and VLAN services
  DEPENDS:=@TARGET_realtek_luna_taroko +base-files +kmod-nft-bridge +tc-tiny +kmod-hg1-vlan +ucode +ucode-mod-fs +ucode-mod-uci +firewall4 +ip-full +dnsmasq +jsonfilter
  PKGARCH:=all
endef

define Package/tenda-hg1-port-policy/description
  Configure routing, PPPoE half bridge, passthrough and VLAN translation through UCI.
  Set first-install defaults and remove inherited bench services at image build.
endef

define Package/tenda-hg1-port-policy/conffiles
/etc/config/hg1
endef

define Build/Compile
endef

define Package/tenda-hg1-port-policy/install
	$(INSTALL_DIR) $(1)/etc/uci-defaults
	$(INSTALL_BIN) ./files/10-hg1-validation $(1)/etc/uci-defaults/
	$(INSTALL_BIN) ./files/11-hg1-pppoe-half $(1)/etc/uci-defaults/
	$(INSTALL_DIR) $(1)/etc/config $(1)/etc/init.d $(1)/usr/sbin
	$(INSTALL_DIR) $(1)/lib/upgrade/keep.d
	$(INSTALL_DATA) ./files/package-history.keep $(1)/lib/upgrade/keep.d/hg1-package-history
	$(INSTALL_CONF) ./files/hg1.config $(1)/etc/config/hg1
	$(call Hg1/InstallFactoryFile,$(1),/etc/config/hg1)
	$(call Hg1/InstallFactoryFile,$(1),/etc/uci-defaults/10-hg1-validation)
	$(INSTALL_BIN) ./files/hg1-network.init $(1)/etc/init.d/hg1-network
	$(call Hg1/EnableFactoryServices,$(1),hg1-network)
	$(INSTALL_BIN) ./files/hg1-network $(1)/usr/sbin/hg1-network
	$(INSTALL_BIN) ./files/hg1-half-bridge $(1)/usr/sbin/hg1-half-bridge
	$(INSTALL_BIN) ./files/hg1-half-dhcp.init $(1)/etc/init.d/hg1-half-dhcp
	$(INSTALL_DIR) $(1)/lib/netifd/proto
	$(INSTALL_BIN) ./files/pppoe_half.sh $(1)/lib/netifd/proto/
	$(INSTALL_DIR) $(1)/lib/functions
	$(INSTALL_DATA) ./files/hg1-network.sh $(1)/lib/functions/
	$(INSTALL_DIR) $(1)/etc/hotplug.d/iface $(1)/usr/share/hg1
	$(INSTALL_DATA) ./files/98-hg1-half-bridge $(1)/etc/hotplug.d/iface/
	$(INSTALL_DATA) ./files/half-download-reload.sh $(1)/usr/share/hg1/
	$(INSTALL_DATA) ./files/pppoe-software-flowtable.sh $(1)/usr/share/hg1/
	$(INSTALL_DATA) ./files/half-bridge-*.nft $(1)/usr/share/hg1/
	$(INSTALL_BIN) ./files/hg1-vlan $(1)/usr/sbin/hg1-vlan
	$(INSTALL_DIR) $(1)/usr/share/ucode
	$(INSTALL_DATA) ./files/hg1_iptv.uc ./files/hg1_network.uc $(1)/usr/share/ucode/
	$(INSTALL_DIR) $(1)/usr/libexec
	$(INSTALL_BIN) ./files/hg1-vlan-render.uc $(1)/usr/libexec/hg1-vlan-render.uc
	$(INSTALL_BIN) ./files/hg1-wan-device.uc $(1)/usr/libexec/hg1-wan-device.uc
endef

# prepare_rootfs runs package postinst scripts before enabling init services.
# This package belongs only to the HG1 profile, so other boards retain their
# own files. No board, credentials or flash is accessed while building it.
define Package/tenda-hg1-port-policy/postinst
#!/bin/sh
[ -n "$${IPKG_INSTROOT:-}" ] || exit 0
[ "$${IPKG_INSTROOT}" != / ] && [ -d "$${IPKG_INSTROOT}/etc" ] || exit 1
for file in \
  etc/dropbear/authorized_keys \
  etc/init.d/telnet \
  etc/init.d/gpon-wan-recover \
  etc/init.d/onu_crashlog \
  etc/init.d/onu-bank-commit \
  etc/init.d/gpio_switch \
  usr/sbin/onu-bank-commit \
  etc/init.d/gpon_wan_auto \
  etc/init.d/gpon_vlan_watch \
  etc/init.d/gpon_capture \
  usr/sbin/gpon-wan-discover \
  usr/sbin/gpon-wan-recover \
  usr/libexec/rpcd/gpon \
  etc/uci-defaults/99-onu-telnet \
  etc/uci-defaults/99-onu-serial-autologin \
  etc/uci-defaults/99-onu-wan-recover \
  etc/uci-defaults/99-onu-wifi \
  etc/uci-defaults/99-onu-http-only \
  etc/uci-defaults/99-onu-dns-queryport \
  etc/uci-defaults/25_flow_offload \
  etc/config/wireless \
  lib/firmware/rtlwifi/rtl8192fefw.bin; do
  rm -f "$${IPKG_INSTROOT}/$$file" || exit 1
done
for service in telnet gpon-wan-recover onu_crashlog onu-bank-commit gpio_switch gpon_wan_auto gpon_vlan_watch gpon_capture; do
  rm -f "$${IPKG_INSTROOT}"/etc/rc.d/*"$$service" || exit 1
done
# Official rolling feeds do not identify this pinned Lexra build or its kernel
# ABI. Local signed APKs remain installable; user-defined feeds are untouched.
if [ -d "$${IPKG_INSTROOT}/etc/apk/repositories.d" ]; then
  printf '%s\n' '# HG1: install signed APKs from the matching firmware release.' \
    '# Add a compatible repository in customfeeds.list when available.' \
    > "$${IPKG_INSTROOT}/etc/apk/repositories.d/distfeeds.list" || exit 1
fi
exit 0
endef

$(eval $(call BuildPackage,tenda-hg1-port-policy))
