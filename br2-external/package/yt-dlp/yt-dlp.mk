################################################################################
#
# yt-dlp (official zipapp release; Python >= 3.11 + a JavaScript runtime)
#
################################################################################

YT_DLP_VERSION = 2026.11.23
YT_DLP_SOURCE = yt-dlp
YT_DLP_SITE = https://github.com/yt-dlp/yt-dlp/releases/download/$(YT_DLP_VERSION)
YT_DLP_LICENSE = Unlicense

define YT_DLP_EXTRACT_CMDS
	cp $(YT_DLP_DL_DIR)/$(YT_DLP_SOURCE) $(@D)/yt-dlp
endef

define YT_DLP_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/yt-dlp $(TARGET_DIR)/usr/lib/tinymusic/yt-dlp
endef

$(eval $(generic-package))
