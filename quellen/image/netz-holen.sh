#!/bin/sh
# Netz-Update Schritt 1 (Normalbetrieb): Image in den Flash-Bereich /root/update laden und prüfen.
# Schreibt NICHTS in die Firmware. Schritt 2 = netz-schreiben.sh im Notfallmodus.
# Aufruf: netz-holen.sh URL MD5
Z=/root/update
T=$Z/rootfs2.teil
MAX=18874368
fehler() { rm -f $T; echo "ABBRUCH: $*"; exit 1; }
[ $# = 2 ] || fehler "Aufruf: netz-holen.sh URL MD5"
mkdir -p $Z
rm -f $T $Z/rootfs2.img $Z/rootfs2.md5
FREI=$(df -k /root | tail -n 1 | sed 's/.* \([0-9][0-9]*\)  *[0-9]*% .*/\1/')
[ "$FREI" -ge 20000 ] || fehler "nur $FREI KB frei in /root"
wget -q -O $T "$1" || fehler "Download fehlgeschlagen"
sync
IST=$(md5sum $T | cut -d' ' -f1)
[ "$IST" = "$2" ] || fehler "Prüfsumme falsch: $IST"
GR=$(wc -c < $T)
[ "$GR" -gt 1000000 ] && [ "$GR" -le $MAX ] || fehler "Größe $GR unplausibel"
[ $((GR % 2048)) = 0 ] || fehler "Größe $GR nicht durch 2048 teilbar"
[ "$(head -c 4 $T)" = hsqs ] || fehler "keine squashfs-Kennung"
mv $T $Z/rootfs2.img && echo "$2" > $Z/rootfs2.md5 || fehler "Ablegen fehlgeschlagen"
sync
echo "ok: $GR Bytes geprüft. Weiter im Notfallmodus: sh /yd3/zusatz/netz-schreiben.sh"
