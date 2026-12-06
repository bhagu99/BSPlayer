################################################################################
#
# bsp-aa (BSPlayer's Android Auto helper, built against aasdk)
#
################################################################################

# The download is aasdk (opencardev, branch newdev) at a pinned commit; our own
# CMakeLists and program from src/aa are copied in after extraction.
BSP_AA_VERSION = 9bf6adf933665dee26532201719fac14a047ccf1
BSP_AA_SITE = $(call github,opencardev,aasdk,$(BSP_AA_VERSION))
BSP_AA_LICENSE = GPL-3.0+
BSP_AA_LICENSE_FILES = bsp-aa/COPYING
BSP_AA_SUBDIR = bsp-aa
BSP_AA_DEPENDENCIES = alsa-lib boost host-pkgconf host-protobuf libusb openssl protobuf
BSP_AA_CONF_OPTS = \
	-DCMAKE_VERBOSE_MAKEFILE=ON \
	-DAASDK_DIR=$(@D) \
	-DBSP_AA_VERSION=$(TINYMUSIC_VERSION) \
	-DProtobuf_PROTOC_EXECUTABLE=$(HOST_DIR)/bin/protoc

define BSP_AA_COPY_HELPER_SOURCES
	mkdir -p $(@D)/bsp-aa
	cp $(BR2_EXTERNAL_TINYMUSICOS_PATH)/../src/aa/CMakeLists.txt \
		$(BR2_EXTERNAL_TINYMUSICOS_PATH)/../src/aa/bsp-aa.cpp \
		$(BR2_EXTERNAL_TINYMUSICOS_PATH)/../src/aa/COPYING \
		$(@D)/bsp-aa/
endef
BSP_AA_POST_EXTRACT_HOOKS += BSP_AA_COPY_HELPER_SOURCES

$(eval $(cmake-package))
