#!/bin/sh
# Kabel oder WLAN? Läuft beim Hochfahren vor yd3app (seit Firmware 1.6).
# Steckt ein Netzwerkkabel, bekommt yd3app seinen Kabelmodus (netselect = 1), dann bleibt WLAN ganz aus. Sonst gilt WLAN.
# yd3app liest das nur beim Start, deshalb löst radiod beim Umstecken einen Neustart aus (siehe netz.h).
# Ergebnis in /tmp/netzmodus: "kabel" oder "wlan", und zwar so, wie es wirklich in der Datei steht.
D=${DSPG:-/yd3/data/Settings/dspg.conf}; M=${MARKE:-/tmp/netzmodus}
lesen() { awk '/^\[/{s=($0=="[setting]")} s&&/^netselect *=/{sub(/^[^=]*= */,"");v=$0} END{print v+0}' "$D" 2>/dev/null; }
rest() { awk '/^\[/{s=($0=="[setting]")} !(s&&/^netselect *=/)' "$1"; }
# radiod -L fragt den Netzwerkchip selbst und wartet bis zu 5 s auf eine Verbindung. /sys/class/net/eth0/carrier taugt hier nicht:
# Dort steht nach dem Einschalten erst einmal 1, auch ohne Kabel (Fehler in 1.6)
w=0; ${KABEL:-/yd3/zusatz/radiod -L} && w=1
if [ -s "$D" ] && [ "$(lesen)" != $w ]; then
	N=$D.neu
	if [ $w = 0 ]; then rest "$D" >"$N"
	elif grep -q '^\[setting\]$' "$D"; then rest "$D" | awk '{print} $0=="[setting]"&&!f{print "netselect = 1";f=1}' >"$N"
	else { cat "$D"; printf '\n[setting]\nnetselect = 1\n'; } >"$N"
	fi
	# nur übernehmen, wenn sonst nichts verloren ging
	a=$(rest "$D" | wc -l); b=$(rest "$N" | wc -l)
	if [ -s "$N" ] && [ "$b" -ge "$a" ]; then chmod 644 "$N"; sync; mv "$N" "$D"; sync; else rm -f "$N"; fi
fi
if [ "$(lesen)" = 1 ]; then echo kabel >"$M"; else echo wlan >"$M"; fi
