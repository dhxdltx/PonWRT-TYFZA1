#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
P=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
TREE=${1:-$P/sources/openwrt}
TREE=$(realpath "$TREE")
PACKAGES=$(sed -n 's/^CONFIG_PACKAGE_\([^=]*\)=[ym]$/\1/p' "$TREE/.config")
cp "$P/configs/feeds.conf" "$TREE/feeds.conf"
cd "$TREE"
if [ -n "${TYFZA1_PROXY:-}" ]; then
    export http_proxy=$TYFZA1_PROXY https_proxy=$TYFZA1_PROXY
fi
# Single-package repositories are not feeds containing package folders.
# Their checkout directory must match the package name for luci.mk to name the package.
checkout_standalone_package() {
    key=$1
    name=$2
    checkout="$TREE/feeds/$name"
    link="$TREE/package/$name"
    set -- $(python3 -c 'import json,sys; s=json.load(open(sys.argv[1]))[sys.argv[2]]; print(s["url"],s["commit"])' "$P/port/sources.lock.json" "$key")
    mkdir -p "$TREE/feeds" "$TREE/package"
    if [ ! -d "$checkout/.git" ]; then
        git init "$checkout"
    fi
    if ! git -C "$checkout" diff --quiet || ! git -C "$checkout" diff --cached --quiet; then
        echo "$name checkout has local changes; refusing to replace them" >&2
        exit 1
    fi
    if [ "$(git -C "$checkout" rev-parse --verify HEAD 2>/dev/null || true)" != "$2" ]; then
        git -C "$checkout" fetch --depth=1 "$1" "$2"
        git -C "$checkout" checkout --detach "$2"
    fi
    if [ -e "$link" ] && [ ! -L "$link" ]; then
        echo "package/$name already exists and is not a managed symlink" >&2
        exit 1
    fi
    ln -sfn "$checkout" "$link"
}
checkout_standalone_package luci_theme_argon luci-theme-argon
checkout_standalone_package luci_app_antifraud luci-app-antifraud
./scripts/feeds update packages luci squishybird pkg_installer
cp "$P/port/host-patches/190-ttyd-foreign-uv-loop.patch" feeds/packages/utils/ttyd/patches/
for change in 191-ttyd-package-defaults.patch 194-samba4-share-defaults.patch \
    195-openvswitch-crc32c.patch 196-batman-native-cfg80211.patch; do
    defaults="$P/port/host-patches/$change"
    git -C feeds/packages apply --reverse --check "$defaults" 2>/dev/null || git -C feeds/packages apply "$defaults"
done
sh "$P/port/scripts/apply-luci-patches.sh" "$TREE"
printf '%s\n' "$PACKAGES" | xargs ./scripts/feeds install cgi-io luasrcdiet luci
sh "$P/port/scripts/apply-luci-patches.sh" "$TREE"
printf '%s\n' "$PACKAGES" | xargs ./scripts/feeds install cgi-io luasrcdiet luci

./scripts/feeds install -p istore luci-app-store
./scripts/feeds install -p squishybird luci-app-squishybird
./scripts/feeds install -p pkg_installer luci-app-pkg-installer pkg-installer pkg-installer-apk
# Existing build trees retain .config; select the new default there as well.
sed -i '/^CONFIG_PACKAGE_luci-theme-argon=/d; /^# CONFIG_PACKAGE_luci-theme-argon is not set$/d; /^CONFIG_PACKAGE_luci-i18n-argon-config-zh-cn=/d; /^# CONFIG_PACKAGE_luci-i18n-argon-config-zh-cn is not set$/d' .config
printf '%s\n' 'CONFIG_PACKAGE_luci-theme-argon=y' 'CONFIG_PACKAGE_luci-i18n-argon-config-zh-cn=y' >> .config
# Each LuCI app owns its translation catalog; base and theme catalogs do not cover it.
sed -i '/^CONFIG_LUCI_LANG_zh_Hans=/d; /^# CONFIG_LUCI_LANG_zh_Hans is not set$/d' .config
printf '%s\n' 'CONFIG_LUCI_LANG_zh_Hans=y' >> .config
