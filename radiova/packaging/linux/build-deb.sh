#!/bin/sh
# Build an Ubuntu .deb for Radiova.
# Uses the libraries already on this Ubuntu release; it is not a portable
# bundle for older Ubuntu versions.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
LINUX=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
BUILD=${RADIOVA_BUILD:-"$ROOT/build"}
APP_VERSION=$(sed -n 's/^project(Radiova VERSION \([0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")
ARCH=$(dpkg --print-architecture)
DIST=$(. /etc/os-release && printf '%s' "${VERSION_CODENAME:-ubuntu}")

if [ ! -x "$BUILD/radiova" ]; then
    echo "Build Radiova first: cmake --build \"$BUILD\" --target radiova" >&2
    exit 1
fi

STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
PKG="$STAGE/radiova"

install -d "$PKG/DEBIAN" \
    "$PKG/usr/bin" \
    "$PKG/usr/share/applications" \
    "$PKG/usr/share/icons/hicolor/512x512/apps" \
    "$PKG/usr/share/doc/radiova"

install -m 755 "$BUILD/radiova" "$PKG/usr/bin/radiova"
install -m 644 "$LINUX/radiova.desktop" "$PKG/usr/share/applications/radiova.desktop"
install -m 644 "$ROOT/resources/radiova-icon.png" \
    "$PKG/usr/share/icons/hicolor/512x512/apps/radiova.png"
install -m 644 "$ROOT/../LICENSE" "$PKG/usr/share/doc/radiova/copyright"
install -m 644 "$ROOT/third_party/quickjs/LICENSE" "$PKG/usr/share/doc/radiova/quickjs-license"

# Shared libraries come from the binary. The SQLite driver and the TIFF and WebP
# plugins are loaded at runtime, so they are named here as well.
install -d "$STAGE/debian"
printf 'Source: radiova\n\nPackage: radiova\nArchitecture: any\nDepends: ${shlibs:Depends}\n' > "$STAGE/debian/control"
SHLIBS=$(cd "$STAGE" && dpkg-shlibdeps -O -e "$PKG/usr/bin/radiova" 2>/dev/null | sed -n 's/^shlibs:Depends=//p')
if [ -z "$SHLIBS" ]; then
    echo "Could not resolve shared-library dependencies." >&2
    exit 1
fi
DEPENDS="$SHLIBS, libqt6sql6-sqlite, qt6-image-formats-plugins, qt6-wayland, libgl1, libegl1"

SIZE=$(du -sk "$PKG/usr" | awk '{print $1}')

cat > "$PKG/DEBIAN/control" <<EOF
Package: radiova
Version: $APP_VERSION
Section: graphics
Priority: optional
Architecture: $ARCH
Depends: $DEPENDS
Maintainer: Radiova <radiova@localhost>
Installed-Size: $SIZE
Description: Radiova DICOM workstation
 Radiova is a cross-platform DICOM workstation for viewing studies,
 querying and retrieving from PACS nodes, and sending images.
 .
 This package is built for Ubuntu $DIST ($ARCH) and uses that release's
 Qt, VTK, GDCM, and DCMTK libraries.
EOF

cat > "$PKG/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q /usr/share/icons/hicolor || true
fi
EOF

cat > "$PKG/DEBIAN/postrm" <<'EOF'
#!/bin/sh
set -e
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q /usr/share/icons/hicolor || true
fi
EOF

chmod 755 "$PKG/DEBIAN/postinst" "$PKG/DEBIAN/postrm"

OUT="$LINUX/radiova_${APP_VERSION}_${ARCH}.deb"
fakeroot dpkg-deb --build "$PKG" "$OUT" >/dev/null
echo "$OUT"
