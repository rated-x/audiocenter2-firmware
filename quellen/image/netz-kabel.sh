#!/bin/sh
# Adresse für den Netzwerkanschluss holen (Kabelmodus). Aufruf aus runmmi.sh und von radiod, wenn die Adresse verloren ging.
P=/var/run/udhcpc-eth0.pid
[ -f $P ] && kill "$(cat $P)" 2>/dev/null && sleep 1
rm -f $P
ifconfig eth0 up
exec /yd3/bin/udhcpc -i eth0 -s /yd3/zusatz/eth0.script -p $P -b
