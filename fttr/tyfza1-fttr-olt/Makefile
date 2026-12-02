include $(TOPDIR)/rules.mk

PKG_NAME:=tyfza1-fttr-olt
PKG_VERSION:=2026.11.28
PKG_RELEASE:=3

include $(INCLUDE_DIR)/package.mk

define Package/tyfza1-fttr-olt
  SECTION:=net
  CATEGORY:=Network
  TITLE:=TYFZA1 2.5G GPON FTTR OLT transport, OMCI provisioner, and LuCI UI
  DEPENDS:=@TARGET_rtl9617c +ucode +rpcd
endef

define Package/tyfza1-fttr-olt/description
  Persistent OpenWrt bring-up, multi-ONU (Slots 0..15) OMCI ME 130 (802.1p Mapper)
  provisioning suite, ucode ubus fttr adapter, and LazuliKao/luci-app-fttr frontend
  with Simplified Chinese translation for the TYFZA1 2.5G GPON FTTR master OLT.
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) -O2 -I./src src/fttr_link_repair.c -o $(PKG_BUILD_DIR)/fttr_link_repair
	$(TARGET_CC) $(TARGET_CFLAGS) -O2 src/fttr_transaction_probe.c -o $(PKG_BUILD_DIR)/fttr_transaction_probe
	$(TARGET_CC) $(TARGET_CFLAGS) -O2 src/fttr_discovery_probe.c -o $(PKG_BUILD_DIR)/fttr_discovery_probe
	$(TARGET_CC) $(TARGET_CFLAGS) -O2 src/fpga_tool.c -o $(PKG_BUILD_DIR)/fpga_tool
endef

define Package/tyfza1-fttr-olt/install
	$(INSTALL_DIR) $(1)/usr/lib/fttr $(1)/etc/init.d $(1)/usr/libexec/rpcd
	$(INSTALL_DIR) $(1)/usr/share/luci/menu.d $(1)/usr/share/rpcd/acl.d
	$(INSTALL_DIR) $(1)/www/luci-static/resources/view/fttr $(1)/usr/lib/lua/luci/i18n
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/fttr_link_repair $(1)/usr/lib/fttr/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/fttr_transaction_probe $(1)/usr/lib/fttr/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/fttr_discovery_probe $(1)/usr/lib/fttr/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/fpga_tool $(1)/usr/lib/fttr/
	$(INSTALL_BIN) ./files/fttr-olt-daemon.sh $(1)/usr/lib/fttr/
	$(INSTALL_BIN) ./files/fttr-olt.init $(1)/etc/init.d/fttr-olt
	$(INSTALL_BIN) ./files/fttr.rpcd.uc $(1)/usr/libexec/rpcd/fttr
	$(INSTALL_DATA) ./files/fttr.zh-cn.lmo $(1)/usr/lib/lua/luci/i18n/fttr.zh-cn.lmo
	$(INSTALL_DATA) ./files/luci/menu.d/luci-app-fttr.json $(1)/usr/share/luci/menu.d/
	$(INSTALL_DATA) ./files/luci/acl.d/luci-app-fttr.json $(1)/usr/share/rpcd/acl.d/
	$(INSTALL_DATA) ./files/luci/view/fttr/*.js $(1)/www/luci-static/resources/view/fttr/
endef

$(eval $(call BuildPackage,tyfza1-fttr-olt))
