################################################################################
#
# flycast (Dreamcast / NAOMI emulator, started by BSPlayer on the user's games)
#
################################################################################

FLYCAST_VERSION = v2.7
FLYCAST_SITE = https://github.com/flyinghead/flycast.git
FLYCAST_SITE_METHOD = git
FLYCAST_GIT_SUBMODULES = YES
FLYCAST_LICENSE = GPL-2.0+
FLYCAST_LICENSE_FILES = LICENSE
FLYCAST_DEPENDENCIES = alsa-lib host-pkgconf libcurl mesa3d sdl2 zlib
FLYCAST_SUPPORTS_IN_SOURCE_BUILD = NO

# OpenGL ES through the system SDL2 (KMS/DRM): no Vulkan, no breakpad, no Lua,
# no OpenMP (the musl toolchain has no libgomp); bundled libzip and libchdr.
# Its bundled libusb (DreamPicoPort controller support) must not want udev:
# the image has mdev, no libudev. sysroot-includes.cmake keeps the sysroot's
# usr/include out of the -isystem list (see the comment there).
FLYCAST_CONF_OPTS = \
	-DCMAKE_VERBOSE_MAKEFILE=ON \
	-DCMAKE_PROJECT_INCLUDE=$(FLYCAST_PKGDIR)/sysroot-includes.cmake \
	-DUSE_HOST_SDL=ON \
	-DUSE_OPENGL=ON \
	-DUSE_GLES=ON \
	-DUSE_VULKAN=OFF \
	-DUSE_ALSA=ON \
	-DUSE_LIBAO=OFF \
	-DUSE_PULSEAUDIO=OFF \
	-DUSE_OSS=OFF \
	-DUSE_BREAKPAD=OFF \
	-DUSE_LUA=OFF \
	-DUSE_OPENMP=OFF \
	-DUSE_DISCORD=OFF \
	-DUSE_LIBCDIO=OFF \
	-DUSE_HOST_LIBZIP=OFF \
	-DUSE_HOST_LIBCHDR=OFF \
	-DUSE_HOST_GLSLANG=OFF \
	-DENABLE_LOG=OFF \
	-DENABLE_GDB_SERVER=OFF \
	-DENABLE_CTEST=OFF \
	-DLIBUSB_ENABLE_UDEV=OFF

define FLYCAST_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/buildroot-build/flycast $(TARGET_DIR)/usr/bin/flycast
endef

$(eval $(cmake-package))
