#!/bin/sh
# Build the packages with an unpacked OpenWrt SDK.
#
#   tools/build.sh <SDK directory> [output directory]
#
# A 25.12 SDK makes .apk files, a 24.10 SDK makes .ipk files. The SDK must be
# for the router's target: mediatek/filogic for the GL.iNet GL-MT6000.
set -eu
[ $# -ge 1 ] || { sed -n '2,7s/^# \{0,1\}//p' "$0"; exit 2; }
here=$(cd "$(dirname "$0")/.." && pwd)
sdk=$(cd "$1" && pwd)
mkdir -p "${2:-$here/dist}"
out=$(cd "${2:-$here/dist}" && pwd)

packages="wifiman-speedtest luci-app-wifiman-speedtest"
for p in $packages; do
	ln -sfn "$here/$p" "$sdk/package/$p"
done

# luci-base comes from the LuCI feed and is only needed on the router. The SDK
# warns that it does not know it and goes on.
make -C "$sdk" defconfig >"$out/build.log" 2>&1
for p in $packages; do
	make -C "$sdk" "package/$p/clean" "package/$p/compile" V=s >>"$out/build.log" 2>&1 ||
		{ tail -40 "$out/build.log"; exit 1; }
	version=$(sed -n 's/^PKG_VERSION:=//p' "$here/$p/Makefile")
	release=$(sed -n 's/^PKG_RELEASE:=//p' "$here/$p/Makefile")
	find "$sdk/bin" -name "${p}[-_]$version-r$release*.[ai]pk" -exec cp {} "$out/" \;
done
ls -l "$out"
