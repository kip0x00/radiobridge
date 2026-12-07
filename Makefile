include $(TOPDIR)/rules.mk

PKG_NAME:=radiobridge
PKG_VERSION:=1.0
PKG_RELEASE:=1

PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)

include $(INCLUDE_DIR)/package.mk

define Package/$(PKG_NAME)
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Radio Protocol Bridge
  DEPENDS:=+libpthread
endef

define Package/$(PKG_NAME)/description
  Transparent protocol bridge between Radio (COM) and TCP server
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(MAKE) -C $(PKG_BUILD_DIR) \
		CC="$(TARGET_CC)"
endef

define Package/$(PKG_NAME)/install
	$(INSTALL_DIR) $(1)/usr/bin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/radiobridge $(1)/usr/bin/
	$(INSTALL_DIR) $(1)/etc
	$(INSTALL_CONF) ./src/radiobridge.conf $(1)/etc/radiobridge.conf
	$(INSTALL_DIR) $(1)/etc/init.d
	$(INSTALL_BIN) ./files/radiobridge.init $(1)/etc/init.d/radiobridge
endef

$(eval $(call BuildPackage,$(PKG_NAME)))