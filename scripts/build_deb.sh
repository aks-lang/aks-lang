#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT_DIR"

VER="$(tr -d '[:space:]' < VERSION)"
ARCH="$(dpkg --print-architecture 2>/dev/null || echo amd64)"
STAGE_DIR="$(mktemp -d /tmp/aks_deb.XXXXXX)"
trap 'rm -rf "$STAGE_DIR"' EXIT
OUT_DEB="$ROOT_DIR/build/aks_${VER}_${ARCH}.deb"

if [ ! -x "$ROOT_DIR/build/aks" ]; then
  bash build.sh
fi

mkdir -p "$STAGE_DIR/DEBIAN" \
         "$STAGE_DIR/usr/bin" \
         "$STAGE_DIR/usr/lib" \
         "$STAGE_DIR/usr/include/aks"
chmod 0755 "$STAGE_DIR" "$STAGE_DIR/DEBIAN" "$STAGE_DIR/usr" \
           "$STAGE_DIR/usr/bin" "$STAGE_DIR/usr/lib" \
           "$STAGE_DIR/usr/include" "$STAGE_DIR/usr/include/aks"

cp "$ROOT_DIR/build/aks" "$STAGE_DIR/usr/bin/aks"
[ -f "$ROOT_DIR/build/aksls" ] && cp "$ROOT_DIR/build/aksls" "$STAGE_DIR/usr/bin/aksls"
[ -f "$ROOT_DIR/build/aksfmt" ] && cp "$ROOT_DIR/build/aksfmt" "$STAGE_DIR/usr/bin/aksfmt"
[ -f "$ROOT_DIR/build/akslint" ] && cp "$ROOT_DIR/build/akslint" "$STAGE_DIR/usr/bin/akslint"
[ -f "$ROOT_DIR/build/libaks.so" ] && cp "$ROOT_DIR/build/libaks.so" "$STAGE_DIR/usr/lib/libaks.so"
cp "$ROOT_DIR"/include/*.h "$STAGE_DIR/usr/include/aks/"
chmod 0755 "$STAGE_DIR/usr/bin/"*
chmod 0644 "$STAGE_DIR/usr/include/aks/"*
[ -f "$STAGE_DIR/usr/lib/libaks.so" ] && chmod 0644 "$STAGE_DIR/usr/lib/libaks.so"

cat > "$STAGE_DIR/DEBIAN/control" <<EOF
Package: aks
Version: ${VER}
Section: devel
Priority: optional
Architecture: ${ARCH}
Maintainer: Anoop Kumar Sharma <https://github.com/aks-lang/aks-lang>
Depends: libc6
Recommends: liburing2
Homepage: https://github.com/aks-lang/aks-lang
Description: AKS Programming Language
 Systems and application programming language engineered for predictable performance,
 explicit ownership and deterministic resource lifecycles, and a unified developer
 toolchain in a single native binary.
EOF
chmod 0644 "$STAGE_DIR/DEBIAN/control"

dpkg-deb --root-owner-group --build "$STAGE_DIR" "$OUT_DEB"
echo "Built Debian package: $OUT_DEB"
