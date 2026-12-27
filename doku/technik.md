# Technik

## Das Gerät

| | |
|---|---|
| Prozessor | ARM926EJ-S (ARMv5TEJ) ohne Gleitkommaeinheit |
| Arbeitsspeicher | 28 MB, im Betrieb rund 1 bis 2 MB frei |
| System | Linux 2.6.28.9, BusyBox 1.14.1, glibc 2.3.6 |
| Bedienprogramm | `yd3app` (Qt 4.5), gehört Sagemcom, zwei Befehle sind für den LAN-Betrieb geändert |
| Anzeige | 128 × 64 Punkte, einfarbig, `/dev/fb0` |
| Tuner | TEA599x am I²C-Bus |
| Netzteil | 5 V, 2 A, Pluspol innen |

Es gibt zwei Sätze Firmware. Diese Anleitung setzt voraus, dass Satz A läuft (`root=/dev/romblock7`). Das war bei beiden untersuchten Geräten so. Das Update über die Webseite prüft das und bricht sonst ab.

| Bereich | DFU | Inhalt |
|---|---|---|
| uboot, ubootenv, Wificab, bootrecord | alt 1 bis 4 | Bootloader und Kalibrierung, **nie beschreiben** |
| kernel, kernel2 | alt 5, 6 | Kernel für Satz A und B |
| root | alt 7 | Einstellungen (`/root`, beschreibbar) |
| rootfs | alt 8 | Grundsystem |
| **rootfs2** | **alt 9** | **`/yd3`, nur dieser Bereich wird ersetzt** |

## Was die Firmware ändert

Grundlage ist das unveränderte `rootfs2` von Sagemcom.

