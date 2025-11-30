#!/usr/bin/env bash
set -euo pipefail

# Build Debian packages for rootless (iphoneos-arm64) or roothide (iphoneos-arm64e).
# Usage:
#   ./packaging/build-deb.sh rootless
#   ./packaging/build-deb.sh roothide

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
TARGET="${1:-rootless}"
VERSION="0.3.0"
PKG_ID="com.starmoor.iusbhost"

# Note: Procursus roothide ships arm64 Mach-O binaries & dylibs (including libusb-1.0.0.dylib)
# inside iphoneos-arm64e .deb packages. Building arm64e executables would fail to dlopen arm64
# libusb-1.0.0.dylib due to slice mismatch, so BUILD_ARCH stays arm64 for both targets.
BUILD_ARCH="arm64"

case "$TARGET" in
    rootless)
        DEB_ARCH="iphoneos-arm64"
        PREFIX="/var/jb"
        ;;
    roothide)
        DEB_ARCH="iphoneos-arm64e"
        PREFIX=""
        ;;
    *)
        echo "Usage: $0 <rootless|roothide>" >&2
        exit 2
        ;;
esac

echo "[*] Building binaries for ARCH=$BUILD_ARCH ($TARGET)..."
make -C "$ROOT_DIR" ARCH="$BUILD_ARCH" all

STAGE="$ROOT_DIR/dist/stage-$TARGET"
OUT_DEB="$ROOT_DIR/dist/${PKG_ID}_${VERSION}_${DEB_ARCH}.deb"
rm -rf "$STAGE"
mkdir -p \
    "$STAGE/DEBIAN" \
    "$STAGE${PREFIX}/usr/bin" \
    "$STAGE${PREFIX}/usr/lib" \
    "$STAGE${PREFIX}/usr/include/iuh" \
    "$STAGE${PREFIX}/usr/share/iusbhost/entitlements"

BINS=(usbrole iusb-grant iusb-ls iusb-reset iusb-xfer iusb-watch iusb-serial)
for b in "${BINS[@]}"; do
    cp "$ROOT_DIR/build/$BUILD_ARCH/$b" "$STAGE${PREFIX}/usr/bin/$b"
    chmod 0755 "$STAGE${PREFIX}/usr/bin/$b"
done

cp "$ROOT_DIR/build/$BUILD_ARCH/libiuh.a"   "$STAGE${PREFIX}/usr/lib/libiuh.a"
cp "$ROOT_DIR/include/iuh/usbrole.h"        "$STAGE${PREFIX}/usr/include/iuh/usbrole.h"
cp "$ROOT_DIR/include/iuh/serial.h"         "$STAGE${PREFIX}/usr/include/iuh/serial.h"
cp "$ROOT_DIR/include/iuh/jbpath.h"         "$STAGE${PREFIX}/usr/include/iuh/jbpath.h"
cp "$ROOT_DIR/include/iuh/libusb_dyn.h"     "$STAGE${PREFIX}/usr/include/iuh/libusb_dyn.h"
cp "$ROOT_DIR/entitlements/"*.plist         "$STAGE${PREFIX}/usr/share/iusbhost/entitlements/"

sign_bin() {
    local ent="$1"
    local bin="$2"
    ldid -Cadhoc -S"$ent" "$bin" 2>/dev/null || ldid -S"$ent" "$bin"
}

if command -v ldid >/dev/null 2>&1; then
    echo "[*] Signing binaries with ldid..."
    sign_bin "$ROOT_DIR/entitlements/usbrole.plist"      "$STAGE${PREFIX}/usr/bin/usbrole"
    sign_bin "$ROOT_DIR/entitlements/iusb-grant.plist"   "$STAGE${PREFIX}/usr/bin/iusb-grant"
    sign_bin "$ROOT_DIR/entitlements/libusb.plist"       "$STAGE${PREFIX}/usr/bin/iusb-ls"
    sign_bin "$ROOT_DIR/entitlements/libusb.plist"       "$STAGE${PREFIX}/usr/bin/iusb-xfer"
    sign_bin "$ROOT_DIR/entitlements/usbhost-full.plist" "$STAGE${PREFIX}/usr/bin/iusb-serial"
    sign_bin "$ROOT_DIR/entitlements/usbhost-full.plist" "$STAGE${PREFIX}/usr/bin/iusb-reset"
    sign_bin "$ROOT_DIR/entitlements/usbhost-full.plist" "$STAGE${PREFIX}/usr/bin/iusb-watch"
