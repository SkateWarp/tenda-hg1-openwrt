# SPDX-License-Identifier: GPL-2.0-or-later
include $(TOPDIR)/rules.mk

PKG_NAME:=omci-mib
PKG_VERSION:=1
PKG_RELEASE:=3
PKG_LICENSE:=GPL-2.0-only

GPON_MIB_ABI:=$(TOPDIR)/target/linux/gpon-common/files-6.18/drivers/net/gpon/gpon_omci_mib_abi.h
PKG_FILE_DEPENDS:=$(GPON_MIB_ABI)

include $(INCLUDE_DIR)/package.mk
include $(TOPDIR)/package/utils/tenda-hg1-factory-reset/factory-settings.mk

define Package/omci-mib
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=OMCI managed-entity editor
  DEPENDS:=@TARGET_realtek_luna_taroko
endef

define Package/omci-mib/description
  Edit and inspect the local OMCI profile through the kernel MIB interface.
endef

define Package/omci-mib/conffiles
/etc/omci-mib.conf
endef

define Build/Prepare
	$(INSTALL_DIR) $(PKG_BUILD_DIR)
	$(CP) ./src/* $(GPON_MIB_ABI) $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -o $(PKG_BUILD_DIR)/omci-mib $(PKG_BUILD_DIR)/omci-mib.c
endef

define Package/omci-mib/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/lib/upgrade/keep.d
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/omci-mib $(1)/usr/sbin/
	$(INSTALL_BIN) ./files/omci-mib.init $(1)/etc/init.d/omci-mib
	$(INSTALL_CONF) ./files/omci-mib.conf $(1)/etc/omci-mib.conf
	$(call Hg1/InstallFactoryFile,$(1),/etc/omci-mib.conf)
	$(call Hg1/EnableFactoryServices,$(1),omci-mib)
	echo '/etc/omci-mib.conf' > $(1)/lib/upgrade/keep.d/omci-mib
endef

$(eval $(call BuildPackage,omci-mib))