- `runmmi.sh` startet zusätzlich die neuen Dienste.
- `/yd3/zusatz/` enthält die neuen Programme und Skripte.
- `yd3app` lässt Internetradio nun auch über LAN zu (zwei geänderte Befehle, siehe [LAN oder WLAN](#lan-oder-wlan)).
- `/yd3/bin/udhcpc` ist eine kleine Hülle, die dem Router den Namen des Radios mitteilt.
- Das Werks-Testprogramm und seine Test-MP3s sind entfernt. An ihrer Stelle steht der Notfallmodus.

Eigene Daten liegen in `/root/zusatz/` und überstehen ein Update.

## radiod

`quellen/radiod/` ist ein kleiner Webserver in C, statisch gegen musl gebaut. Er liefert die Weboberfläche aus und steuert das Radio über sysfs, die Tastatureingabe und den ALSA-Mixer. `yd3app` läuft weiter und bekommt alles mit.

| Datei | Aufgabe |
|---|---|
| `radiod.c` | Webserver und Hauptschleife |
| `geraet.h` | Lautstärke, Ein/Aus, Suchlauf, Zeitplan, Protokoll |
| `rds.h`, `gruppen.h` | RDS-Rohdaten lesen und auswerten |
| `tmc.h`, `durchsage.h` | Verkehrsmeldungen und Verkehrsdurchsagen |
| `internet.h`, `aac.h` | Internetradio. `radiod` spielt für `yd3app` den Senderdienst und reicht den Ton durch. |
| `titel.h`, `lauf.h`, `lieder.h` | Titel in der Anzeige, Laufschrift, Titelliste |
| `wlan.h`, `netz.h` | WLAN, Wechsel zwischen LAN und WLAN |
| `name.h`, `firmware.h` | Name im Netz und Startbild, Firmware-Update |
| `ukw.h` | sauberer UKW-Ton bei kleiner Lautstärke |
| `seite.html` | die komplette Weboberfläche in einer Datei |

Beispiel für die Schnittstelle. Änderungen brauchen die Kopfzeile `X-Radio: 1`, damit fremde Webseiten das Radio nicht fernsteuern können:

```sh
curl http://radio.local/api/status
curl -X POST -H "X-Radio: 1" "http://radio.local/api/kanal?k=137"   # 87,5 MHz + 137 × 0,1 = 101,2 MHz
```

### Fallen für alle, die weiterbauen

- **`/dev/radio0` nicht öffnen**, solange `yd3app` läuft. Schon eine einfache Abfrage bringt den Tuner aus dem Tritt, `VIDIOC_QUERYCAP` führt zu einem Kernel-Fehler.
- **Nicht mit `write()` nach `/dev/fb0` schreiben**, während `yd3app` läuft. Das kann den Kernel abstürzen lassen. `radiod` benutzt `mmap`.
- **sysfs-Datei `mode` nicht beschreiben**, das schaltet den Tuner aus.
- **Squashfs muss Version 3.0 sein.** Neuere Formate liest der Kernel nicht.
- **Programme mit `-no-pie` bauen** und mit dem Arbeitsspeicher geizen.

## Der Hänger im Tunertreiber

Nach Stunden im Betrieb konnte das Radio einfrieren: Anzeige stehen geblieben, Tasten tot, nur Netzstecker half.

Die Ursache liegt in der Funktion `dw_i2c_xfer` des Originalkernels. Vor jeder Übertragung wartet sie ohne Zeitlimit, bis der I²C-Bus frei ist. Der Weckruf kommt aber schon, während das Stoppsignal der vorigen Übertragung noch läuft. Trifft die nächste Übertragung genau diesen Moment, schläft sie für immer und hält dabei die Sperre des Busses. Danach steht alles, was den Tuner braucht.

`tunerfix` ändert beim Start drei Befehle **nur im Arbeitsspeicher**. Statt endlos zu schlafen, sieht der Treiber nun alle 10 ms nach. Passt der Kernel nicht genau zum bekannten Stand, ändert das Programm nichts.

| Test unter Dauerlast | Ergebnis |
|---|---|
| Originaltreiber | Hänger nach etwa 2,5 Minuten |
| mit `tunerfix` | 45 Minuten und 8,5 Millionen Interrupts ohne Hänger |

Zusätzlich wacht `tunerfix` im Hintergrund. Stehen Webserver und Tuner eine Minute lang still, startet das Radio neu und notiert die Ursache in `/root/zusatz/haenger.log`.

## Sauberer UKW-Ton bei kleiner Lautstärke

Bei UKW regelt das Originalsystem die Lautstärke nicht im Tonchip, sondern im Tuner (Tabelle `fm_vol_tab` im Treiber). Klein gestellt liefert der Tuner ein unsauberes Signal, hörbar als leises Wummern neben der Musik. Gemessen am Klinkenausgang, Störung zwischen 15,5 und 18,5 kHz:

| Lautstärke | Störung unter der Musik |
|---|---|
| 1 | 19 dB |
| 2 | 23 dB |
| 4 | 36 dB |
| 10 | 47 dB |
| 14 | 53 dB |

`radiod` (`ukw.h`) setzt deshalb die Stufen 1 bis 13 der Tabelle im Arbeitsspeicher auf den Wert der Stufe 14 und dämpft um genau den fehlenden Betrag im Tonchip (`Line PGA Bypass` und `HP PGA Bypass`). Änderungen der Lautstärke meldet ALSA sofort. Geändert wird nur bei passendem Kernel und passender Tabelle. Ohne `radiod` bleibt alles wie im Original.

Den neuen Wert bekommt der Tuner erst mit der nächsten Raste am Regler, und nach dem Hochfahren nimmt `yd3app` eine Weile keine Eingaben an. `radiod` dreht deshalb zuerst eine Raste zurück, wartet, bis sie ankommt, und stellt erst dann um. Das passiert etwa 45 Sekunden nach dem Einschalten.

## LAN oder WLAN

`yd3app` kennt einen Kabelmodus (`netselect = 1` in `dspg.conf`), in dem WLAN ganz aus bleibt. Es liest ihn nur beim Start. Der Ablauf:

1. `netz-modus.sh` fragt vor dem Start von `yd3app` mit `radiod -L` den Netzwerkchip, ob ein Kabel steckt, und setzt den Modus.
2. Im Kabelmodus holt `netz-kabel.sh` die Adresse per DHCP. Antwortet kein Router, gilt die feste Adresse `192.168.250.1`.
3. Wird das Kabel später ein- oder ausgesteckt, startet `radiod` (`netz.h`) das Radio neu, höchstens dreimal hintereinander.

Zwei Dinge standen im Weg:

- **Internetradio war im Kabelmodus gesperrt** („Netzwerk nicht verfügbar“). `patch_yd3app.py` ändert dafür zwei Befehle ab `0xe3f50` und bricht ab, wenn die Datei nicht genau passt.
- **`/sys/class/net/eth0/carrier` ist nach dem Einschalten unbrauchbar:** Dort steht erst einmal 1, auch ohne Kabel. Verlässlich ist nur das Statusregister des Netzwerkchips (`SIOCGMIIREG`).
