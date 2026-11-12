# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=tenda-hg1-port-policy
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/package.mk

define Package/tenda-hg1-port-policy
  SECTION:=base
  CATEGORY:=Base system
  TITLE:=Tenda HG1 validation image policy
  DEPENDS:=@TARGET_realtek_luna_taroko +base-files +kmod-nft-bridge +tc-tiny +kmod-hg1-vlan +ucode +ucode-mod-uci
  PKGARCH:=all
endef

define Package/tenda-hg1-port-policy/description
  Remove inherited bench access and recovery services from the HG1 image
  before SquashFS creation. Configure its isolated LAN validation defaults.
endef

define Build/Compile
endef

define Package/tenda-hg1-port-policy/install
	$(INSTALL_DIR) $(1)/etc/uci-defaults
	$(INSTALL_BIN) ./files/10-hg1-validation $(1)/etc/uci-defaults/
	$(INSTALL_DIR) $(1)/etc/config $(1)/etc/init.d $(1)/usr/sbin
	$(INSTALL_CONF) ./files/hg1.config $(1)/etc/config/hg1
	$(INSTALL_BIN) ./files/hg1-network.init $(1)/etc/init.d/hg1-network
	$(INSTALL_BIN) ./files/hg1-network $(1)/usr/sbin/hg1-network
	$(INSTALL_BIN) ./files/hg1-vlan $(1)/usr/sbin/hg1-vlan
	$(INSTALL_DIR) $(1)/usr/libexec
	$(INSTALL_BIN) ./files/hg1-vlan-render.uc $(1)/usr/libexec/hg1-vlan-render.uc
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
exit 0
endef

$(eval $(call BuildPackage,tenda-hg1-port-policy))
