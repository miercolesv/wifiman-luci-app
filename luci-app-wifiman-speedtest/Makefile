include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-wifiman-speedtest
PKG_VERSION:=1.0.0
PKG_RELEASE:=1

PKG_LICENSE:=MIT

include $(INCLUDE_DIR)/package.mk

define Package/luci-app-wifiman-speedtest
  SECTION:=luci
  CATEGORY:=LuCI
  SUBMENU:=3. Applications
  TITLE:=LuCI page for wifiman-speedtest
  DEPENDS:=+luci-base +wifiman-speedtest
  PKGARCH:=all
endef

define Package/luci-app-wifiman-speedtest/description
  Settings and live status of the WiFiman speed test server.
endef

define Build/Compile
endef

define Package/luci-app-wifiman-speedtest/install
	$(INSTALL_DIR) $(1)/www/luci-static/resources/view $(1)/usr/share/luci/menu.d $(1)/usr/share/rpcd/acl.d
	$(INSTALL_DATA) ./files/view.js $(1)/www/luci-static/resources/view/wifiman-speedtest.js
	$(INSTALL_DATA) ./files/menu.json $(1)/usr/share/luci/menu.d/luci-app-wifiman-speedtest.json
	$(INSTALL_DATA) ./files/acl.json $(1)/usr/share/rpcd/acl.d/luci-app-wifiman-speedtest.json
endef

define Package/luci-app-wifiman-speedtest/postinst
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] || /etc/init.d/rpcd reload
exit 0
endef

$(eval $(call BuildPackage,luci-app-wifiman-speedtest))
