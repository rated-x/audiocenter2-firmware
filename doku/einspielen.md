# Firmware einspielen

Die Datei `AudioCenter-Firmware-2.1.img3` findest du unter [Releases](../../../releases/latest). Vergleiche nach dem Herunterladen die Prüfsumme (SHA-256):

```sh
sha256sum AudioCenter-Firmware-2.1.img3     # Linux
certutil -hashfile AudioCenter-Firmware-2.1.img3 SHA256     # Windows
```

## Vorher wissen

- **Es gibt kein Zurück zur 1&1-Fassung.** Der überschriebene Bereich `rootfs2` lässt sich per USB nicht auslesen, das Radio bricht dabei ab. Als Rückweg dient die unveränderte Datei `rootfs2…img3` von Sagemcom, die du auf demselben Weg einspielst. Damit läuft das Radio normal, auch das 1&1-Logo beim Einschalten bleibt.
- **Einstellungen, Favoriten und WLAN bleiben erhalten.**
- **Vor dem Rückweg** auf eine ältere Fassung oder die Datei von Sagemcom: Zieh das Netzwerkkabel ab und warte, bis das Radio neu gestartet und im WLAN ist. Sonst bleibt WLAN danach ausgeschaltet.
- **Der USB-Weg geht immer wieder**, solange der Bootloader heil ist. Deshalb gilt:

> **Schreibe nur auf `alt 9`.**
> - `alt 1` bis `alt 4` enthalten den Bootloader, seine Einstellungen, die WLAN-Kalibrierung und die Startinformation. Ein Fehler dort kann das Radio dauerhaft unbrauchbar machen.
> - Schreiben auf `alt 8` löscht zusätzlich alle Einstellungen.
> - Der Kernel von Sagemcom hat keinen Treiber für den LAN-Anschluss. Lass `alt 5` also in Ruhe.
> - `alt 7` nicht auslesen, das übersteigt den Arbeitsspeicher des Radios.

## Erstes Mal: per USB

Du brauchst ein **Mini-USB-Datenkabel** (reine Ladekabel gehen nicht), das Netzteil des Radios und [dfu-util](https://dfu-util.sourceforge.net/).

1. Zieh das Netzteil ab und verbinde Radio und Rechner per USB.
2. Halte die Taste **INFO** gedrückt und steck das Netzteil ein. In der Anzeige erscheint „Download-Modus“.
3. **Nur Windows, nur beim ersten Mal:** Stelle mit [Zadig](https://zadig.akeo.ie/) den Treiber für das neue Gerät (USB-ID `1D50:5119`) auf **WinUSB**.
4. Sieh nach, ob das Radio gefunden wird:
   ```sh
   dfu-util -l
   ```
   In der Liste muss `alt=9` den Namen `rootfs2` tragen. Wenn nicht, hör hier auf.
5. Sichere die Bereiche, die sich lesen lassen:
   ```sh
   dfu-util -d 1d50:5119 -a 1 -U uboot.bin
   dfu-util -d 1d50:5119 -a 2 -U ubootenv.bin
   dfu-util -d 1d50:5119 -a 3 -U wificab.bin
   dfu-util -d 1d50:5119 -a 4 -U bootrecord.bin
   dfu-util -d 1d50:5119 -a 5 -U kernel.bin
   dfu-util -d 1d50:5119 -a 6 -U kernel2.bin
   ```
   `wificab.bin` gehört zu genau diesem Gerät. Tausche sie nie zwischen zwei Radios.
6. Spiel die Firmware ein:
   ```sh
   dfu-util -d 1d50:5119 -a 9 -D AudioCenter-Firmware-2.1.img3
   ```
7. Zieh das Netzteil ab und steck es wieder ein. Nach dem 1&1-Logo erscheint das neue Startbild:

   ![Startbild](../bilder/start.png)

Nach rund einer Minute ist die Weboberfläche da: `http://radio.local` oder die IP-Adresse, die dein Router für `radio` anzeigt.

## Später: über die Webseite

1. „Mehr“ → „Firmware-Update“ öffnen und die neue `.img3`-Datei auswählen.
2. Das Radio lädt und prüft die Datei. Geschrieben wird noch nichts.
3. Auf „Jetzt installieren“ tippen und etwa 2 Minuten warten.

![Anzeige während des Updates](../bilder/fwu-laeuft.png)

**Zieh in dieser Zeit nicht den Stecker.** Passiert es doch, spielst du die Firmware wie beim ersten Mal per USB ein.

## Wenn etwas nicht klappt

| Problem | Lösung |
|---|---|
| `dfu-util -l` findet nichts | Anderes Kabel probieren (Datenkabel), INFO länger halten, unter Windows den Treiber prüfen |
| `radio.local` geht nicht | Die IP-Adresse aus dem Router nehmen. Manche Android-Geräte kennen `.local` nicht. |
| Das Radio startet, aber die Webseite fehlt | Eine Minute warten. Danach im Router nachsehen, ob das Radio im WLAN ist. |
| Das Radio startet beim Ein- oder Ausstecken des Netzwerkkabels neu | Das ist so gewollt. Es wechselt dabei zwischen LAN und WLAN und bekommt oft eine andere IP-Adresse, `radio.local` gilt weiter. |
| Das Radio startet nicht mehr | Download-Modus, dann Schritt 6 wiederholen oder die Originaldatei von Sagemcom einspielen |
| Passwort vergessen | Beim Einstecken „VOL.“ und „Ein/Aus“ halten. Das löscht das Passwort. Danach den Stecker ziehen und normal starten. |
| Zugriff ohne WLAN nötig | Netzwerkkabel anschließen. Der **Notfallmodus** (beim Einstecken „VOL.“ und „Ein/Aus“ halten) startet nur Telnet und LAN und löscht ein gesetztes Passwort, feste Adresse `192.168.250.1`. |
