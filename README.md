# AudioCenter 2: eigene Firmware für das WLAN-Radio von 1&1

![Das 1&1 AudioCenter 2 von vorn](bilder/audiocenter2.jpg)

Das **1&1 AudioCenter 2** (baugleich mit dem **Sagemcom RM50**) ist ein WLAN- und UKW-Radio, dessen letzte offizielle Firmware von 2012 stammt. Dieses Projekt gibt ihm eine Weboberfläche fürs Handy, eigene Internetsender, Verkehrsmeldungen und behebt einen Fehler, der das Radio einfrieren ließ.

Das Radio bleibt dabei ein Radio: Tasten, Drehrad und Anzeige funktionieren wie vorher, alles Neue kommt dazu.

> **Vor dem Einspielen lesen:** Du veränderst dein Gerät auf eigene Gefahr. Die Originalfassung des Bereichs, der überschrieben wird, lässt sich vorher **nicht** vom Radio sichern. Zurück geht es nur auf die offizielle Firmware V0.45 von Sagemcom. Mehr dazu in der [Anleitung zum Einspielen](doku/einspielen.md).

## So sieht es aus

Beim Einschalten begrüßt dich das Startbild der Firmware:

<img src="bilder/start.png" alt="Startbild der Firmware" width="384">

Bedient wird das Radio am Gerät oder im Browser:

| UKW | Internetradio | Verkehrsmeldungen | Antenne ausrichten |
|:---:|:---:|:---:|:---:|
| ![Reiter Radio mit Sender, Lautstärke und Favoriten](bilder/radio.png) | ![Internetradio mit Sender und laufendem Titel](bilder/internet.png) | ![Liste mit Verkehrsmeldungen](bilder/verkehr.png) | ![Reiter Antenne mit Empfangsqualität](bilder/antenne.png) |

Der Reiter „Mehr“ enthält alle Einstellungen:

| Timer und Zeitplan | Alle Bereiche | Anzeige und Klang | Eigenes Startbild |
|:---:|:---:|:---:|:---:|
| ![Einschlaf-Timer und Zeitplan](bilder/mehr.png) | ![Liste der Bereiche im Reiter Mehr](bilder/mehr-liste.png) | ![Helligkeit, Uhr, Lautstärke, Bass und Höhen](bilder/mehr-klang.png) | ![Startbild mit eigenem Text gestalten](bilder/startbild.png) |

| Fernbedienung belegen | Tasten am Gerät | Name und WLAN | Siri und Kurzbefehle |
|:---:|:---:|:---:|:---:|
| ![Sechs Tasten der Fernbedienung frei belegen](bilder/mehr-fernbedienung.png) | ![Anzeige des Radios und seine Tasten im Browser](bilder/mehr-tasten.png) | ![Name im Netz und WLAN wechseln](bilder/mehr-wlan.png) | ![Adressen für Kurzbefehle](bilder/mehr-siri.png) |

## Alle Funktionen

**Radio hören**
- UKW und Internetradio im Browser bedienen: Sender, Frequenz, Lautstärke, Stumm, Ein/Aus (Einschalten am Gerät oder per Zeitplan)
- Bis zu 20 UKW-Favoriten: sortieren, umbenennen, als CSV-Datei sichern und einlesen
- Suchlauf mit Sendernamen, auf Wunsch nur starke Sender
- „Zuletzt gehört“ und „Welches Lied war das?“: Liste der letzten 200 Titel mit Suche, YouTube-Link und CSV-Export

**Internetradio**
- Bis zu 10 eigene Sender, auch am Radio selbst wählbar
- Sendersuche über das Verzeichnis radio-browser.info
- MP3 in Stereo, AAC in Mono, auch HTTPS-Adressen
- Sender und laufender Titel in der Anzeige des Radios

**UKW und RDS**
- Sendername und Radiotext mit Umlauten, lange Titel als Laufschrift
- Empfangsqualität live mit Verlauf, um die Antenne auszurichten
- Andere Frequenzen desselben Senders anzeigen und antippen
- Sauberer Ton auch bei kleiner Lautstärke

**Verkehr**
- Verkehrsmeldungen (TMC) mit Straße, Ort und Richtung, ganz ohne Internet und mit Suche
- Bei Verkehrsdurchsagen auf Wunsch lauter stellen und danach wieder zurück, auch bei stummem Radio

