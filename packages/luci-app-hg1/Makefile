# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk
PKG_NAME:=luci-app-hg1
PKG_RELEASE:=43
PKG_LICENSE:=GPL-2.0-only
include $(INCLUDE_DIR)/package.mk
include $(TOPDIR)/package/utils/tenda-hg1-factory-reset/factory-settings.mk

define Package/luci-app-hg1
  SECTION:=luci
  CATEGORY:=LuCI
  SUBMENU:=3. Applications
  TITLE:=PON network and optical configuration
  DEPENDS:=+luci-proto-pppoe-half +luci-ledtrig-switch-panel +luci-base +luci-mod-network +luci-mod-system +luci-app-firewall +luci-proto-ppp +gpon-provision +tenda-hg1-port-policy +rpcd-mod-ucode
  EXTRA_DEPENDS:=gpon-provision (>=1-r19), luci-proto-pppoe-half (>=2), tenda-hg1-port-policy (>=27)
  PKGARCH:=all
endef

define Build/Compile
endef

define Package/luci-app-hg1/postinst
if [ -z "$$IPKG_INSTROOT" ]; then
	rm -f /tmp/luci-indexcache.*
	rm -rf /tmp/luci-modulecache/
	/etc/init.d/rpcd reload 2>/dev/null
fi
exit 0
endef

define Package/luci-app-hg1/install
	$(INSTALL_DIR) $(1)/www/luci-static/resources/view/hg1
	$(INSTALL_DATA) ./htdocs/*.js ./htdocs/*.css $(1)/www/luci-static/resources/view/hg1/
	$(INSTALL_DIR) $(1)/usr/share/rpcd/ucode $(1)/usr/share/rpcd/acl.d $(1)/usr/share/luci/menu.d $(1)/etc/uci-defaults
	$(INSTALL_DATA) ./root/hg1.uc $(1)/usr/share/rpcd/ucode/hg1
	$(INSTALL_DATA) ./root/acl.json $(1)/usr/share/rpcd/acl.d/luci-app-hg1.json
	$(INSTALL_DATA) ./root/menu.json $(1)/usr/share/luci/menu.d/luci-app-hg1.json
	$(INSTALL_BIN) ./root/95-hg1-luci $(1)/etc/uci-defaults/95-hg1-luci
	$(call Hg1/InstallFactoryFile,$(1),/etc/uci-defaults/95-hg1-luci)
endef

define Package/luci-ledtrig-switch-panel
  SECTION:=luci
  CATEGORY:=LuCI
  SUBMENU:=8. Libraries
  TITLE:=Switch panel LED triggers
  DEPENDS:=+luci-mod-system
  VERSION:=1
  PKGARCH:=all
endef

define Package/luci-ledtrig-switch-panel/install
	$(INSTALL_DIR) $(1)/www/luci-static/resources/view/system/led-trigger
	$(INSTALL_DATA) ./root/led-trigger/*.js $(1)/www/luci-static/resources/view/system/led-trigger/
endef

define Package/luci-proto-pppoe-half
  SECTION:=luci
  CATEGORY:=LuCI
  SUBMENU:=6. Protocols
  TITLE:=PPPoE half bridge protocol form
  DEPENDS:=+luci-mod-network +luci-proto-ppp +tenda-hg1-port-policy
  EXTRA_DEPENDS:=tenda-hg1-port-policy (>=27)
  VERSION:=2
  PKGARCH:=all
endef

define Package/luci-proto-pppoe-half/install
	$(INSTALL_DIR) $(1)/www/luci-static/resources/protocol
	$(INSTALL_DATA) ./protocol/pppoe_half.js $(1)/www/luci-static/resources/protocol/
endef

$(eval $(call BuildPackage,luci-proto-pppoe-half))
$(eval $(call BuildPackage,luci-ledtrig-switch-panel))
$(eval $(call BuildPackage,luci-app-hg1))
