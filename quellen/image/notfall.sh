#!/bin/sh
# Notfallmodus: ersetzt /yd3/bin/ats UND /yd3/rundtm.sh.
# /etc/init.d/S99yd3.sh startet es bei user_mode 1 (Werks-Kontakt gpiob_20) oder
# user_mode 8 = beim Einstecken VOL. + Ein/Aus gedrückt halten.
# Startet KEIN Bedienprogramm und keine Zusätze – nur Telnet und LAN.
# cd /: Dienste sollen /yd3 nicht als Arbeitsverzeichnis belegen (Netz-Update hängt /yd3 aus).
cd /
# Wer am Gerät steht, darf ein vergessenes Passwort loswerden (Telnet und Webseite)
rm -f /root/zusatz/passwort /root/zusatz/passwort.neu
sync
/usr/sbin/telnetd -l /yd3/zusatz/login.sh
ifconfig eth0 up
ifconfig eth0:9 192.168.250.1 netmask 255.255.255.0 up
udhcpc -i eth0 -s /yd3/zusatz/eth0.script -p /var/run/udhcpc-eth0.pid -H radio -b
echo 2 > /sys/bus/spi/devices/spi0.0/panel/backlight_level 2>/dev/null
exit 0
