################################################################################
#
# go2rtc
#
################################################################################

GO2RTC_VERSION = 1.10.0
GO2RTC_SOURCE = go2rtc_linux_arm64
GO2RTC_SITE = https://github.com/AlexxIT/go2rtc/releases/download/v$(GO2RTC_VERSION)
GO2RTC_LICENSE = MIT
GO2RTC_DEPENDENCIES = host-upx

define GO2RTC_EXTRACT_CMDS
	cp $(GO2RTC_DL_DIR)/$(GO2RTC_SOURCE) $(@D)/go2rtc
endef

# The release is packed with UPX, which unpacks the whole binary into
# memory that cannot be paged out. Unpacked, it runs from the page cache.
define GO2RTC_BUILD_CMDS
	$(HOST_DIR)/bin/upx -d -q $(@D)/go2rtc
endef

define GO2RTC_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/go2rtc $(TARGET_DIR)/usr/bin/go2rtc
	$(INSTALL) -D -m 0644 $(GO2RTC_PKGDIR)/go2rtc.yaml \
		$(TARGET_DIR)/etc/go2rtc.yaml
endef

define GO2RTC_INSTALL_INIT_SYSV
	$(INSTALL) -D -m 0755 $(GO2RTC_PKGDIR)/S90go2rtc \
		$(TARGET_DIR)/etc/init.d/S90go2rtc
endef

$(eval $(generic-package))
