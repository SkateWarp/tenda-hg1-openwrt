# SPDX-License-Identifier: GPL-2.0-or-later
include $(TOPDIR)/rules.mk

PKG_NAME:=siproxd
PKG_RELEASE:=5
PKG_SOURCE_PROTO:=git
PKG_SOURCE_URL:=https://github.com/hb9xar/siproxd.git
PKG_SOURCE_DATE:=2025-07-24
PKG_SOURCE_VERSION:=0bb5dd4aac9f5578db664d82f67091bc83c3780d
PKG_MIRROR_HASH:=1f0c7f9aabc130e4d66c6e0b4113f44054d653ff87436c1128b3df8323042447
PKG_FIXUP:=autoreconf
PKG_BUILD_PARALLEL:=1
PKG_LICENSE:=GPL-2.0-or-later AND LGPL-2.1-or-later
PKG_LICENSE_FILES:=COPYING libosip2-5.3.1/COPYING

OSIP_VERSION:=5.3.1
OSIP_SOURCE:=libosip2-$(OSIP_VERSION).tar.gz

include $(INCLUDE_DIR)/package.mk
include $(TOPDIR)/package/utils/tenda-hg1-factory-reset/factory-settings.mk

OSIP_DIR:=$(PKG_BUILD_DIR)/libosip2-$(OSIP_VERSION)
OSIP_PREFIX:=$(PKG_BUILD_DIR)/osip-install

define Download/osip
  FILE:=$(OSIP_SOURCE)
  URL:=@GNU/osip
  HASH:=fe82fe841608266ac15a5c1118216da00c554d5006e2875a8ac3752b1e6adc79
endef
$(eval $(call Download,osip))

define Package/tenda-hg1-sip-proxy
  SECTION:=net
  CATEGORY:=Network
  SUBMENU:=Telephony
  TITLE:=SIP and RTP proxy for the routed voice service
  DEPENDS:=@TARGET_realtek_luna_taroko +tenda-hg1-gateway-services +tenda-hg1-port-policy +tenda-hg1-sip-binary +libgcc +libpthread
  EXTRA_DEPENDS:=tenda-hg1-port-policy (>=17), tenda-hg1-gateway-services (>=2026.03.07~3abb601a-r10), tenda-hg1-sip-binary (=$(PKG_VERSION)-r$(PKG_RELEASE))
endef

define Package/tenda-hg1-sip-binary
  SECTION:=net
  CATEGORY:=Network
  SUBMENU:=Telephony
  TITLE:=Compressed SIP proxy executable
  DEPENDS:=@TARGET_realtek_luna_taroko
endef

# The board has a 1 MiB writable partition. Link only the oSIP routines
# used by the daemon, and store its compressed executable in SquashFS.
TARGET_CFLAGS += -Os -ffunction-sections -fdata-sections -flto -ffat-lto-objects
TARGET_LDFLAGS += -flto -Wl,--gc-sections

CONFIGURE_ARGS += \
	--enable-reproducible-build \
	--with-libosip-prefix="$(OSIP_PREFIX)" \
	--with-included-ltdl \
	--disable-shared \
	--enable-static-libosip2 \
	--disable-doc

define Build/Prepare
	$(call Build/Prepare/Default)
	tar -xzf $(DL_DIR)/$(OSIP_SOURCE) -C $(PKG_BUILD_DIR)
endef

define Build/Configure
	(cd $(OSIP_DIR); $(CONFIGURE_VARS) ./configure \
		--build=$(GNU_HOST_NAME) --host=$(GNU_TARGET_NAME) \
		--prefix=$(OSIP_PREFIX) --enable-static --disable-shared \
		--disable-trace --disable-gprof)
	$(MAKE) $(PKG_JOBS) -C $(OSIP_DIR)
	$(MAKE) -C $(OSIP_DIR) install
	$(call Build/Configure/Default)
	$(SED) 's/^#define[[:space:]]\+URLMAP_SIZE.*/#define URLMAP_SIZE 32/' \
		-e 's/^#define[[:space:]]\+RTPPROXY_SIZE.*/#define RTPPROXY_SIZE 64/' \
		$(PKG_BUILD_DIR)/src/siproxd.h
endef

define Build/Compile
	$(MAKE) $(PKG_JOBS) -C $(PKG_BUILD_DIR)/libltdl
	$(MAKE) $(PKG_JOBS) -C $(PKG_BUILD_DIR)/src siproxd
	$(TARGET_CROSS)strip --strip-unneeded -o $(PKG_BUILD_DIR)/siproxd.bin $(PKG_BUILD_DIR)/src/siproxd
	xz --threads=1 --check=crc32 --lzma2=preset=9,dict=64KiB -c $(PKG_BUILD_DIR)/siproxd.bin > $(PKG_BUILD_DIR)/siproxd.xz
	xz --memlimit-decompress=1MiB -t $(PKG_BUILD_DIR)/siproxd.xz
endef

define Package/tenda-hg1-sip-binary/install
	$(INSTALL_DIR) $(1)/usr/libexec
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/siproxd.xz $(1)/usr/libexec/hg1-siproxd.xz
endef

define Package/tenda-hg1-sip-proxy/install
	$(INSTALL_DIR) $(1)/usr/libexec $(1)/etc/init.d
	$(INSTALL_BIN) ./files/hg1-sip-proxy.uc $(1)/usr/libexec/
	$(INSTALL_BIN) ./files/hg1-sip-proxy.init $(1)/etc/init.d/hg1-sip-proxy
	$(call Hg1/EnableFactoryServices,$(1),hg1-sip-proxy,tenda-hg1-sip-proxy)
endef

define Package/tenda-hg1-sip-proxy/postinst
#!/bin/sh
[ -z "$${IPKG_INSTROOT:-}" ] || exit 0
. /lib/functions/hg1-network.sh
[ "$$(hg1_network_mode)" = router ] &&
    [ "$$(uci -q get hg1_services.voice.enabled)" = 1 ] &&
    [ "$$(uci -q get hg1_services.voice.sip_mode)" = proxy ] || exit 0
/etc/init.d/hg1-network reload || logger -t hg1-sip-proxy 'Could not apply the saved SIP proxy profile'
endef

define Package/tenda-hg1-sip-proxy/postrm
#!/bin/sh
[ -z "$${IPKG_INSTROOT:-}" ] || exit 0
[ "$$(uci -q get firewall.hg1_sip_signal)" = rule ] || exit 0
/etc/init.d/hg1-network reload || logger -t hg1-sip-proxy 'Could not withdraw the SIP proxy policy'
endef

$(eval $(call BuildPackage,tenda-hg1-sip-binary))
$(eval $(call BuildPackage,tenda-hg1-sip-proxy))
