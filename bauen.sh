#!/bin/sh
# Baut aus dem Original-Image von Sagemcom die Firmware für das AudioCenter 2. Läuft unter Linux (x86_64), ohne root.
# Aufruf: sh bauen.sh PFAD/ZU/rootfs2.squashfs-RM50-YD3-V0.45-P-20121210-204454.img3
# Fehlende Werkzeuge und FAAD2 werden nach arbeit/laden/ heruntergeladen (rund 100 MB); schon vorhandene Dateien dort werden benutzt.
set -e
HIER=$(cd "$(dirname "$0")" && pwd)
fehler() { echo "ABBRUCH: $*" >&2; exit 1; }
[ -f "$1" ] || fehler "Original-Image fehlt. Aufruf: sh bauen.sh PFAD/ZUM/rootfs2…img3"
ORIGINAL=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
for P in gcc make patch python3 unsquashfs tar md5sum sha256sum; do command -v $P >/dev/null || fehler "$P fehlt (siehe doku/bauen.md)"; done
[ "$(md5sum <"$ORIGINAL" | cut -d' ' -f1)" = 9b0f8a74fe34780dccbda9c6d77b3a7b ] || fehler "Das ist nicht das erwartete Original (Sagemcom V0.45, rootfs2)"

Q=$HIER/quellen
A=$HIER/arbeit
L=$A/laden
FASSUNG=$(cat "$Q/image/fassung")
mkdir -p "$L"
hole() { # DATEI URL
	[ -s "$L/$1" ] && return
	command -v wget >/dev/null || fehler "wget fehlt"
	echo "== lade $1"
	wget -q -O "$L/$1.teil" "$2" || fehler "$2 nicht erreichbar"
	mv "$L/$1.teil" "$L/$1"
}

echo "== Werkzeuge"
C=$A/armv5l-linux-musleabi-cross/bin/armv5l-linux-musleabi
if [ ! -x "$C-gcc" ]; then
	hole armv5l-linux-musleabi-cross.tgz https://musl.cc/armv5l-linux-musleabi-cross.tgz
	tar xzf "$L/armv5l-linux-musleabi-cross.tgz" -C "$A"
fi
SQ=$A/squashfs3.0/squashfs-tools
if [ ! -x "$SQ/mksquashfs" ]; then
	hole squashfs3.0.tar.gz https://downloads.sourceforge.net/project/squashfs/squashfs/squashfs3.0/squashfs3.0.tar.gz
	tar xzf "$L/squashfs3.0.tar.gz" -C "$A"
	make -s -C "$SQ" CC="gcc -std=gnu89 -fcommon -w -include sys/sysmacros.h" mksquashfs
fi

echo "== FAAD2 (AAC-Dekoder)"
F=$A/faad2-2.11.4
if [ ! -s "$A/faad.a" ]; then
	hole faad2-2.11.4.tar.gz https://github.com/knik0/faad2/archive/refs/tags/2.11.4.tar.gz
	echo "ee479ccbae4a8387ab696e6f21a481bd83fe3881471cafa81b4ae59d7d3aed43  $L/faad2-2.11.4.tar.gz" | sha256sum -c - >/dev/null || fehler "FAAD2: Prüfsumme passt nicht"
	rm -rf "$F" "$A/faad-o"
	tar xzf "$L/faad2-2.11.4.tar.gz" -C "$A"
	patch -s -d "$F" -p1 <"$Q/faad2/faad2-2.11.4-rm50.patch"
	mkdir "$A/faad-o"
	(cd "$A/faad-o" && "$C-gcc" -w -c -ffunction-sections -fdata-sections -DHAVE_INTTYPES_H=1 -DHAVE_MEMCPY=1 -DHAVE_STRING_H=1 -DHAVE_STRINGS_H=1 \
		-DHAVE_SYS_TYPES_H=1 -DSTDC_HEADERS=1 -DFIXED_POINT -DSBR_LOW_POWER -DSBR_MONO_MIX '-DPACKAGE_VERSION="2.11.4"' \
		-I"$F/include" -I"$F/libfaad" -O2 -marm -mcpu=arm926ej-s -mfloat-abi=soft "$F"/libfaad/*.c && "$C-ar" rcs "$A/faad.a" ./*.o)
fi

echo "== radiod und tunerfix"
python3 "$Q/radiod/seite_packen.py" "$Q/radiod"
ARM="-static -no-pie -Os -Wall -Wno-format-truncation -march=armv5te -mtune=arm926ej-s -mfloat-abi=soft -Wl,--gc-sections"
"$C-gcc" $ARM -I"$F/include" -o "$A/radiod" "$Q/radiod/radiod.c" "$A/faad.a" -lm
"$C-gcc" $ARM -o "$A/tunerfix" "$Q/tunerfix/tunerfix.c"
"$C-strip" "$A/radiod" "$A/tunerfix"

echo "== Dateibaum"
Y=$A/yd3
[ -d "$Y" ] && chmod -R u+w "$Y" && rm -rf "$Y"
unsquashfs -q -n -d "$Y" "$ORIGINAL" >/dev/null
chmod u+w "$Y" "$Y/bin" "$Y/runmmi.sh" # die Rechte aller anderen Dateien bleiben, wie sie sind
[ ! -d "$Y/Test-signal" ] || chmod -R u+w "$Y/Test-signal"
python3 "$Q/image/patch_runmmi.py" "$Y/runmmi.sh"
chmod u+w "$Y/bin/yd3app"
python3 "$Q/image/patch_yd3app.py" "$Y/bin/yd3app"
mkdir "$Y/zusatz"
for D in login.sh eth0.script start-radiod.sh app-update.sh netz-holen.sh netz-schreiben.sh netz-modus.sh netz-kabel.sh firmware-update.sh fassung \
	start.raw fwu-laeuft.raw fwu-fertig.raw fwu-fehler.raw; do cp "$Q/image/$D" "$Y/zusatz/"; done
cp "$A/radiod" "$A/tunerfix" "$Q/tmc/tmc.dat" "$Y/zusatz/"
# Werks-Testprogramm und seine Test-MP3s machen Platz, an ihre Stelle tritt der Notfallmodus
rm -rf "$Y/Test-signal" "$Y/bin/ats" "$Y/rundtm.sh"
cp "$Q/image/notfall.sh" "$Y/bin/ats"
cp "$Q/image/notfall.sh" "$Y/rundtm.sh"
cp "$Q/image/udhcpc" "$Y/bin/udhcpc"
chmod 555 "$Y/runmmi.sh" "$Y"/zusatz/* "$Y/bin/ats" "$Y/rundtm.sh" "$Y/bin/udhcpc"
for D in "$Y"/zusatz/*.sh "$Y/zusatz/eth0.script" "$Y/bin/ats" "$Y/bin/udhcpc" "$Y/rundtm.sh" "$Y/runmmi.sh"; do sh -n "$D" || fehler "Skriptfehler in $D"; done

echo "== Image"
Z=$HIER/AudioCenter-Firmware-$FASSUNG.img3
rm -f "$Z"
# Der Kernel des Radios liest nur squashfs 3.0
"$SQ/mksquashfs" "$Y" "$Z" -le -noI -all-root >/dev/null
chmod 644 "$Z"
python3 "$Q/image/image_kennung.py" "$Z" "$FASSUNG"
[ "$(wc -c <"$Z")" -le 18874368 ] || fehler "Image zu groß"
echo "Fertig: $Z"
md5sum "$Z"