**Timer und Zeitplan**
- Einschlaf-Timer mit 15, 30, 60 oder 90 Minuten
- Zeitplan zum Ein- und Ausschalten nach Wochentagen

**Anzeige und Klang**
- Displayhelligkeit, Uhr mit 12 oder 24 Stunden
- Höchste Lautstärke und Lautstärke beim Einschalten festlegen
- Bass und Höhen für Internetradio
- Eigenes Startbild aus einem Foto oder Logo, auch mit Text

**Fernbedienung und Tasten**
- Infrarot-Fernbedienung mit sechs frei belegbaren Tasten: Sender blättern, UKW oder Internetradio, bestimmter Sender, Einschlaf-Timer
- Anzeige des Radios live im Browser, dazu Drehrad und Tasten zum Antippen
- Tastensperre für das Gerät und auf Wunsch auch für die Fernbedienung

**Netz**
- WLAN im Browser wechseln. Klappt die neue Verbindung nicht, kommen nach rund 4 Minuten die alten Einstellungen zurück.
- LAN statt WLAN: Netzwerkkabel einstecken genügt, WLAN ist dann aus. Beim Ein- und Ausstecken startet das Radio neu und ist nach etwa einer Minute wieder da (nur mit dem Kernel von 1&1).
- Eigener Name im Netz, erreichbar als `http://NAME.local`
- Datensperre für den iPhone-Hotspot: Das Radio holt sich nur die Uhrzeit und verbraucht danach kein Datenvolumen
- Auf Wunsch ein Passwort für Webseite und Telnet
- Steuerung per Kurzbefehl, also auch mit Siri, oder über die [HTTP-Schnittstelle](doku/technik.md#radiod)

**Wartung**
- Firmware-Updates über die Webseite, ohne USB-Kabel
- Einstellungen exportieren, importieren und zurücksetzen
- Systemwerte und Protokoll im Browser ansehen
- Notfallmodus mit Telnet über LAN, falls sonst nichts mehr geht

**Behobener Fehler:** Im Original-Kernel kann der Treiber für den Tuner endlos auf den Bus warten. Dann frieren Anzeige und Tasten ein, bis man den Stecker zieht. Die Firmware behebt das bei jedem Start im Arbeitsspeicher und startet das Radio im Notfall selbst neu. Einzelheiten stehen unter [Technik](doku/technik.md#der-hänger-im-tunertreiber).

## Welche Geräte

| Gerät | Stand |
|---|---|
| 1&1 AudioCenter 2, Firmware `AC2-YD3-V0.47-P` | getestet, im täglichen Einsatz |
| Sagemcom RM50 | baugleich, aber **nicht getestet** |

## Loslegen

1. **Firmware herunterladen:** `AudioCenter-Firmware-2.1.img3` unter [Releases](../../releases/latest).
2. **[Firmware einspielen](doku/einspielen.md):** beim ersten Mal per USB-Kabel, später über die Webseite.
3. `http://radio.local` im Browser öffnen und auf den Home-Bildschirm legen.

Du möchtest etwas ändern? Alle Quellen der neuen Teile liegen hier, dazu gibt es eine [Bauanleitung](doku/bauen.md). Was sich von Fassung zu Fassung geändert hat, steht im [Changelog](CHANGELOG.md).

## Sicherheit

**Ab Werk haben Webseite und Telnet kein Passwort.** Wer im selben Netz ist, kann dann das Radio bedienen und kommt über Telnet als `root` auf das Gerät. Dort liegt auch das WLAN-Passwort.

- **Passwort setzen:** auf der Webseite unter „Mehr“ → „Passwort“. Es gilt sofort für die Webseite (Benutzer `admin`) und für Telnet.
- **Passwort vergessen:** Halte beim Einstecken „VOL.“ und „Ein/Aus“ gedrückt. Das löscht nur das Passwort. Danach den Stecker ziehen und normal starten.
- Das Passwort geht unverschlüsselt durchs Netz. Betreibe das Radio deshalb auch mit Passwort nur im eigenen Heimnetz und richte **niemals eine Portfreigabe** ins Internet ein.

## Lizenz und Dank

Der eigene Code steht unter der [GNU GPL, Version 2 oder später](LICENSE). Verwendete Bestandteile und ihre Lizenzen listet [LIZENZEN.md](LIZENZEN.md) auf.

Dies ist ein privates Bastelprojekt. Es steht in keiner Verbindung zu 1&1, Sagemcom, Wistron oder Nero. Alle Marken gehören ihren Inhabern.
