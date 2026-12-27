# Lizenzen

| Bestandteil | Lizenz | Hinweis |
|---|---|---|
| Eigener Code in diesem Projekt | GPL-2.0-or-later | siehe [LICENSE](LICENSE) |
| [FAAD2](https://github.com/knik0/faad2) 2.11.4 | GPL-2.0-or-later | wird beim Bauen geladen und mit `quellen/faad2/faad2-2.11.4-rm50.patch` angepasst. **Code from FAAD2 is copyright (c) Nero AG, www.nero.com** |
| [musl](https://musl.libc.org/) | [MIT](lizenzen/musl-MIT.txt) | steckt über den Compiler in den fertigen Programmen |
| `quellen/tmc/tmc.dat` | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/deed.de) | Bundesanstalt für Straßen- und Verkehrswesen (BASt), Location Code List 22.0 und Event Code List 4.01, für das Radio umgewandelt und gekürzt |

## Fremde Programme im fertigen Image

Das Image unter „Releases“ baut auf der Firmware V0.45 von Sagemcom für den RM50 auf. Neben den neuen Teilen enthält es deshalb:

- **Programme von Sagemcom und Zulieferern**, zum Beispiel `yd3app`. Sie gehören ihren Rechteinhabern und stehen **nicht** unter der GPL dieses Projekts. Rechteinhaber, die damit nicht einverstanden sind, können sich über „Issues“ melden, dann wird das Image entfernt.
- **Qt 4.5.1** (Open-Source-Ausgabe, Copyright Nokia und Mitwirkende) unter der [GNU LGPL 2.1](lizenzen/LGPL-2.1.txt), unverändert aus der Originalfirmware übernommen und dynamisch eingebunden. Quellcode: [qt-embedded-linux-opensource-src-4.5.1.tar.gz](https://download.qt.io/archive/qt/4.5/qt-embedded-linux-opensource-src-4.5.1.tar.gz). Ob Sagemcom daran etwas geändert hat, ist nicht bekannt.

**AAC:** Der Dekoder ist freie Software. Je nach Land können für AAC trotzdem Patente gelten.
