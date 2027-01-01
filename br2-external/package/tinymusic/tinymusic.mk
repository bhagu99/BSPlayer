################################################################################
#
# tinymusic
#
################################################################################

TINYMUSIC_VERSION := $(shell cat $(BR2_EXTERNAL_TINYMUSICOS_PATH)/../VERSION)
TINYMUSIC_SITE = $(BR2_EXTERNAL_TINYMUSICOS_PATH)/../src/player
TINYMUSIC_SITE_METHOD = local
TINYMUSIC_LICENSE = MIT
TINYMUSIC_DEPENDENCIES = alsa-lib ffmpeg freetype host-pkgconf

# Bluetooth support (D-Bus client for BlueZ) when D-Bus is in the image
ifeq ($(BR2_PACKAGE_DBUS),y)
TINYMUSIC_DEPENDENCIES += dbus
endif

define TINYMUSIC_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) \
		CC="$(TARGET_CC)" \
		CFLAGS="$(TARGET_CFLAGS)" \
		LDFLAGS="$(TARGET_LDFLAGS)" \
		PKG_CONFIG="$(PKG_CONFIG_HOST_BINARY)" \
		VERSION="$(TINYMUSIC_VERSION)"
endef

define TINYMUSIC_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/tinymusic $(TARGET_DIR)/usr/bin/tinymusic
	# text and icons of the Android layout
	$(INSTALL) -d $(TARGET_DIR)/usr/share/fonts/android
	$(INSTALL) -m 0644 $(BR2_EXTERNAL_TINYMUSICOS_PATH)/../assets/android/*.ttf $(TARGET_DIR)/usr/share/fonts/android/
endef

$(eval $(generic-package))
