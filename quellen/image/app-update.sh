#!/bin/sh
# Lädt eine neue radiod-Fassung nach /root/zusatz (kein Flashen, Erweiterung 6).
# Aufruf: app-update.sh URL MD5    |    app-update.sh zurueck   (wieder die eingebaute Fassung)
Z=/root/zusatz
N=$Z/radiod.neu
fehler() { rm -f $N; echo "ABBRUCH: $*"; exit 1; }
if [ "$1" = zurueck ]; then
	rm -f $Z/radiod
	sync
	killall radiod
	echo "ok: eingebaute Fassung startet in wenigen Sekunden"
	exit 0
fi
[ $# = 2 ] || fehler "Aufruf: app-update.sh URL MD5"
mkdir -p $Z
wget -q -O $N "$1" || fehler "Download fehlgeschlagen"
IST=$(md5sum $N | cut -d' ' -f1)
[ "$IST" = "$2" ] || fehler "Prüfsumme falsch: $IST"
chmod 755 $N
# Probelauf auf Port 8081 (-n: ohne Uhr und Route). Es muss der Status kommen (oder 401, falls mit Passwort).
$N -p 8081 -n >/dev/null 2>&1 &
PID=$!
sleep 3
A=$(wget -O - http://127.0.0.1:8081/api/status 2>&1)
kill $PID 2>/dev/null
wait $PID 2>/dev/null
case "$A" in *'"version":"radiod'*|*401*) ;; *) fehler "Probelauf ohne richtige Antwort: $A";; esac
mv $N $Z/radiod || fehler "Umbenennen fehlgeschlagen"
sync
killall radiod
echo "ok: neue Fassung startet in wenigen Sekunden"
