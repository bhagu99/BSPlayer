################################################################################
#
# mali-csffw (Mali-G610 firmware for the panthor driver, from linux-firmware)
#
################################################################################

# a linux-firmware release tag; the file is immutable at a tag
MALI_CSFFW_VERSION = 20261124
MALI_CSFFW_SITE = https://gitlab.com/kernel-firmware/linux-firmware/-/raw/$(MALI_CSFFW_VERSION)/arm/mali/arch10.8
MALI_CSFFW_SOURCE = mali_csffw.bin
MALI_CSFFW_EXTRA_DOWNLOADS = https://gitlab.com/kernel-firmware/linux-firmware/-/raw/$(MALI_CSFFW_VERSION)/LICENCE.mali-csffw-vpu
MALI_CSFFW_LICENSE = Redistributable, no modification (Arm)
MALI_CSFFW_LICENSE_FILES = LICENCE.mali-csffw-vpu

define MALI_CSFFW_EXTRACT_CMDS
	cp $(MALI_CSFFW_DL_DIR)/mali_csffw.bin $(MALI_CSFFW_DL_DIR)/LICENCE.mali-csffw-vpu $(@D)/
endef

define MALI_CSFFW_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/mali_csffw.bin \
		$(TARGET_DIR)/lib/firmware/arm/mali/arch10.8/mali_csffw.bin
endef

$(eval $(generic-package))
