# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=omcproxy
PKG_RELEASE:=4
PKG_SOURCE_PROTO:=git
PKG_SOURCE_URL:=$(PROJECT_GIT)/project/omcproxy.git
PKG_SOURCE_DATE:=2026-03-07
PKG_SOURCE_VERSION:=3abb601ab77f5e914a3203e5d0c8ae7fb1579bae
PKG_MIRROR_HASH:=41d85cf544e3833df6a605827ab625a4028274ff46aadee13b8644eb25f8edae
PKG_LICENSE:=Apache-2.0 AND GPL-2.0-only

include $(INCLUDE_DIR)/package.mk
include $(TOPDIR)/package/utils/tenda-hg1-factory-reset/factory-settings.mk
include $(INCLUDE_DIR)/cmake.mk

define Package/tenda-hg1-gateway-services
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Routed voice and IPTV services
  DEPENDS:=@TARGET_realtek_luna_taroko +tenda-hg1-port-policy +libubox +libubus +ucode +ucode-mod-uci
  EXTRA_DEPENDS:=tenda-hg1-port-policy (>=8)
endef

define Package/tenda-hg1-gateway-services/conffiles
/etc/config/hg1_services
endef

CMAKE_OPTIONS += -DWITH_LIBUBOX=1

define Package/tenda-hg1-gateway-services/install
	$(INSTALL_DIR) $(1)/etc/config $(1)/etc/init.d $(1)/usr/libexec
	$(INSTALL_CONF) ./files/hg1_services $(1)/etc/config/
	$(call Hg1/InstallFactoryFile,$(1),/etc/config/hg1_services,tenda-hg1-gateway-services)
	$(INSTALL_BIN) ./files/hg1-iptv.init $(1)/etc/init.d/hg1-iptv
	$(call Hg1/EnableFactoryServices,$(1),hg1-iptv,tenda-hg1-gateway-services)
	$(INSTALL_BIN) ./files/hg1-services-plan.uc $(1)/usr/libexec/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/omcproxy $(1)/usr/libexec/hg1-omcproxy
endef

$(eval $(call BuildPackage,tenda-hg1-gateway-services))
