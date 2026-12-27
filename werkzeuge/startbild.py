"""Zeichnet die Bilder fürs Display (128x64, 1 Bit, 1024 Bytes je Datei). Braucht Pillow. Aufruf: python3 startbild.py ZIELORDNER [FASSUNG]"""
import os, sys
from PIL import Image, ImageDraw, ImageFont

ziel, fassung = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else "1.3"
schrift = ImageFont.load_default_imagefont() if hasattr(ImageFont, "load_default_imagefont") else ImageFont.load_default()
BILDER = {
    "start": (("AudioCenter", 4), ("Firmware " + fassung, 18), ("Linux 2.6.28", 32), ("startet ...", 48)),
    "fwu-laeuft": (("Firmware-", 4), ("Update ...", 16), ("Bitte nicht", 34), ("ausstecken!", 46)),
    "fwu-fertig": (("Update", 4), ("eingespielt", 16), ("Neustart ...", 40)),
    "fwu-fehler": (("Update nicht", 4), ("gelungen.", 16), ("Bitte über", 34), ("USB flashen", 46)),
}


def radio(d):
    """kleines Radio, 52 Punkte breit"""
    d.line((12, 17, 40, 3), fill=1, width=1)  # Antenne
    d.ellipse((39, 1, 43, 5), fill=1)
    d.rounded_rectangle((0, 18, 51, 60), 5, outline=1, width=2)
    d.ellipse((5, 25, 29, 49), outline=1, width=2)  # Lautsprecher
    d.ellipse((13, 33, 21, 41), fill=1)
    d.rectangle((33, 25, 46, 33), outline=1)  # Anzeige
    for x in (36, 39, 43):
        d.line((x, 28, x, 30), fill=1)
    d.ellipse((35, 38, 45, 48), outline=1, width=2)  # Drehknopf
    d.point((40, 41), 1)
    for x in range(8, 46, 5):  # Tasten
        d.rectangle((x, 54, x + 2, 55), fill=1)


for name, zeilen in BILDER.items():
    b = Image.new("1", (128, 64), 0)
    d = ImageDraw.Draw(b)
    d.fontmode = "1"
    radio(d)
    for text, y in zeilen:
        d.text((56, y), text, 1, font=schrift)
    with open(os.path.join(ziel, name + ".raw"), "wb") as f:
        f.write(b.tobytes())
    if len(sys.argv) > 3:  # Vorschau in den Farben der Anzeige
        v = Image.new("RGB", (128, 64), (20, 38, 170))
        v.paste((140, 200, 255), mask=b)
        v.resize((768, 384), 0).save(os.path.join(sys.argv[3], name + ".png"), optimize=True)
