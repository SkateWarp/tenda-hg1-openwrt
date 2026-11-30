# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=omcproxy
PKG_RELEASE:=14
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
  TITLE:=Routed service configuration
  DEPENDS:=@TARGET_realtek_luna_taroko +tenda-hg1-port-policy +ucode +ucode-mod-uci
  EXTRA_DEPENDS:=tenda-hg1-port-policy (>=24)
endef

define Package/tenda-hg1-iptv
  VERSION:=$(PKG_VERSION)-r16
  SECTION:=net
  CATEGORY:=Network
  TITLE:=IPTV multicast and IGMP proxy
  DEPENDS:=@TARGET_realtek_luna_taroko +tenda-hg1-gateway-services +libubox +libubus
  EXTRA_DEPENDS:=tenda-hg1-gateway-services (>=$(PKG_VERSION)-r14)
endef

define Package/tenda-hg1-gateway-services/conffiles
/etc/config/hg1_services
endef

CMAKE_OPTIONS += -DWITH_LIBUBOX=1

define Package/tenda-hg1-gateway-services/install
	$(INSTALL_DIR) $(1)/etc/config $(1)/usr/libexec
	$(INSTALL_CONF) ./files/hg1_services $(1)/etc/config/
	$(call Hg1/InstallFactoryFile,$(1),/etc/config/hg1_services,tenda-hg1-gateway-services)
	$(INSTALL_BIN) ./files/hg1-services-plan.uc $(1)/usr/libexec/
	$(INSTALL_DIR) $(1)/usr/share/ucode
	$(INSTALL_DATA) ./files/hg1_sip.uc $(1)/usr/share/ucode/
endef

define Package/tenda-hg1-iptv/install
	$(INSTALL_DIR) $(1)/etc/init.d $(1)/usr/libexec
	$(INSTALL_BIN) ./files/hg1-iptv.init $(1)/etc/init.d/hg1-iptv
	$(INSTALL_BIN) ./files/hg1-iptv-filters.uc $(1)/usr/libexec/hg1-iptv-filters
	$(call Hg1/EnableFactoryServices,$(1),hg1-iptv,tenda-hg1-iptv)
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/omcproxy $(1)/usr/libexec/hg1-omcproxy
endef

# The previous gateway APK owned the proxy and its init script. Stop it while
# that script is still available. Its configuration stays with this package.
define Package/tenda-hg1-gateway-services/preinst
#!/bin/sh
[ -z "$${IPKG_INSTROOT:-}" ] && [ "$${PKG_UPGRADE:-}" = 1 ] || exit 0
grep -Fxq /etc/init.d/hg1-iptv /lib/apk/packages/tenda-hg1-gateway-services.list || exit 0
/etc/init.d/hg1-iptv stop
/etc/init.d/hg1-iptv disable
endef

define Package/tenda-hg1-gateway-services/postinst
#!/bin/sh
[ -z "$${IPKG_INSTROOT:-}" ] || exit 0
[ ! -x /usr/libexec/hg1-omcproxy ] || exit 0
[ "$$(uci -q get network.hg1_iptv)" = interface ] || exit 0
/etc/init.d/hg1-network reload || logger -t hg1-iptv 'Could not withdraw the old bundled IPTV policy'
endef

define Package/tenda-hg1-iptv/postinst
#!/bin/sh
[ -z "$${IPKG_INSTROOT:-}" ] || exit 0
. /lib/functions/hg1-network.sh
[ "$$(hg1_network_mode)" = router ] || exit 0
[ "$$(uci -q get hg1_services.iptv.enabled)" = 1 ] || exit 0
/etc/init.d/hg1-network reload || logger -t hg1-iptv 'Could not apply the saved IPTV profile'
endef

define Package/tenda-hg1-iptv/postrm
#!/bin/sh
[ -z "$${IPKG_INSTROOT:-}" ] || exit 0
[ "$$(uci -q get network.hg1_iptv)" = interface ] || exit 0
/etc/init.d/hg1-network reload || logger -t hg1-iptv 'Could not withdraw the IPTV policy'
endef

$(eval $(call BuildPackage,tenda-hg1-gateway-services))
$(eval $(call BuildPackage,tenda-hg1-iptv))
