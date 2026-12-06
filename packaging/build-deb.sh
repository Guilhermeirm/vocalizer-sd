#!/bin/bash
# Monta o pacote .deb a partir de build/sd_vocalizer e dos documentos. Uso: packaging/build-deb.sh (chamado por "make deb")
set -e
cd "$(dirname "$0")/.."
VER=$(sed -n 's/^#define VZ_VERSION "\(.*\)"/\1/p' src/vzcommon.h)
P=build/deb-pkg; rm -rf "$P"
mkdir -p "$P/DEBIAN" "$P/usr/bin" "$P/usr/lib/vocalizer-sd/idiomas" "$P/usr/share/doc/vocalizer-sd"
sed "s/@VERSION@/$VER/" packaging/control.in > "$P/DEBIAN/control"
install -m755 build/sd_vocalizer "$P/usr/lib/vocalizer-sd/sd_vocalizer"
install -m755 instalar.sh "$P/usr/lib/vocalizer-sd/instalar.sh"
install -m644 idiomas/*.txt "$P/usr/lib/vocalizer-sd/idiomas/"
ln -s /usr/lib/vocalizer-sd/instalar.sh "$P/usr/bin/vocalizer-sd-setup"
install -m644 docs/*.txt LICENSE "$P/usr/share/doc/vocalizer-sd/"
install -m755 scripts/*.sh scripts/*.py "$P/usr/share/doc/vocalizer-sd/"
dpkg-deb --root-owner-group -b "$P" "build/vocalizer-sd_${VER}_amd64.deb"
