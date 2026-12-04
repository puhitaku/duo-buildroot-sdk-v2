################################################################################
#
# fr24feed
#
################################################################################

FR24FEED_VERSION = 1.0.57-1
FR24FEED_SOURCE = fr24feed_$(FR24FEED_VERSION)_arm64.tgz
FR24FEED_SITE = https://repo-feed.flightradar24.com/rpi_binaries
FR24FEED_LICENSE = PROPRIETARY
FR24FEED_LICENSE_FILES = licences/LICENSE.fr24feed.txt
FR24FEED_REDISTRIBUTE = NO

define FR24FEED_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/fr24feed $(TARGET_DIR)/usr/bin/fr24feed
	$(INSTALL) -D -m 0755 $(FR24FEED_PKGDIR)/fr24feed-signup \
		$(TARGET_DIR)/usr/bin/fr24feed-signup
	$(INSTALL) -D -m 0644 $(FR24FEED_PKGDIR)/fr24feed.ini \
		$(TARGET_DIR)/etc/fr24feed.ini
endef

define FR24FEED_INSTALL_INIT_SYSV
	$(INSTALL) -D -m 0755 $(FR24FEED_PKGDIR)/S80fr24feed \
		$(TARGET_DIR)/etc/init.d/S80fr24feed
endef

$(eval $(generic-package))
