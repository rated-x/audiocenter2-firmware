"""Erweiterung 2.1: Tunertreiber, Firmware-Update beim Hochfahren, Telnet, DHCP eth0 mit Namen, Notadresse, radiod auf Port 80."""
import sys

p = sys.argv[1]
s = open(p, newline="", encoding="utf-8").read()
anchor = "export LANG=UTF-8\n"
assert s.count(anchor) == 1, "Anker nicht eindeutig"
assert "--- Erweiterung" not in s, "schon gepatcht"
add = (
    "\n# --- Erweiterung 2.1 (2026-12-27): Tunertreiber, Firmware-Update, Telnet, DHCP eth0, Notadresse, radiod ---\n"
    "ifconfig eth0 up # ganz früh: später fehlt zusammenhängender Speicher (DMA-Fehler -12)\n"
    "# Liegt eine geprüfte Firmware bereit? Dann schreiben, bevor yd3app läuft (siehe firmware-update.sh)\n"
    "if [ -z \"$FWU\" ] && [ -f /root/update/auftrag ]; then\n"
    "\tcp /yd3/zusatz/fwu-*.raw /tmp/\n"
    "\tcp /yd3/zusatz/firmware-update.sh /tmp/fwu.sh && cd / && exec /bin/sh /tmp/fwu.sh\n"
    "\trm -f /root/update/auftrag\n"
    "fi\n"
    "# Hänger im I2C-Treiber beheben, nur im Arbeitsspeicher und vor yd3app (siehe tunerfix.c). Blieb der letzte Start dabei stehen,\n"
    "# liegt der Merker noch da: dann einmal ohne\n"
    "M=/root/zusatz/tunerfix-versuch\n"
    "if [ -f $M ]; then\n"
    "\trm -f $M; echo 'ausgelassen, der letzte Start wurde abgebrochen' >/tmp/tunerfix\n"
    "else\n"
    "\tmkdir -p /root/zusatz; : >$M; sync\n"
    "\t/yd3/zusatz/tunerfix patch >/tmp/tunerfix 2>&1\n"
    "\t( sleep 45; rm -f $M; sync ) >/dev/null 2>&1 &\n"
    "fi\n"
    "( sleep 60; exec /yd3/zusatz/tunerfix wache ) >/dev/null 2>&1 &\n"
    "# Startbild (128x64, 1 Bit, 1024 Bytes); eigenes Bild ohne Flashen: /root/zusatz/start.raw\n"
    "for B in /root/zusatz/start.raw /yd3/zusatz/start.raw; do\n"
    "\t[ \"$(wc -c 2>/dev/null <$B)\" -eq 1024 ] 2>/dev/null && cat $B >/dev/fb0 && break\n"
    "done\n"
    "if ! pidof telnetd >/dev/null 2>&1; then\n"
    "\t/usr/sbin/telnetd -l /yd3/zusatz/login.sh\n"
    "fi\n"
    "# Kabel gesteckt = WLAN aus (siehe netz-modus.sh)\n"
    "/bin/sh /yd3/zusatz/netz-modus.sh\n"
    "[ \"$(cat /tmp/netzmodus)\" = kabel ] && ( sleep 12; exec /bin/sh /yd3/zusatz/netz-kabel.sh ) >/dev/null 2>&1 &\n"
    "( sleep 20; exec /yd3/zusatz/start-radiod.sh ) >/dev/null 2>&1 &\n"
    "# --- Ende Erweiterung ---\n"
)
s = s.replace(anchor, anchor + add)
open(p, "w", newline="", encoding="utf-8").write(s)
print("runmmi.sh gepatcht")
