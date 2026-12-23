include $(TOPDIR)/rules.mk

PKG_NAME:=wifiman-speedtest
PKG_VERSION:=1.0.1
PKG_RELEASE:=1

PKG_LICENSE:=MIT

include $(INCLUDE_DIR)/package.mk

define Package/wifiman-speedtest
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Local speed test server for the WiFiman app
endef

define Package/wifiman-speedtest/description
  Answers WiFiman's continuous throughput test (Signal tab) on port 8901,
  so that it works with an OpenWrt router as the gateway.
endef

define Package/wifiman-speedtest/conffiles
/etc/config/wifiman-speedtest
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_CPPFLAGS) $(TARGET_LDFLAGS) \
		-std=gnu11 -Wall -Wextra -DVERSION='"$(PKG_VERSION)"' \
		-o $(PKG_BUILD_DIR)/wifiman-speedtest $(PKG_BUILD_DIR)/wifiman-speedtest.c
endef

define Package/wifiman-speedtest/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/wifiman-speedtest $(1)/usr/sbin/
	$(INSTALL_BIN) ./files/wifiman-speedtest.init $(1)/etc/init.d/wifiman-speedtest
	$(INSTALL_CONF) ./files/wifiman-speedtest.config $(1)/etc/config/wifiman-speedtest
endef

# On an update the old program would go on running, because its command is the same.
define Package/wifiman-speedtest/postinst
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] || /etc/init.d/wifiman-speedtest restart
exit 0
endef

$(eval $(call BuildPackage,wifiman-speedtest))
