include $(TOPDIR)/rules.mk
PKG_NAME:=ont-mongoose
PKG_VERSION:=2026.11.12
PKG_RELEASE:=3
PKG_BUILD_PARALLEL:=1
PKG_LICENSE:=GPL-2.0-only
include $(INCLUDE_DIR)/package.mk
include $(TOPDIR)/package/utils/tenda-hg1-factory-reset/factory-settings.mk

define Package/ont-mongoose
  SECTION:=net
  CATEGORY:=Network
  SUBMENU:=Web Servers/Proxies
  TITLE:=User ONT Mongoose UI with the HG1 OpenWrt backend
  DEPENDS:=+uci +ubus +USE_GLIBC:libcrypt-compat
endef

define Package/ont-mongoose/description
  The existing Mongoose 7.23 ONT application, session/CSRF authentication,
  HTTP/MQTT telemetry and web assets, with an initial UCI/netifd and GPON
  health backend. No proprietary Realtek SDK libraries. Firmware writes,
  factory reset, boot-policy changes and unported operations are disabled.
endef

define Package/ont-mongoose/conffiles
/etc/config/ont_mongoose
/etc/ont/telemetry.conf
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) -Os -ffunction-sections -fdata-sections \
		-DONT_OPENWRT_PORT -DMG_MAX_RECV_SIZE=16384 -DMG_TLS=MG_TLS_BUILTIN -DMG_ENABLE_IPV6=1 \
		-DWWW_ROOT=\"/www/ont\" -DLISTEN_URL=\"http://0.0.0.0:80\" \
		$(PKG_BUILD_DIR)/main.c $(PKG_BUILD_DIR)/mongoose.c \
		$(PKG_BUILD_DIR)/diag.c $(PKG_BUILD_DIR)/netvalidate.c \
		$(PKG_BUILD_DIR)/apmib_openwrt.c $(TARGET_LDFLAGS) \
		-Wl,--gc-sections -lcrypt -o $(PKG_BUILD_DIR)/ont-httpd
endef

define Package/ont-mongoose/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config $(1)/etc/ont $(1)/www/ont
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/ont-httpd $(1)/usr/sbin/ont-httpd
	$(INSTALL_BIN) ./files/ont-mongoose.init $(1)/etc/init.d/ont-mongoose
	$(INSTALL_CONF) ./files/ont_mongoose.config $(1)/etc/config/ont_mongoose
	$(INSTALL_CONF) ./files/telemetry.conf $(1)/etc/ont/telemetry.conf
	$(call Hg1/InstallFactoryFile,$(1),/etc/config/ont_mongoose)
	$(call Hg1/InstallFactoryFile,$(1),/etc/ont/telemetry.conf)
	$(call Hg1/EnableFactoryServices,$(1),ont-mongoose)
	$(CP) ./www/* $(1)/www/ont/
endef
$(eval $(call BuildPackage,ont-mongoose))
