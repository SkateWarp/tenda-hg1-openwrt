# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=gpon-emergency-state
PKG_VERSION:=1
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/package.mk

define Package/gpon-emergency-state
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Persistent GPON emergency stop
endef

define Package/gpon-emergency-state/description
 The GPON driver requests this helper when it needs to restore or record a
 serial-number disable on the user configuration filesystem.
endef

define Build/Prepare
	$(INSTALL_DIR) $(PKG_BUILD_DIR)
	$(CP) ./src/gpon_dis_sync.c $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CPPFLAGS) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -o $(PKG_BUILD_DIR)/gpon-dis-sync $(PKG_BUILD_DIR)/gpon_dis_sync.c
endef

define Package/gpon-emergency-state/install
	$(INSTALL_DIR) $(1)/usr/libexec
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/gpon-dis-sync $(1)/usr/libexec/gpon-dis-sync
endef

$(eval $(call BuildPackage,gpon-emergency-state))
