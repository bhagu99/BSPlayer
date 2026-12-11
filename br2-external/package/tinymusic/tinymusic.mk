################################################################################
#
# tinymusic
#
################################################################################

TINYMUSIC_VERSION = 1.10.0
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
endef

$(eval $(generic-package))
