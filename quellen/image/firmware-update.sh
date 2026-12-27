#!/bin/sh
# Schreibt eine über die Webseite geladene Firmware nach rootfs2 (/yd3, mtd8). Seit 1.0.
# runmmi.sh startet dieses Skript beim Hochfahren aus /tmp, bevor yd3app läuft, wenn /root/update/auftrag da ist.
# Scheitert etwas vor dem Löschen, startet das Radio ganz normal mit der alten Fassung.
# Danach gibt es kein Zurück mehr außer USB-DFU (der Bootloader bleibt unberührt).
# Inhalt von auftrag: "schreiben" = wirklich, alles andere = Probelauf ohne Schreiben.
# FWU_TEST: anderer Wurzelordner für die Tests auf dem Baurechner.
PATH=${FWU_PATH:-/bin:/sbin:/usr/bin:/usr/sbin}
export PATH
unset LD_LIBRARY_PATH
W=$FWU_TEST
Z=$W/root/update
IMG=$Z/rootfs2.img
MTD=$W/dev/mtd8
MAX=18874368
LOG=$W/tmp/firmware-update.log
bild() { [ -f $W/tmp/fwu-$1.raw ] && cat $W/tmp/fwu-$1.raw >$W/dev/fb0; }
merke() { echo "$*" >>$LOG; }
ergebnis() { echo "$*" >$Z/ergebnis; cat $LOG >>$Z/ergebnis; sync; }
normal() { # Radio wie gewohnt starten; FWU verhindert, dass runmmi.sh noch einmal hierher springt
	cd $W/yd3 && FWU=1 exec sh ./runmmi.sh
}
abbruch() {
	merke "ABBRUCH: $*"
	ergebnis "Nicht eingespielt: $*"
	normal
}
: >$LOG
cd /
MODUS=$(cat $Z/auftrag)
# Auftrag zuerst entfernen: stürzt später etwas ab, startet das Radio beim nächsten Mal normal
rm -f $Z/auftrag
sync
[ -f $Z/auftrag ] && normal
bild laeuft
FASSUNG=$(cat $Z/fassung.neu 2>/dev/null)
merke "Fassung $FASSUNG, Auftrag $MODUS"
pidof yd3app >/dev/null && abbruch "yd3app läuft schon"
grep -q '^mtd8:.*"rootfs2"' $W/proc/mtd || abbruch "mtd8 ist nicht rootfs2"
grep -q 'root=/dev/romblock7 ' $W/proc/cmdline || abbruch "Radio läuft nicht von Satz A"
[ -f $IMG ] && [ -f $Z/rootfs2.md5 ] || abbruch "keine Firmware da"
GR=$(wc -c <$IMG)
[ "$GR" -gt ${FWU_MIN:-1000000} ] && [ "$GR" -le $MAX ] && [ $((GR % 2048)) = 0 ] || abbruch "Größe $GR unplausibel"
[ "$(head -c 4 $IMG)" = hsqs ] || abbruch "keine squashfs-Kennung"
SOLL=$(cat $Z/rootfs2.md5)
IST=$(md5sum <$IMG | cut -d' ' -f1)
[ -n "$SOLL" ] && [ "$IST" = "$SOLL" ] || abbruch "Prüfsumme falsch"
merke "geprüft: $GR Bytes, $IST"

# /yd3 freigeben. Die Einstellungen (/yd3/data) liegen in einem anderen Bereich, dort genügt notfalls sync.
sync
umount $W/yd3/data || merke "/yd3/data bleibt eingehängt"
if umount $W/yd3 2>/dev/null; then merke "/yd3 ausgehängt"
elif umount -l $W/yd3; then merke "/yd3 verzögert ausgehängt"
else
	mount -t ubifs ubi1:userdata $W/yd3/data 2>/dev/null
	abbruch "/yd3 lässt sich nicht aushängen"
fi

if [ "$MODUS" != schreiben ]; then
	merke "Rücklesen: $(nanddump -o -b $MTD 2>/dev/null | head -c $GR | md5sum | cut -d' ' -f1)"
	mount -t squashfs /dev/romblock8 $W/yd3
	mount -t ubifs ubi1:userdata $W/yd3/data 2>/dev/null
	ergebnis "Probelauf in Ordnung, nichts geschrieben"
	normal
fi

# nanddump -b und nandwrite überspringen defekte Blöcke auf dieselbe Weise
for V in 1 2 3; do
	flash_eraseall -q $MTD >>$LOG 2>&1
	nandwrite -p -q $MTD $IMG >>$LOG 2>&1
	NEU=$(nanddump -o -b $MTD 2>/dev/null | head -c $GR | md5sum | cut -d' ' -f1)
	merke "Versuch $V: $NEU"
	if [ "$NEU" = "$SOLL" ]; then
		rm -f $IMG $Z/rootfs2.md5 $Z/fassung.neu
		ergebnis "Firmware $FASSUNG eingespielt"
		bild fertig
		reboot
		exit 0
	fi
done
# Nicht neu starten: vielleicht ist noch etwas zu retten, solange das Radio Strom hat
ergebnis "Schreiben fehlgeschlagen, bitte per USB einspielen"
bild fehler
exit 2
