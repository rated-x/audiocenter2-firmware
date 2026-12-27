#!/bin/sh
# Startet radiod und hält ihn am Leben.
# Vorrang hat die nachgeladene Fassung /root/zusatz/radiod (Update ohne Flashen, siehe app-update.sh).
# Endet sie dreimal hintereinander nach weniger als 60 s, wird sie stillgelegt
# und die fest eingebaute Fassung /yd3/zusatz/radiod läuft weiter.
NEU=/root/zusatz/radiod
FEST=/yd3/zusatz/radiod
n=0
# Neue Firmware: eine früher nachgeladene Fassung ist jetzt die ältere, also beiseitelegen
F=$(cat /yd3/zusatz/fassung)
if [ "$(cat /root/zusatz/firmware-fassung 2>/dev/null)" != "$F" ]; then
	[ -f $NEU ] && mv $NEU $NEU.alt
	mkdir -p /root/zusatz
	echo "$F" >/root/zusatz/firmware-fassung
	sync
fi
sek() { cut -d. -f1 /proc/uptime; }
while true; do
	P=$FEST
	[ -x $NEU ] && P=$NEU
	a=$(sek)
	$P -p 80
	if [ $P = $NEU ]; then
		if [ $(($(sek) - a)) -lt 60 ]; then n=$((n + 1)); else n=0; fi
		if [ $n -ge 3 ]; then
			mv $NEU $NEU.defekt
			sync
			n=0
		fi
	fi
	sleep 5
done