else
    echo "[!] Warning: ldid not found on build host; binaries must be signed on device." >&2
fi

cat > "$STAGE/DEBIAN/control" <<EOF
Package: ${PKG_ID}
Name: iUSBHost
Version: ${VERSION}
Architecture: ${DEB_ARCH}
Maintainer: Starmoor
Section: Utilities
Depends: ldid, libusb-1.0-0
Description: USB Host companion toolkit for jailbroken iOS (PD role, serial, watch, grant)
 Companion toolkit for Procursus libusb-1.0-0 on jailbroken iOS:
 USB-C PD role control (usbrole), IOKit USB Host entitlement signer (iusb-grant),
 descriptor viewer (iusb-ls), user-space USB-to-Serial terminal & PTY/TCP bridge
 (iusb-serial), hotplug monitor (iusb-watch), device reset (iusb-reset), and raw
 USB packet transfer tool (iusb-xfer).
EOF

cat > "$STAGE/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
PREFIX="__PREFIX__"
ENT_DIR="${PREFIX}/usr/share/iusbhost/entitlements"
LDID_BIN="${PREFIX}/usr/bin/ldid"
[ -x "$LDID_BIN" ] || LDID_BIN="$(command -v ldid 2>/dev/null || true)"
if [ -n "$LDID_BIN" ] && [ -x "$LDID_BIN" ]; then
    "$LDID_BIN" -Cadhoc -S"${ENT_DIR}/usbrole.plist"      "${PREFIX}/usr/bin/usbrole"     || true
    "$LDID_BIN" -Cadhoc -S"${ENT_DIR}/iusb-grant.plist"   "${PREFIX}/usr/bin/iusb-grant"  || true
    "$LDID_BIN" -Cadhoc -S"${ENT_DIR}/libusb.plist"       "${PREFIX}/usr/bin/iusb-ls"     || true
    "$LDID_BIN" -Cadhoc -S"${ENT_DIR}/libusb.plist"       "${PREFIX}/usr/bin/iusb-xfer"   || true
    "$LDID_BIN" -Cadhoc -S"${ENT_DIR}/usbhost-full.plist" "${PREFIX}/usr/bin/iusb-serial" || true
    "$LDID_BIN" -Cadhoc -S"${ENT_DIR}/usbhost-full.plist" "${PREFIX}/usr/bin/iusb-reset"  || true
    "$LDID_BIN" -Cadhoc -S"${ENT_DIR}/usbhost-full.plist" "${PREFIX}/usr/bin/iusb-watch"  || true
fi
exit 0
EOF
sed -i '' "s|__PREFIX__|${PREFIX}|g" "$STAGE/DEBIAN/postinst"
chmod 0755 "$STAGE/DEBIAN/postinst"

cat > "$STAGE/DEBIAN/prerm" <<'EOF'
#!/bin/sh
case "$1" in
    remove|purge)
        killall iusb-serial iusb-watch >/dev/null 2>&1 || true
        ;;
esac
exit 0
EOF
chmod 0755 "$STAGE/DEBIAN/prerm"

cat > "$STAGE/DEBIAN/postrm" <<'EOF'
#!/bin/sh
PREFIX="__PREFIX__"
case "$1" in
    remove|purge)
        rm -f "${PREFIX}/usr/bin/.iusb-grant."* /tmp/.iusb-grant.* >/dev/null 2>&1 || true
        rm -rf "${PREFIX}/usr/share/iusbhost" "${PREFIX}/usr/include/iuh" >/dev/null 2>&1 || true
        ;;
esac
exit 0
EOF
sed -i '' "s|__PREFIX__|${PREFIX}|g" "$STAGE/DEBIAN/postrm"
chmod 0755 "$STAGE/DEBIAN/postrm"

mkdir -p "$ROOT_DIR/dist"
if command -v dpkg-deb >/dev/null 2>&1; then
    dpkg-deb --root-owner-group -b -Zxz "$STAGE" "$OUT_DEB"
    echo "[+] Built $OUT_DEB"
else
    echo "[!] dpkg-deb not found; staged package tree at $STAGE"
fi
