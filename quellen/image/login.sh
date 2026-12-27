#!/bin/sh
# Anmeldung für Telnet. Gibt es die Datei /root/zusatz/passwort (MD5-Wert, gesetzt über die Webseite), wird danach gefragt.
# Ohne diese Datei sind Telnet und Webseite offen, dafür steht OFFEN=1 (radiod liest es hier).
# Passwort vergessen: der Notfallmodus löscht die Datei (beim Einstecken VOL. und Ein/Aus gedrückt halten).
OFFEN=1
P=/root/zusatz/passwort
if [ -e $P ]; then
	SOLL=$(cat $P)
	n=0
	stty -echo 2>/dev/null # vor der Aufforderung, sonst erscheint schnell Getipptes
	while :; do
		printf 'Passwort: '
		IFS= read -r pw || exit 1
		echo
		IST=$(printf '%s' "$pw" | md5sum)
		[ "${IST%% *}" = "$SOLL" ] && break
		n=$((n + 1))
		sleep 2
		[ $n -ge 3 ] && exit 1
	done
	stty echo 2>/dev/null
	unset pw IST SOLL
fi
cd /
exec /bin/sh
