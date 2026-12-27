#!/bin/sh
# Netz-Update Schritt 2 (nur Notfallmodus = VOL. + Ein/Aus beim Einstecken):
# schreibt /root/update/rootfs2.img nach rootfs2 (/yd3, mtd8). Braucht kein Netz und kaum RAM.
# Aufruf: netz-schreiben.sh [schreiben]   – ohne "schreiben" nur Probelauf.
# Scheitert etwas vor dem Schreiben, ist nichts verändert. Danach rettet USB-DFU (U-Boot bleibt unberührt).
case "$0" in
	/tmp/*) ;;
	*) cp "$0" /tmp/netz-schreiben.sh && cd / && exec sh /tmp/netz-schreiben.sh "$@"; exit 1;;
esac
MODUS=${1:-probe}
IMG=/root/update/rootfs2.img
MTD=/dev/mtd8
MAX=18874368
fehler() { echo "ABBRUCH: $*"; exit 1; }
UM=$(cat /proc/driver/dw_keypad/user_mode)
[ "$UM" = 1 ] || [ "$UM" = 8 ] || fehler "nur im Notfallmodus (user_mode ist $UM)"
pidof yd3app >/dev/null && fehler "yd3app läuft"
grep -q '^mtd8:.*"rootfs2"' /proc/mtd || fehler "mtd8 ist nicht rootfs2"
grep -q 'root=/dev/romblock7 ' /proc/cmdline || fehler "Radio läuft nicht von Satz A"
[ -f $IMG ] && [ -f /root/update/rootfs2.md5 ] || fehler "kein Image, zuerst netz-holen.sh"
SOLL=$(cat /root/update/rootfs2.md5)
IST=$(md5sum $IMG | cut -d' ' -f1)
[ -n "$SOLL" ] && [ "$IST" = "$SOLL" ] || fehler "Prüfsumme falsch: $IST"
GR=$(wc -c < $IMG)
[ "$GR" -gt 1000000 ] && [ "$GR" -le $MAX ] && [ $((GR % 2048)) = 0 ] || fehler "Größe $GR unplausibel"
[ "$(head -c 4 $IMG)" = hsqs ] || fehler "keine squashfs-Kennung"
SEITEN=$((GR / 2048))
echo "ok: $GR Bytes, MD5 $IST"

echo "== Aushängen"
cd /
[ -f /var/run/udhcpc-eth0.pid ] && kill "$(cat /var/run/udhcpc-eth0.pid)" 2>/dev/null
sync
for P in /proc/[0-9]*; do
	N=${P#/proc/}
	[ "$N" = $$ ] && continue
	EXE=$(readlink $P/exe 2>/dev/null)
	CWD=$(readlink $P/cwd 2>/dev/null)
	case "$EXE" in /yd3*) fehler "Prozess $N läuft aus /yd3 ($EXE)";; esac
	case "$CWD" in
	/yd3*) case "$EXE" in /usr/sbin/telnetd|/bin/busybox|/bin/sh) ;; *) fehler "Prozess $N ($EXE) belegt $CWD";; esac;;
	esac
done
umount /yd3/data || fehler "/yd3/data lässt sich nicht aushängen"
if umount /yd3 2>/dev/null; then
	echo "ok: /yd3 ausgehängt"
else
	umount -l /yd3 || { mount -t ubifs ubi1:userdata /yd3/data; fehler "/yd3 lässt sich nicht aushängen"; }
	echo "ok: /yd3 verzögert ausgehängt"
fi
if [ "$MODUS" != schreiben ]; then
	mount -t squashfs /dev/romblock8 /yd3 && mount -t ubifs ubi1:userdata /yd3/data
	echo "PROBELAUF FERTIG – nichts geschrieben"
	exit 0
fi

echo "== Schreiben (ab hier nicht unterbrechen)"
for VERSUCH in 1 2; do
	flash_eraseall -q $MTD && nandwrite -p -q $MTD $IMG
	NEU=$(dd if=$MTD bs=2048 count=$SEITEN 2>/dev/null | md5sum | cut -d' ' -f1)
	if [ "$NEU" = "$SOLL" ]; then
		echo "FERTIG: mtd8 = $NEU (Versuch $VERSUCH). Stecker ziehen und ohne Taste einstecken."
		exit 0
	fi
	echo "Rücklesen falsch ($NEU), Versuch $VERSUCH"
done
echo "FEHLER: Schreiben nicht bestätigt. NICHT neu starten (Rettung: USB-DFU)."
exit 2
