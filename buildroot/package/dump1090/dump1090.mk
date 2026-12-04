################################################################################
#
# dump1090
#
################################################################################

DUMP1090_VERSION = 9.0
DUMP1090_SITE = $(call github,flightaware,dump1090,v$(DUMP1090_VERSION))
DUMP1090_LICENSE = GPL-2.0+
DUMP1090_LICENSE_FILES = LICENSE
DUMP1090_DEPENDENCIES = host-pkgconf ncurses
DUMP1090_MAKE_OPTS = BLADERF=no LIMESDR=no

# The Makefile takes ARCH from the build host's uname, and builds the NEON
# code only with cpu_features to choose it at runtime.
ifeq ($(BR2_aarch64),y)
DUMP1090_MAKE_OPTS += ARCH=aarch64 CPUFEATURES=yes
else
DUMP1090_MAKE_OPTS += CPUFEATURES=no
endif

ifeq ($(BR2_PACKAGE_HACKRF),y)
DUMP1090_DEPENDENCIES += hackrf
DUMP1090_MAKE_OPTS += HACKRF=yes
else
DUMP1090_MAKE_OPTS += HACKRF=no
endif

ifeq ($(BR2_PACKAGE_LIBRTLSDR),y)
DUMP1090_DEPENDENCIES += librtlsdr
DUMP1090_MAKE_OPTS += RTLSDR=yes
else
DUMP1090_MAKE_OPTS += RTLSDR=no
endif

define DUMP1090_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) $(TARGET_CONFIGURE_OPTS) PREFIX=/usr \
		-C $(@D) $(DUMP1090_MAKE_OPTS)
endef

define DUMP1090_INSTALL_TARGET_CMDS
	$(INSTALL) -m 0755 -D $(@D)/dump1090 $(TARGET_DIR)/usr/bin/dump1090
	$(INSTALL) -m 0755 -D $(@D)/view1090 $(TARGET_DIR)/usr/bin/view1090
	$(INSTALL) -d $(TARGET_DIR)/usr/share/dump1090
	cp -r $(@D)/public_html/* $(TARGET_DIR)/usr/share/dump1090
	$(INSTALL) -m 0644 -D $(DUMP1090_PKGDIR)/dump1090.default \
		$(TARGET_DIR)/etc/default/dump1090
endef

define DUMP1090_INSTALL_INIT_SYSV
	$(INSTALL) -m 0755 -D $(DUMP1090_PKGDIR)/S70dump1090 \
		$(TARGET_DIR)/etc/init.d/S70dump1090
endef

$(eval $(generic-package))
