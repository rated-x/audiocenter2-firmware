# Firmware selbst bauen

Das brauchst du nur, wenn du etwas ändern willst. Die fertige Fassung liegt unter [Releases](../../../releases/latest).

Das Bauskript nimmt das offizielle Image von Sagemcom, entfernt Werks-Testdateien und ergänzt die neuen Programme. Heraus kommt eine Datei `AudioCenter-Firmware-2.1.img3`.

## Das brauchst du

- **Linux auf x86_64**, etwa Debian 12, auch in einer virtuellen Maschine. Root-Rechte braucht nur die Installation der Pakete.
- Rund 600 MB freien Platz
- **Das offizielle Paket V0.45** für den RM50, `RM50_software_update_V0_45_img1-img2-img3.zip`. Es wurde unter anderem auf touslesdrivers.com angeboten. Du brauchst daraus nur die Datei `rootfs2.squashfs-RM50-YD3-V0.45-P-20121210-204454.img3`. Das Bauskript prüft sie anhand der Prüfsumme.

## Bauen

```sh
sudo apt install gcc make patch python3 squashfs-tools zlib1g-dev wget
sh bauen.sh PFAD/ZU/rootfs2.squashfs-RM50-YD3-V0.45-P-20121210-204454.img3
```

Beim ersten Mal lädt das Skript drei Dinge nach `arbeit/laden/`:

| Was | Woher | Wofür |
|---|---|---|
| Compiler `armv5l-linux-musleabi-cross` | musl.cc | Programme für den alten ARM-Prozessor |
| squashfs-tools 3.0 | sourceforge.net | Der Kernel des Radios liest nur dieses alte Format |
| FAAD2 2.11.4 | github.com/knik0/faad2 | AAC-Dekoder |

Ist eine Quelle nicht erreichbar, legst du die Datei selbst unter dem Namen aus `bauen.sh` in `arbeit/laden/` ab.

Weiter geht es mit dem [Einspielen](einspielen.md).

## Anpassen

- **Eigenes Startbild:** Das geht später bequem über die Webseite. Für das eingebaute Bild änderst du `werkzeuge/startbild.py` (braucht Pillow) und rufst `python3 werkzeuge/startbild.py quellen/image` auf.
- **Versionsnummer:** steht in `quellen/image/fassung`, höchstens 15 Zeichen aus Buchstaben, Ziffern und Punkten.
- **Ortstabelle für Verkehrsmeldungen:** `quellen/tmc/tmc.dat` liegt fertig bei. Neu erzeugen kannst du sie mit `tmc_tabelle.py` aus der „Location Code List“ der BASt.
