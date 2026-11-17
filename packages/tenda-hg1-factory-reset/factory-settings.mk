# SPDX-License-Identifier: GPL-2.0-only
# Copy the settings already installed into the APK to its reset defaults.
# If the recipe builds a differently named binary package, pass its name as argument 3.
define Hg1/InstallFactoryFile
	$(INSTALL_DIR) $(1)/usr/share/hg1/factory-defaults/$(or $(3),$(PKG_NAME))$(dir $(2))
	$(CP) $(1)$(2) $(1)/usr/share/hg1/factory-defaults/$(or $(3),$(PKG_NAME))$(2)
endef

define Hg1/EnableFactoryServices
	$(INSTALL_DIR) $(1)/usr/share/hg1/factory-defaults/$(or $(3),$(PKG_NAME))
	printf '%s\n' $(2) > $(1)/usr/share/hg1/factory-defaults/$(or $(3),$(PKG_NAME))/services
endef
