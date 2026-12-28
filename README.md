# AudioCenter 2: eigene Firmware für das WLAN-Radio von 1&1

![Das 1&1 AudioCenter 2 von vorn](bilder/audiocenter2.jpg)

Das **1&1 AudioCenter 2** (baugleich mit dem **Sagemcom RM50**) ist ein WLAN- und UKW-Radio, dessen letzte offizielle Firmware von 2012 stammt. Dieses Projekt gibt ihm eine Weboberfläche fürs Handy, eigene Internetsender, Verkehrsmeldungen und behebt einen Fehler, der das Radio einfrieren ließ.

Das Radio bleibt dabei ein Radio: Tasten, Drehrad und Anzeige funktionieren wie vorher, alles Neue kommt dazu.

> **Vor dem Einspielen lesen:** Du veränderst dein Gerät auf eigene Gefahr. Die Originalfassung des Bereichs, der überschrieben wird, lässt sich vorher **nicht** vom Radio sichern. Zurück geht es nur auf die offizielle Firmware V0.45 von Sagemcom. Mehr dazu in der [Anleitung zum Einspielen](doku/einspielen.md).

## So sieht es aus

Beim Einschalten begrüßt dich das Startbild der Firmware:

<img src="bilder/start.png" alt="Startbild der Firmware" width="384">

Bedient wird das Radio am Gerät oder im Browser:

| UKW | Internetradio | Verkehrsmeldungen | Antenne ausrichten | Eigenes Startbild |
|:---:|:---:|:---:|:---:|:---:|
| ![Reiter Radio mit Sender, Lautstärke und Favoriten](bilder/radio.png) | ![Internetradio mit Sender und laufendem Titel](bilder/internet.png) | ![Liste mit Verkehrsmeldungen](bilder/verkehr.png) | ![Reiter Antenne mit Empfangsqualität](bilder/antenne.png) | ![Startbild mit eigenem Text gestalten](bilder/startbild.png) |

## Was die Firmware kann

**Hören**
- UKW und Internetradio im Browser bedienen: Sender, Lautstärke, Ein/Aus, Suchlauf, Favoriten
- Eigene Internetsender suchen oder eintragen, MP3 in Stereo und AAC in Mono
- Infrarot-Fernbedienung: Sender blättern, zwischen UKW und Internetradio wechseln, Einschlaftimer. Sechs Tasten sind frei belegbar.
- Einschlaftimer und Zeitplan zum Ein- und Ausschalten
- „Welches Lied war das?“: Liste der gespielten Titel, auch als CSV

**UKW und RDS**
- Sendername und Radiotext mit Umlauten, lange Titel laufen als Laufschrift durch die Anzeige
- Verkehrsmeldungen (TMC) mit Straße, Ort und Richtung, ganz ohne Internet
- Bei Verkehrsdurchsagen auf Wunsch lauter stellen und danach wieder zurück
- Empfangsqualität live anzeigen, um die Antenne auszurichten

**Netz und Gerät**
- WLAN im Browser wechseln. Klappt die neue Verbindung nicht, kommen nach rund 4 Minuten die alten Einstellungen zurück.
- LAN statt WLAN: Netzwerkkabel einstecken genügt, WLAN ist dann aus. Beim Ein- und Ausstecken startet das Radio neu und ist nach etwa einer Minute wieder da (nur mit dem Kernel von 1&1).
- Eigener Name im Netz, erreichbar als `http://NAME.local`
- Datensperre für den iPhone-Hotspot: Das Radio holt sich nur die Uhrzeit und verbraucht danach kein Datenvolumen
- Eigenes Startbild aus einem Foto oder Logo
- Firmware-Updates über die Webseite, ohne USB-Kabel
- Steuerung per Kurzbefehl, also auch mit Siri
- Auf Wunsch ein Passwort für Webseite und Telnet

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
