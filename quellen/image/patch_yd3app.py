"""yd3app: "Netz bereit" im Kabelmodus freigeben. Der Hersteller antwortet dort immer mit nein, Internetradio meldet dann
"Netzwerk nicht verfügbar". Zwei Befehle in der Prüfung ab 0xe3f3c; bricht ab, wenn dort etwas anderes steht als erwartet."""
import hashlib, struct, sys
p = sys.argv[1]; d = bytearray(open(p, "rb").read())
assert hashlib.md5(d).hexdigest() == "7bcea018c01bedaa10e7de3e14d265ab", "unbekanntes yd3app"
ph, n = struct.unpack_from("<I", d, 28)[0], struct.unpack_from("<H", d, 44)[0]
def stelle(a):
    for i in range(n):
        t, o, v, _, f = struct.unpack_from("<5I", d, ph + 32 * i)
        if t == 1 and v <= a < v + f: return a - v + o
    raise SystemExit("Adresse nicht gefunden")
for a, alt, neu in ((0xE3F50, 0x1A000001, 0x13A00001),   # bne Ende      -> movne r0,#1
                    (0xE3F54, 0xEBFFFFEC, 0x0BFFFFEC)):  # bl WLAN-Stand -> bleq WLAN-Stand
    o = stelle(a); assert struct.unpack_from("<I", d, o)[0] == alt, "unerwarteter Inhalt bei %#x" % a
    struct.pack_into("<I", d, o, neu)
open(p, "wb").write(d); print("yd3app: Kabelmodus freigegeben")
