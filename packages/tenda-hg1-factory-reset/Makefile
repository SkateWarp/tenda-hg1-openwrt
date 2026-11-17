# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=tenda-hg1-factory-reset
PKG_RELEASE:=8
PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/package.mk

define Package/tenda-hg1-factory-reset
  SECTION:=base
  CATEGORY:=Base system
  TITLE:=Factory configuration reset with package retention
  DEPENDS:=@TARGET_realtek_luna_taroko +fstools +apk-mbedtls
  PKGARCH:=all
endef

define Build/Compile
endef

define Package/tenda-hg1-factory-reset/install
	$(INSTALL_DIR) $(1)/libexec $(1)/lib/functions $(1)/lib/preinit $(1)/etc/init.d
	$(INSTALL_BIN) ./files/factory-reset $(1)/libexec/hg1-factory-reset
	$(INSTALL_BIN) ./files/factory-reset-state $(1)/etc/init.d/factory-reset-state
	$(INSTALL_DATA) ./files/factory-reset.sh $(1)/lib/functions/hg1-factory-reset.sh
	$(INSTALL_DATA) ./files/81_hg1_factory_reset $(1)/lib/preinit/
	$(INSTALL_DIR) $(1)/lib/apk/commit_hooks.d
	$(INSTALL_BIN) ./files/apk-reset-reserve $(1)/lib/apk/commit_hooks.d/20-hg1-reset-reserve
endef

$(eval $(call BuildPackage,tenda-hg1-factory-reset))
