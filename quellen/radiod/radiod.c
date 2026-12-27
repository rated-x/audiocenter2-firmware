/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * radiod – kleiner Webserver für das AudioCenter 2 (RM50), Stufe 2: Senderwahl.
 *
 * - GET /            Statusseite (iPhone-tauglich, aktualisiert sich alle 2 s)
 * - GET /api/status  JSON: Frequenz, Radiotext, RDS-Zähler, Speicher, Netz, Laufzeit
 * - GET /api/favoriten  JSON: UKW-Favoriten; POST /api/favoriten (Feld liste) speichert sie, siehe favoriten.h
 * - GET /api/display  128x64 Pixel, 1 Bit, 1024 Bytes; POST /api/taste?c=CODE, POST /api/drehen?vor=0|1
 * - POST /api/kanal?k=N  Sender setzen (N = (MHz-87,5)*10, 0..205) über sysfs "channel".
 *   Verlangt Kopfzeile "X-Radio: 1" (fremde Webseiten können sie nicht ohne Vorabfrage senden).
 *   Getestet 10.12.26: yd3app und Display ziehen mit, keine I2C-Fehler.
 *
 * - POST /api/zeit?t=N   Uhr stellen (Unix-Sekunden UTC, z. B. vom iPhone)
 * - POST /api/sperre?an=0|1  Datensperre am iPhone-Hotspot aus-/einschalten (bleibt gespeichert)
 *
 * - Gerätefunktionen (Lautstärke, Ein/Aus, Suchlauf, Timer, Zeitplan, Protokoll, App-Update …) siehe geraet.h
 *
 * - GET /api/antenne  RDS-Rohdaten, siehe rds.h; GET /api/lieder, POST /api/lieder/leeren, siehe lieder.h
 * - GET /setupapp/… und /strom/… nur vom Gerät selbst: Senderlisten und Ton für yd3app, siehe internet.h
 * - Internetradio: GET/POST /api/internet, POST /api/internet/spielen?nr=N, /api/internet/stopp, siehe internet.h
 *
 * - GET /api/wlan, POST /api/wlan/suche|speichern|verbinden|loeschen  WLAN-Verwaltung, siehe wlan.h
 *   (Formularfelder im Rumpf: ssid, psk, verbinden, nr). Änderungen starten das Radio neu.
 *
 * Datensperre: Ist das Standard-Gateway an wifi0 172.20.10.1 (iPhone-Hotspot, festes Netz), wird die
 * Default-Route gelöscht, sobald die Uhr stimmt, spätestens nach SPERRE_FRIST_MS. Damit gelingt NTP
 * einmal, danach erreicht das Radio nur noch das iPhone selbst. Andere WLANs bleiben unberührt.
 *
 * Nutzt ausschließlich sysfs/procfs. /dev/radio0 wird bewusst NICHT geöffnet
 * (VIDIOC_QUERYCAP bringt den Treiber zum Absturz, siehe doku/technik.md).
 *
 * Ein Thread, poll(), feste Puffer: kein malloc im Betrieb (RAM auf dem Radio ~1–2 MB frei).
 * Zugang: Ein über die Webseite gesetztes Passwort (ABLAGE/passwort, MD5-Wert, siehe name.h) gilt immer. Ohne diese Datei: Steht in /yd3/zusatz/login.sh die Zeile "OFFEN=1", ist keine Anmeldung nötig. Sonst HTTP Basic, Benutzer "admin", Passwort wie Telnet. Geprüft wird gegen den MD5-Wert
 * in der Zeile "H=..." von /yd3/zusatz/login.sh (eine Stelle für beide Passwörter).
 *
 * Aufruf: radiod [-p PORT] [-s SYSFS-PFAD] [-f FAVORITEN-XML] [-l LOGIN-SKRIPT]
 *               [-e SPERRE-AUS-DATEI] [-r ROUTENTABELLE] [-n] (-n: Test, Uhr/Route/Neustart nicht anfassen)
 *               [-w WLAN-ORDNER] [-a ABLAGE] [-i IWLIST] [-t SUCHERGEBNIS] [-k TASTEN] [-d DISPLAY] [-u UPDATE-SKRIPT] [-g DSPG.CONF] [-b HELLIGKEIT] [-y KMEM] [-m TMC-TABELLE] [-q FIRMWARE-ORDNER] [-c LEBENSZEICHEN] [-j MDNS-PORT] [-o STARTBILD] [-I FERNBEDIENUNG]
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define VERSION "radiod 3.5"
#define MAXCL 8
#define REQMAX 6144
#define OUTMAX 49152

static const char *sysdir = "/sys/devices/virtual/video4linux/radio0";
static const char *favfile = "/yd3/data/database/FMFavorite.xml";
static const char *loginfile = "/yd3/zusatz/login.sh";
static const char *sperrdatei = "/root/zusatz/sperre-aus"; /* vorhanden = Datensperre aus */
static const char *routendatei = "/proc/net/route";
static int nur_test;
static long long started;
#define UHR_MIN 1767225600L /* 01.01.2026: davor gilt die Uhr als nicht gestellt */
#define UHR_MAX 2145916800L /* 01.01.2038: 32-Bit-Zeit des Kernels */

/* ---------- kleine Helfer ---------- */

/* Liest bis zu n-1 Bytes einer Datei, schneidet Zeilenende ab. 0 bei Erfolg. */
static int read_file(const char *path, char *buf, size_t n)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0) { buf[0] = 0; return -1; }
	ssize_t r = read(fd, buf, n - 1);
	close(fd);
	if (r < 0) r = 0;
	buf[r] = 0;
	while (r > 0 && (buf[r - 1] == '\n' || buf[r - 1] == ' ')) buf[--r] = 0;
	return 0;
}

/*
 * "channel" und "bler" fragen den Tunerchip direkt über I2C ab. Fährt das Radio ins Internetradio hoch, ist er noch
 * nie eingeschaltet worden, jede Abfrage gäbe "Xfer error" im Kernel (gemessen 24.12.26). Dann also nicht fragen.
 */
static int tuner_ruht(void), ukw_kanal; /* internet.h */

static long long ms_jetzt(void), null_seit;
static int kanal_gut = -1;

static int read_sys(const char *attr, char *buf, size_t n)
{
	char p[160];
	if (tuner_ruht()) {
		if (!strcmp(attr, "channel")) { snprintf(buf, n, "%d", ukw_kanal); return 0; }
		if (!strcmp(attr, "bler")) { buf[0] = 0; return 0; }
	}
	snprintf(p, sizeof p, "%s/%s", sysdir, attr);
	int r = read_file(p, buf, n);
	if (!strcmp(attr, "channel") && r >= 0 && buf[0]) {
		/* der Treiber meldet ab und zu für 0,2 bis 0,5 s Kanal 0 (gemessen 24.12.26): gilt erst, wenn es dabei bleibt */
		int k = atoi(buf);
		if (k || kanal_gut <= 0) { kanal_gut = k; null_seit = 0; }
		else if (!null_seit) null_seit = ms_jetzt();
		if (null_seit && ms_jetzt() - null_seit < (nur_test ? 600 : 1500)) snprintf(buf, n, "%d", kanal_gut);
		else kanal_gut = k;
	}
	return r;
}

/* Schreibt einen Wert in ein sysfs-Attribut. 0 bei Erfolg. */
static int write_sys(const char *attr, const char *val)
{
	char p[160];
	snprintf(p, sizeof p, "%s/%s", sysdir, attr);
	int fd = open(p, O_WRONLY | (nur_test ? O_TRUNC : 0));
	if (fd < 0) return -1;
	ssize_t k = write(fd, val, strlen(val));
	close(fd);
	if (k == (ssize_t)strlen(val) && !strcmp(attr, "channel")) { kanal_gut = atoi(val); null_seit = 0; }
	return k == (ssize_t)strlen(val) ? 0 : -1;
}

struct out { char b[OUTMAX]; size_t n; };

static void put(struct out *o, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int k = vsnprintf(o->b + o->n, sizeof o->b - o->n, fmt, ap);
	va_end(ap);
	if (k > 0) o->n += (size_t)k < sizeof o->b - o->n ? (size_t)k : sizeof o->b - o->n - 1;
}

/* einzelne Zeichen ohne vsnprintf: die Titelliste (9 KB) kostete sonst 0,3 s je Abruf (am Gerät 24.12.26) */
static void put_z(struct out *o, const char *s, size_t n)
{
	if (n > sizeof o->b - 1 - o->n) n = sizeof o->b - 1 - o->n;
	memcpy(o->b + o->n, s, n);
	o->b[o->n += n] = 0;
}

/* RDS-Zeichensatz (EBU Latin, IEC 62106 Tabelle E.1) 0x80..0xff → Unicode */
static const unsigned short ebu[128] = {
	0xe1,0xe0,0xe9,0xe8,0xed,0xec,0xf3,0xf2,0xfa,0xf9,0xd1,0xc7,0x15e,0xdf,0xa1,0x132,
	0xe2,0xe4,0xea,0xeb,0xee,0xef,0xf4,0xf6,0xfb,0xfc,0xf1,0xe7,0x15f,0x11f,0x131,0x133,
	0xaa,0x3b1,0xa9,0x2030,0x11e,0x11b,0x148,0x151,0x3c0,0x20ac,0xa3,0x24,0x2190,0x2191,0x2192,0x2193,
	0xba,0xb9,0xb2,0xb3,0xb1,0x130,0x144,0x171,0xb5,0xbf,0xf7,0xb0,0xbc,0xbd,0xbe,0xa7,
	0xc1,0xc0,0xc9,0xc8,0xcd,0xcc,0xd3,0xd2,0xda,0xd9,0x158,0x10c,0x160,0x17d,0xd0,0x13f,
	0xc2,0xc4,0xca,0xcb,0xce,0xcf,0xd4,0xd6,0xdb,0xdc,0x159,0x10d,0x161,0x17e,0x111,0x140,
	0xc3,0xc5,0xc6,0x152,0x177,0xdd,0xd5,0xd8,0xde,0x14a,0x154,0x106,0x15a,0x179,0x166,0xf0,
	0xe3,0xe5,0xe6,0x153,0x175,0xfd,0xf5,0xf8,0xfe,0x14b,0x155,0x107,0x15b,0x17a,0x167,0xff };

static void put_utf8(struct out *o, unsigned u)
{
	char z[3];
	if (u < 0x80) { z[0] = (char)u; put_z(o, z, 1); }
	else if (u < 0x800) { z[0] = (char)(0xc0 | u >> 6); z[1] = (char)(0x80 | (u & 63)); put_z(o, z, 2); }
	else { z[0] = (char)(0xe0 | u >> 12); z[1] = (char)(0x80 | (u >> 6 & 63)); z[2] = (char)(0x80 | (u & 63)); put_z(o, z, 3); }
}

/* Länge einer gültigen UTF-8-Folge ab s (2..4), sonst 0 */
static int utf8_len(const unsigned char *s)
{
	int n = s[0] >= 0xc2 && s[0] <= 0xdf ? 2 : (s[0] & 0xf0) == 0xe0 ? 3 : s[0] >= 0xf0 && s[0] <= 0xf4 ? 4 : 0;
	for (int i = 1; i < n; i++)
		if ((s[i] & 0xc0) != 0x80) return 0;
	if ((s[0] == 0xe0 && s[1] < 0xa0) || (s[0] == 0xed && s[1] > 0x9f) ||
	    (s[0] == 0xf0 && s[1] < 0x90) || (s[0] == 0xf4 && s[1] > 0x8f)) return 0;
	return n;
}

/* JSON-String. rds=1: Bytes ab 0x80 sind EBU-Latin; rds=0: Text ist UTF-8. */
static void put_jstr(struct out *o, const char *s, size_t max, int rds)
{
	put(o, "\"");
	for (size_t i = 0; i < max && s[i]; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == '"' || c == '\\') { put_z(o, "\\", 1); put_z(o, s + i, 1); }
		else if (c < 0x20) put_z(o, " ", 1);
		else if (c == 0x7f) put_z(o, "?", 1);
		else if (c < 0x80) put_z(o, s + i, 1);
		else if (rds) put_utf8(o, ebu[c - 0x80]);
		else {
			int n = utf8_len((const unsigned char *)s + i);
			if (!n || i + (size_t)n > max) { put_z(o, "?", 1); continue; }
			put_z(o, s + i, (size_t)n);
			i += (size_t)n - 1;
		}
	}
	put(o, "\"");
}

static void put_ip(struct out *o, const char *ifname)
{
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	struct ifreq r;
	memset(&r, 0, sizeof r);
	strncpy(r.ifr_name, ifname, IFNAMSIZ - 1);
	if (s >= 0 && ioctl(s, SIOCGIFADDR, &r) == 0) {
		struct sockaddr_in *a = (struct sockaddr_in *)&r.ifr_addr;
		put(o, "\"%s\"", inet_ntoa(a->sin_addr));
	} else {
		put(o, "null");
	}
	if (s >= 0) close(s);
}

/* ---------- Radiotext beruhigen ----------
 * Der Treiber leert den Text bei jeder Wiederholung und füllt ihn in 4-Zeichen-Stücken neu.
 * Regel: Bruchstücke des aktuellen Texts (jedes Zeichen gleich oder Leerzeichen) ignorieren;
 * ein anderer Text gilt erst, wenn er RT_STABIL_MS lang unverändert gelesen wurde.
 */
#define RT_STABIL_MS 3000
#define RT_EIGEN_MS 1000
#define RT_WARTEN_MS (nur_test ? 1500 : 8000) /* so lange nach dem Umschalten auf eigenen Radiotext warten */
static char rt_stabil[65], rt_kand[65], rt_roh[65];
/*
 * Nach dem Umschalten hält der Treiber den alten Text, bis der neue Sender welchen liefert (evtl. nie; der RDS-Zähler
 * läuft trotzdem weiter). Bis sich der Rohtext einmal geändert hat, gilt er deshalb als alt. Bruchstücke des alten
 * Texts bleiben auch danach unterdrückt, erst der wieder vollständige Text zählt (gleiches Programm, andere Frequenz).
 */
#define RT_NACHLAUF_MS 1000
static char rt_alt[65], rt_start[65];
static int rt_geaendert;
static long long rt_wechsel;
static int rt_kanal = -1;
static long long rt_kand_seit;

static long long ms_jetzt(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

#include "gruppen.h"

static int ist_bruchstueck(const char *t, const char *von)
{
	size_t lv = strlen(von);
	for (size_t i = 0; t[i]; i++) {
		if (t[i] == ' ') continue;
		if (i >= lv || t[i] != von[i]) return 0;
	}
	return 1;
}

static void rt_roh_lesen(char *v) /* Text des Treibers, 65 Bytes */
{
	char b[256];
	read_sys("rdsradiotext", b, sizeof b);
	b[64] = 0;
	for (int i = 63; i >= 0 && (b[i] == ' ' || b[i] == 0); i--) b[i] = 0;
	strcpy(v, b);
}

static void rt_senderwechsel(int k)
{
	if (k == rt_kanal) return;
	/* gilt auch beim Start von radiod: der Treiber kann noch den Text eines früheren Senders halten */
	rt_roh_lesen(rt_start);
	strcpy(rt_alt, rt_stabil[0] && !gr.rt_da ? rt_stabil : rt_start);
	rt_geaendert = 0;
	rt_wechsel = ms_jetzt();
	rt_stabil[0] = rt_kand[0] = 0;
	rt_kanal = k;
	gruppen_neu();
}

static void rt_abtasten(void)
{
	char v[256];
	/* auch Umschalten am Gerät selbst erkennen */
	if (read_sys("channel", v, sizeof v) == 0 && v[0]) rt_senderwechsel(atoi(v));
	long long t = ms_jetzt();
	if (gr.rt_da) { /* selbst zusammengesetzt (gruppen.h): immer vollständig und vom richtigen Sender */
		strcpy(rt_roh, gr.text);
		if (!gr.text[0] || !strcmp(gr.text, rt_stabil)) { rt_kand[0] = 0; return; }
		if (strcmp(gr.text, rt_kand)) { strcpy(rt_kand, gr.text); rt_kand_seit = t; }
		else if (t - rt_kand_seit >= RT_EIGEN_MS) { strcpy(rt_stabil, rt_kand); rt_kand[0] = 0; }
		return;
	}
	rt_roh_lesen(v);
	strcpy(rt_roh, v);
	if (!rt_geaendert) {
		if (!strcmp(v, rt_start)) return;
		strcpy(rt_start, v);
		if (t - rt_wechsel < RT_NACHLAUF_MS) return; /* letzte Gruppe des alten Senders */
		rt_geaendert = 1;
	}
	if (rt_alt[0] && !strcmp(v, rt_alt)) rt_alt[0] = 0;
	if (!v[0] || (rt_alt[0] && ist_bruchstueck(v, rt_alt)) || strcmp(v, rt_stabil) == 0 || (rt_stabil[0] && ist_bruchstueck(v, rt_stabil))) {
		rt_kand[0] = 0;
		return;
	}
	if (strcmp(v, rt_kand) != 0) {
		strcpy(rt_kand, v);
		rt_kand_seit = t;
	} else if (t - rt_kand_seit >= RT_STABIL_MS && (gr.kind <= 0 || t - rt_wechsel >= RT_WARTEN_MS)) {
		strcpy(rt_stabil, rt_kand);
		rt_kand[0] = 0;
	}
}

/* ---------- Datensperre am iPhone-Hotspot ---------- */

#define SPERRE_FRIST_MS 90000
#define IPHONE_GW 0xac140a01u /* 172.20.10.1 */
static int sperre_an = 1, sperre_aktiv, am_hotspot;
static long long hotspot_seit;

/* Kabelmodus (netz.h): Was netz-modus.sh beim Hochfahren eingestellt hat; 0 = unbekannt (ältere Firmware), dann wie bisher WLAN */
enum { NETZ_WLAN = 1, NETZ_KABEL };
static int netz_modus;
static const char *modusdatei, *kabeldatei;

static unsigned netz_ip(const char *name)
{
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	struct ifreq r;
	unsigned ip = 0;
	memset(&r, 0, sizeof r);
	strcpy(r.ifr_name, name);
	if (s >= 0 && ioctl(s, SIOCGIFADDR, &r) == 0)
		ip = ntohl(((struct sockaddr_in *)&r.ifr_addr)->sin_addr.s_addr);
	if (s >= 0) close(s);
	return ip;
}

static unsigned wifi_netz_ip(void) { return netz_ip("wifi0"); }
static unsigned eigene_ip(void) { return netz_ip(netz_modus == NETZ_KABEL ? "eth0" : "wifi0"); }

static void netz_init(void)
{
	char v[16];
	if (!nur_test) { if (!modusdatei) modusdatei = "/tmp/netzmodus"; }
	if (!modusdatei || read_file(modusdatei, v, sizeof v)) return;
	netz_modus = !strncmp(v, "kabel", 5) ? NETZ_KABEL : !strncmp(v, "wlan", 4) ? NETZ_WLAN : 0;
}

/* 1, wenn die Default-Route über wifi0 zum iPhone zeigt */
static int iphone_route(void)
{
	FILE *f = fopen(routendatei, "r");
	char line[256], ifn[32];
	unsigned long ziel, gw;
	int da = 0;
	if (!f) return 0;
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "%31s %lx %lx", ifn, &ziel, &gw) == 3 && !strcmp(ifn, "wifi0") &&
		    ziel == 0 && ntohl((unsigned)gw) == IPHONE_GW) da = 1;
	fclose(f);
	return da;
}

static int route_setzen(int hinzu)
{
	struct rtentry rt;
	struct sockaddr_in *a;
	if (nur_test) return 0;
	memset(&rt, 0, sizeof rt);
	a = (struct sockaddr_in *)&rt.rt_dst; a->sin_family = AF_INET;
	a = (struct sockaddr_in *)&rt.rt_genmask; a->sin_family = AF_INET;
	a = (struct sockaddr_in *)&rt.rt_gateway; a->sin_family = AF_INET;
	a->sin_addr.s_addr = htonl(IPHONE_GW);
	rt.rt_flags = RTF_UP | RTF_GATEWAY;
	rt.rt_dev = "wifi0";
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	int k = s < 0 ? -1 : ioctl(s, hinzu ? SIOCADDRT : SIOCDELRT, &rt);
	if (s >= 0) close(s);
	return k;
}

static void sperre_pruefen(void)
{
	int route = iphone_route();
	int da = route || (wifi_netz_ip() & 0xfffffff0u) == (IPHONE_GW & 0xfffffff0u);
	long long t = ms_jetzt();
	if (!da) { am_hotspot = sperre_aktiv = 0; return; }
	if (!am_hotspot) { am_hotspot = 1; hotspot_seit = t; }
	if (!sperre_an) return;
	/* Route schon weg (z. B. radiod neu gestartet): gilt als gesperrt */
	if (!route) { if (t - hotspot_seit >= 10000) sperre_aktiv = 1; return; }
	if (time(0) >= UHR_MIN || t - hotspot_seit >= SPERRE_FRIST_MS)
		sperre_aktiv = route_setzen(0) == 0;
}

/* Schalter speichern: Datei vorhanden = aus. 0 bei Erfolg. */
static int sperre_schalten(int an)
{
	if (an) {
		if (unlink(sperrdatei) < 0 && errno != ENOENT) return -1;
		sperre_an = 1;
		sperre_pruefen();
	} else {
		int fd = open(sperrdatei, O_WRONLY | O_CREAT, 0644);
		if (fd < 0) return -1;
		close(fd);
		if (sperre_aktiv && !iphone_route()) route_setzen(1);
		sperre_an = sperre_aktiv = 0;
	}
	return 0;
}

#include "wlan.h"

static void geraet_status(struct out *o); /* geraet.h */
static const char *sname_von(int k); /* rds.h: RDS-Name eines Senders */
static int kanal_ziel(int k); /* geraet.h */

/* ---------- /api/status ---------- */

static void status_json(struct out *o)
{
	char v[256];

	put(o, "{\"version\":\"" VERSION "\"");

	read_sys("channel", v, sizeof v);
	int ch = kanal_ziel(atoi(v)); /* beim Wechsel schon der neue Sender */
	put(o, ",\"kanal\":%d,\"frequenz_mhz\":%d.%d", ch, (875 + ch) / 10, (875 + ch) % 10);
	put(o, ",\"sender\":");
	put_jstr(o, sname_von(ch), 48, 0);

	read_sys("mode", v, sizeof v);
	put(o, ",\"modus\":%d", atoi(v));

	/* beruhigter Text (siehe rt_abtasten), dazu der rohe Treiberstand */
	put(o, ",\"radiotext\":");
	put_jstr(o, rt_stabil, 64, 1);
	put(o, ",\"radiotext_roh\":");
	put_jstr(o, rt_roh, 64, 1);

	/* bler: Kopfzeile, dann sechs Hexwerte */
	unsigned sy = 0, rec = 0, rej = 0, perf = 0, cor = 0, unc = 0;
	read_sys("bler", v, sizeof v);
	char *nl = strchr(v, '\n');
	if (nl) sscanf(nl + 1, "%x %x %x %x %x %x", &sy, &rec, &rej, &perf, &cor, &unc);
	put(o, ",\"rds\":{\"sync\":%u,\"gruppen\":%u,\"verworfen\":%u,\"bloecke_ok\":%u,\"korrigiert\":%u,\"unkorrigierbar\":%u}",
	    sy, rec, rej, perf, cor, unc);

	/* Speicher */
	long tot = 0, fre = 0, buf = 0, cach = 0;
	FILE *f = fopen("/proc/meminfo", "r");
	if (f) {
		char line[96];
		while (fgets(line, sizeof line, f)) {
			sscanf(line, "MemTotal: %ld", &tot);
			sscanf(line, "MemFree: %ld", &fre);
			sscanf(line, "Buffers: %ld", &buf);
			sscanf(line, "Cached: %ld", &cach);
		}
		fclose(f);
	}
	put(o, ",\"speicher_kb\":{\"gesamt\":%ld,\"frei\":%ld,\"puffer\":%ld,\"cache\":%ld}", tot, fre, buf, cach);

	read_file("/proc/loadavg", v, sizeof v);
	double l1 = 0;
	sscanf(v, "%lf", &l1);
	read_file("/proc/uptime", v, sizeof v);
	long up = atol(v);
	put(o, ",\"last\":%.2f,\"laufzeit_s\":%ld,\"radiod_s\":%ld", l1, up, (long)((ms_jetzt() - started) / 1000));
	put(o, ",\"uhr\":%ld,\"uhr_ok\":%s", (long)time(0), time(0) >= UHR_MIN ? "true" : "false");
	put(o, ",\"sperre\":{\"an\":%s,\"aktiv\":%s,\"hotspot\":%s}", sperre_an ? "true" : "false",
	    sperre_aktiv ? "true" : "false", am_hotspot ? "true" : "false");

	put(o, ",\"netz\":{\"wifi0\":");
	put_ip(o, "wifi0");
	put(o, ",\"eth0\":");
	put_ip(o, "eth0");
	put(o, ",\"modus\":\"%s\"}", netz_modus == NETZ_KABEL ? "kabel" : netz_modus ? "wlan" : "");
	geraet_status(o);
	put(o, "}");
}

/* ---------- /api/favoriten ---------- */

/* Sucht <tag>…</tag> ab *pos, kopiert Inhalt nach out. 0 bei Erfolg. */
static int xml_tag(const char **pos, const char *end, const char *tag, char *out, size_t n)
{
	char a[24], b[24];
	snprintf(a, sizeof a, "<%s>", tag);
	snprintf(b, sizeof b, "</%s>", tag);
	const char *x = strstr(*pos, a);
	if (!x || x >= end) return -1;
	x += strlen(a);
	const char *y = strstr(x, b);
	if (!y || y > end) return -1;
	size_t k = (size_t)(y - x) < n - 1 ? (size_t)(y - x) : n - 1;
	memcpy(out, x, k);
	out[k] = 0;
	*pos = y + strlen(b);
	return 0;
}

/* ersetzt die fünf XML-Standardkürzel an Ort und Stelle */
static void xml_dekodieren(char *s)
{
	static const char *k[] = { "&amp;", "&lt;", "&gt;", "&quot;", "&apos;" };
	char *z = s;
	while (*s) {
		int i;
		for (i = 0; i < 5 && strncmp(s, k[i], strlen(k[i])); i++) ;
		if (i < 5) { *z++ = "&<>\"'"[i]; s += strlen(k[i]); }
		else *z++ = *s++;
	}
	*z = 0;
}

#include "favoriten.h"

/* ---------- Seite ---------- */

#include "seite.h" /* aus seite.html erzeugt (seite_packen.py): seite_gz[], icon_png[] */

/* ---------- MD5 (RFC 1321, kompakt) ---------- */

struct md5 { unsigned a, b, c, d; unsigned long long len; unsigned char buf[64]; };

static unsigned rol(unsigned x, int c) { return (x << c) | (x >> (32 - c)); }

static void md5_block(struct md5 *m, const unsigned char *p)
{
	static const unsigned K[64] = {
		0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
		0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
		0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
		0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
		0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
		0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
		0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
		0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391 };
	static const int R[64] = { 7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,
		5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20, 4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,
		6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21 };
	unsigned w[16], a = m->a, b = m->b, c = m->c, d = m->d;
	for (int i = 0; i < 16; i++)
		w[i] = p[i*4] | p[i*4+1] << 8 | p[i*4+2] << 16 | (unsigned)p[i*4+3] << 24;
	for (int i = 0; i < 64; i++) {
		unsigned f; int g;
		if (i < 16) { f = (b & c) | (~b & d); g = i; }
		else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) % 16; }
		else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) % 16; }
		else { f = c ^ (b | ~d); g = (7 * i) % 16; }
		unsigned t = d; d = c; c = b;
		b = b + rol(a + f + K[i] + w[g], R[i]);
		a = t;
	}
	m->a += a; m->b += b; m->c += c; m->d += d;
}

/* MD5 von s als 32 Hexzeichen nach hex[33] */
static void md5_hex(const char *s, char *hex)
{
	struct md5 m = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0, {0} };
	size_t n = strlen(s), i = 0;
	for (; i + 64 <= n; i += 64) md5_block(&m, (const unsigned char *)s + i);
	unsigned char t[128];
	size_t r = n - i;
	memset(t, 0, sizeof t);
	memcpy(t, s + i, r);
	t[r] = 0x80;
	size_t tl = r + 1 + 8 <= 64 ? 64 : 128;
	unsigned long long bits = (unsigned long long)n * 8;
	for (int k = 0; k < 8; k++) t[tl - 8 + k] = (unsigned char)(bits >> (8 * k));
	md5_block(&m, t);
	if (tl == 128) md5_block(&m, t + 64);
	unsigned v[4] = { m.a, m.b, m.c, m.d };
	for (int k = 0; k < 16; k++) sprintf(hex + 2 * k, "%02x", (v[k / 4] >> (8 * (k % 4))) & 0xff);
}

/* ---------- Anmeldung (HTTP Basic) ---------- */

static int b64val(int c)
{
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '+') return 62;
	if (c == '/') return 63;
	return -1;
}

/* 1 = Zugang erlaubt, 0 = falsch, -1 = keine Anmeldung mitgeschickt */
static int auth_ok(const char *req)
{
	char soll[64] = "", pp[160];
	struct stat st;
	snprintf(pp, sizeof pp, "%s/passwort", ablage);
	if (stat(pp, &st) == 0 || errno != ENOENT) { /* unlesbar oder beschädigt: gesperrt, nicht offen */
		if (read_file(pp, soll, sizeof soll)) return 0;
		soll[strcspn(soll, "\r\n")] = 0;
		if (strlen(soll) != 32 || strspn(soll, "0123456789abcdef") != 32) return 0;
	} else {
		static char ls[2048];
		read_file(loginfile, ls, sizeof ls);
		const char *of = strstr(ls, "\nOFFEN=1"); /* read_file schneidet das letzte Zeilenende ab */
		if (of && (of[8] == '\n' || !of[8])) return 1; /* ausdrücklich ohne Passwort */
		const char *h = strstr(ls, "\nH=");
		if (!h) return 0; /* ohne Prüfwert niemand rein */
		sscanf(h + 3, "%32[0-9a-f]", soll);
		if (strlen(soll) != 32) return 0;
	}
	const char *a = strstr(req, "\nAuthorization: Basic ");
	if (!a) return -1;
	a += strlen("\nAuthorization: Basic ");
	char dec[128];
	size_t n = 0;
	unsigned acc = 0;
	int bits = 0;
	for (; *a && *a != '\r' && *a != '\n' && *a != '='; a++) {
		int v = b64val((unsigned char)*a);
		if (v < 0) return 0;
		acc = (acc << 6) | (unsigned)v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			if (n >= sizeof dec - 1) return 0;
			dec[n++] = (char)((acc >> bits) & 0xff);
		}
	}
	dec[n] = 0;
	char *colon = strchr(dec, ':');
	if (!colon) return 0;
	*colon = 0;
	if (strcmp(dec, "admin") != 0) return 0;
	char ist[33];
	md5_hex(colon + 1, ist);
	return strcmp(ist, soll) == 0;
}

/* ---------- HTTP ---------- */

struct client { int fd, up, fw; long rest; size_t n; char req[REQMAX]; long long t, warte; }; /* up: Datei eines laufenden Uploads */
static struct client cl[MAXCL];

static void send_all(int fd, const char *b, size_t n)
{
	while (n) {
		ssize_t k = write(fd, b, n);
		if (k < 0) { if (errno == EINTR) continue; return; }
		b += k; n -= (size_t)k;
	}
}

static void reply_mit(int fd, const char *status, const char *type, const char *zusatz, const void *body, size_t len)
{
	char h[320];
	int k = snprintf(h, sizeof h,
		"HTTP/1.0 %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
		"Cache-Control: no-store\r\n%sConnection: close\r\n\r\n", status, type, (unsigned)len, zusatz);
	send_all(fd, h, (size_t)k);
	send_all(fd, body, len);
}

static void reply(int fd, const char *status, const char *type, const char *body, size_t len)
{
	reply_mit(fd, status, type, "", body, len);
}

static void reply401(int fd)
{
	static const char msg[] = "Anmeldung erforderlich\n";
	char h[256];
	int k = snprintf(h, sizeof h,
		"HTTP/1.0 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"Radio\", charset=\"UTF-8\"\r\n"
		"Content-Type: text/plain; charset=utf-8\r\nContent-Length: %u\r\nConnection: close\r\n\r\n",
		(unsigned)(sizeof msg - 1));
	send_all(fd, h, (size_t)k);
	send_all(fd, msg, sizeof msg - 1);
}

/* liest "?name=ZAHL" am Ende von path; 0 bei Erfolg */
static int zahl(const char *path, const char *vorn, long *wert)
{
	size_t n = strlen(vorn);
	char *ende;
	if (strncmp(path, vorn, n) || path[n] < '0' || path[n] > '9') return -1;
	errno = 0;
	*wert = strtol(path + n, &ende, 10);
	return *ende || errno ? -1 : 0;
}

/* 1, wenn Kopf und (laut Content-Length) Rumpf vollständig da sind; -1 = zu groß */
static int vollstaendig(const struct client *c)
{
	const char *e = strstr(c->req, "\r\n\r\n"), *l;
	size_t kopf = e ? (size_t)(e - c->req) + 4 : 0;
	if (!e && (e = strstr(c->req, "\n\n"))) kopf = (size_t)(e - c->req) + 2;
	if (!e) return 0;
	l = strcasestr(c->req, "\nContent-Length:");
	if (!l || l > e) return 1;
	long n = strtol(l + 16, 0, 10);
	if (n < 0 || (size_t)n > sizeof c->req - 1 - kopf) return -1;
	return c->n - kopf >= (size_t)n;
}

#include "geraet.h"

static void reply_grund(int fd, int k, const char *g)
{
	reply(fd, k == -2 ? "400 Bad Request" : "500 Internal Server Error", "text/plain; charset=utf-8", g, strlen(g));
}

/* Upload eines App-Pakets oder einer Firmware: Rumpf läuft an req vorbei direkt in die Datei. 0 = kein Upload, 1 = übernommen, -1 = abgelehnt */
static int upload_beginnen(struct client *c)
{
	char *e, *l, p[160];
	c->fw = !strncmp(c->req, "POST /api/firmware/hochladen ", 29);
	if ((!c->fw && strncmp(c->req, "POST /api/app/hochladen ", 24)) || !(e = strstr(c->req, "\r\n\r\n")) || auth_ok(c->req) != 1) return 0;
	size_t kopf = (size_t)(e - c->req) + 4;
	e[2] = 0;
	const char *g = 0;
	l = strcasestr(c->req, "\nContent-Length:");
	long n = l ? strtol(l + 16, 0, 10) : 0;
	if (!strcasestr(c->req, "\nX-Radio: 1")) { reply(c->fd, "403 Forbidden", "text/plain", "X-Radio fehlt\n", 14); return -1; }
	if (c->fw) { if (fw_platz(n, &g) == 0) g = 0; }
	else if (n < 64 || n > APP_MAX) g = "Datei zu klein oder zu groß (höchstens 2 MB)";
	else if (app_pid || upload_an || fw_pid) g = "Update läuft bereits";
	if (g) { reply_grund(c->fd, -2, g); return -1; }
	mkdir(ablage, 0755);
	if (c->fw) fw_pfad(p, sizeof p, "rootfs2.teil");
	else app_pfad(p, sizeof p, "radiod.upload");
	c->up = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (c->up < 0) { reply_grund(c->fd, -1, "Datei lässt sich nicht anlegen"); return -1; }
	upload_an = 1;
	fw_laedt = c->fw;
	c->rest = n;
	c->n -= kopf;
	memmove(c->req, c->req + kopf, c->n);
	return 1;
}

/* schreibt die in req liegenden Bytes; 1 = fertig und beantwortet, -1 = Fehler, 0 = weiter */
static int upload_weiter(struct client *c)
{
	const char *g;
	size_t n = c->n < (size_t)c->rest ? c->n : (size_t)c->rest;
	if (n && write(c->up, c->req, n) != (ssize_t)n) { reply_grund(c->fd, -1, "Speichern fehlgeschlagen"); return -1; }
	/* stückweise in den Flash: am Ende auf einmal würde alles andere sekundenlang stehen */
	if (c->rest / 262144 != (c->rest - (long)n) / 262144) fsync(c->up);
	c->rest -= (long)n;
	c->n = 0;
	if (c->rest) return 0;
	fsync(c->up);
	close(c->up);
	c->up = -1;
	upload_an = 0;
	if (c->fw) { fw_geladen(); reply(c->fd, "200 OK", "application/json", "{\"ok\":true}", 11); return 1; }
	int k = app_einspielen("radiod.upload", &g);
	if (k) reply_grund(c->fd, k, g);
	else reply(c->fd, "200 OK", "application/json", "{\"ok\":true}", 11);
	return 1;
}

static void sende_datei(int fd, const char *p)
{
	char b[4096];
	struct stat st;
	int f = p ? open(p, O_RDONLY) : -1;
	if (f < 0 || fstat(f, &st) < 0) { if (f >= 0) close(f); reply(fd, "404 Not Found", "text/plain", "nicht gefunden\n", 15); return; }
	int k = snprintf(b, sizeof b, "HTTP/1.0 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %ld\r\nConnection: close\r\n\r\n", (long)st.st_size);
	send_all(fd, b, (size_t)k);
	ssize_t n;
	while ((n = read(f, b, sizeof b)) > 0) send_all(fd, b, (size_t)n);
	close(f);
}

static int ist_lokal(int fd)
{
	struct sockaddr_in q;
	socklen_t l = sizeof q;
	return getpeername(fd, (struct sockaddr *)&q, &l) == 0 && ntohl(q.sin_addr.s_addr) == INADDR_LOOPBACK;
}

static void handle(struct client *c)
{
	static struct out o;
	/* Kopf und Rumpf trennen: Kopfzeilen dürfen nicht aus dem Rumpf stammen (fremde Webseiten!) */
	char *rumpf = strstr(c->req, "\r\n\r\n");
	if (rumpf) { rumpf[2] = 0; rumpf += 4; }
	else if ((rumpf = strstr(c->req, "\n\n"))) { rumpf[1] = 0; rumpf += 2; }
	char meth[8] = "", path[128] = "";
	sscanf(c->req, "%7s %127s", meth, path);
	if (!strcmp(meth, "GET") && (!strncasecmp(path, "/setupapp/", 10) || !strncmp(path, "/strom/", 7)) && ist_lokal(c->fd)) { /* yd3app und sein mplayer */
		unsigned id;
		if (path[4] == 'u') { vtuner(path, &o); reply(c->fd, "200 OK", "text/html", o.b, o.n); }
		else if (sscanf(path + 7, "%8x", &id) != 1 || strom_beginnen(c->fd, id) < 0) reply(c->fd, "404 Not Found", "text/plain", "nicht gefunden\n", 15);
		return;
	}
	if (!strcmp(meth, "GET") && !strcmp(path, "/api/app-datei") && ist_lokal(c->fd)) { /* app-update.sh, kennt das Passwort nicht */
		sende_datei(c->fd, app_pid ? app_quelle : 0);
		return;
	}
	if (auth_ok(c->req) != 1) {
		reply401(c->fd);
	} else if (strcmp(meth, "POST") == 0) {
		static const char ok[] = "{\"ok\":true}";
		long w;
		int k = -2; /* -2 = ungültig, -1 = Fehler beim Ausführen, 0 = ok */
		if (!strstr(c->req, "\nX-Radio: 1") && !strstr(c->req, "\nx-radio: 1")) {
			reply(c->fd, "403 Forbidden", "text/plain", "X-Radio fehlt\n", 14);
			return;
		}
		if (strcmp(path, "/api/favoriten") == 0) {
			const char *g;
			k = fav_post(rumpf, &g);
			if (k < 0) reply(c->fd, k == -2 ? "400 Bad Request" : "500 Internal Server Error", "text/plain; charset=utf-8", g, strlen(g));
			else {
				g = k ? "{\"ok\":true,\"neustart\":true}" : "{\"ok\":true,\"neustart\":false}";
				reply(c->fd, "200 OK", "application/json", g, strlen(g));
			}
			return;
		} else if (zahl(path, "/api/taste?c=", &w) == 0 && w < 256) {
			k = w == 18 ? strom(!radio_an) : laut_pid || nav_an() ? -2 : taste((int)w);
		} else if (zahl(path, "/api/drehen?vor=", &w) == 0 && w <= 1) {
			k = laut_pid || nav_an() ? -2 : raste((int)w);
		} else if (strncmp(path, "/api/wlan/", 10) == 0) {
			const char *g;
			k = wlan_post(path, rumpf, &g);
			if (k) { reply(c->fd, k == -2 ? "400 Bad Request" : "500 Internal Server Error", "text/plain; charset=utf-8", g, strlen(g)); return; }
		} else if (zahl(path, "/api/kanal?k=", &w) == 0 && w <= 205 && !such_an) {
			namen_ende(0);
			k = kanal_setzen((int)w);
		} else if (zahl(path, "/api/zeit?t=", &w) == 0 && w >= UHR_MIN && w < UHR_MAX) {
			struct timeval tv = { w, 0 };
			k = nur_test ? 0 : settimeofday(&tv, 0);
			if (k == 0) sperre_pruefen();
		} else if (zahl(path, "/api/sperre?an=", &w) == 0 && w <= 1) {
			k = sperre_schalten((int)w);
		} else {
			const char *g;
			int e = geraet_post(path, rumpf ? rumpf : "", &g);
			if (e == -1 || e == -2) { reply_grund(c->fd, e, g); return; }
			if (e == 0) k = 0;
		}
		if (k == 0) reply(c->fd, "200 OK", "application/json", ok, sizeof ok - 1);
		else if (k == -2) reply(c->fd, "400 Bad Request", "text/plain", "ungueltig\n", 10);
		else reply(c->fd, "500 Internal Server Error", "text/plain", "fehlgeschlagen\n", 15);
	} else if (strcmp(meth, "GET") != 0) {
		reply(c->fd, "405 Method Not Allowed", "text/plain", "nur GET oder POST\n", 18);
	} else if (strcmp(path, "/") == 0 || strncmp(path, "/?", 2) == 0) {
		reply_mit(c->fd, "200 OK", "text/html; charset=utf-8", "Content-Encoding: gzip\r\n", seite_gz, sizeof seite_gz);
	} else if (strcmp(path, "/icon.png") == 0) {
		reply_mit(c->fd, "200 OK", "image/png", "", icon_png, sizeof icon_png);
	} else if (strcmp(path, "/api/app-datei") == 0) {
		sende_datei(c->fd, 0);
	} else if (strcmp(path, "/api/kernel") == 0) {
		int n = kernel_text(o.b, 16384);
		reply(c->fd, "200 OK", "text/plain; charset=utf-8", o.b, (size_t)n);
	} else if (strcmp(path, "/api/status") == 0) {
		o.n = 0;
		status_json(&o);
		reply(c->fd, "200 OK", "application/json", o.b, o.n);
	} else if (strcmp(path, "/api/display") == 0) {
		char b[1024];
		int fd = open(anzeige, O_RDONLY);
		ssize_t n = fd < 0 ? -1 : read(fd, b, sizeof b);
		if (fd >= 0) close(fd);
		if (n == (ssize_t)sizeof b) reply(c->fd, "200 OK", "application/octet-stream", b, sizeof b);
		else reply(c->fd, "500 Internal Server Error", "text/plain", "kein Display\n", 13);
	} else if (geraet_get(path, &o) == 0) {
		reply(c->fd, "200 OK", "application/json", o.b, o.n);
	} else if (strcmp(path, "/api/wlan") == 0) {
		o.n = 0;
		wlan_json(&o);
		reply(c->fd, "200 OK", "application/json", o.b, o.n);
	} else if (strcmp(path, "/api/favoriten") == 0) {
		o.n = 0;
		fav_json(&o);
		reply(c->fd, "200 OK", "application/json", o.b, o.n);
	} else {
		reply(c->fd, "404 Not Found", "text/plain", "nicht gefunden\n", 15);
	}
}

static void drop(struct client *c)
{
	close(c->fd);
	c->fd = -1;
	if (c->up >= 0) { close(c->up); c->up = -1; upload_an = 0; if (c->fw) { fw_laedt = 0; fw_weg(); } }
}

static volatile sig_atomic_t schluss;
static void beenden(int s) { (void)s; schluss = 1; }

static const char puls_fest[] = "/tmp/radiod-puls", *puls = puls_fest;

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "-L")) return kabel_warten();
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-n")) { nur_test = 1; continue; }
		if (i + 1 >= argc) break;
		if (!strcmp(argv[i], "-p")) port = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-s")) sysdir = argv[++i];
		else if (!strcmp(argv[i], "-f")) favfile = argv[++i];
		else if (!strcmp(argv[i], "-l")) loginfile = argv[++i];
		else if (!strcmp(argv[i], "-e")) sperrdatei = argv[++i];
		else if (!strcmp(argv[i], "-r")) routendatei = argv[++i];
		else if (!strcmp(argv[i], "-w")) wlandir = argv[++i];
		else if (!strcmp(argv[i], "-a")) ablage = argv[++i];
		else if (!strcmp(argv[i], "-i")) iwlist = argv[++i];
		else if (!strcmp(argv[i], "-t")) scandatei = argv[++i];
		else if (!strcmp(argv[i], "-k")) tastengeraet = argv[++i];
		else if (!strcmp(argv[i], "-d")) anzeige = argv[++i];
		else if (!strcmp(argv[i], "-I")) ferngeraet = argv[++i];
		else if (!strcmp(argv[i], "-u")) app_skript = argv[++i];
		else if (!strcmp(argv[i], "-g")) dspg = argv[++i];
		else if (!strcmp(argv[i], "-b")) licht = argv[++i];
		else if (!strcmp(argv[i], "-m")) tmc_datei = argv[++i];
		else if (!strcmp(argv[i], "-q")) fw_dir = argv[++i];
		else if (!strcmp(argv[i], "-c")) puls = argv[++i];
		else if (!strcmp(argv[i], "-j")) mdns_port = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-o")) start_fest = argv[++i];
		else if (!strcmp(argv[i], "-y")) kmem = argv[++i];
		else if (!strcmp(argv[i], "-z")) schriften = argv[++i];
		else if (!strcmp(argv[i], "-x")) tz_prog = argv[++i];
		else if (!strcmp(argv[i], "-M")) modusdatei = argv[++i];
		else if (!strcmp(argv[i], "-C")) kabeldatei = argv[++i];
		else if (!strcmp(argv[i], "-K")) netzskript = argv[++i];
	}
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, beenden); /* etwa vom App-Update: vorher sichern */
	started = ms_jetzt();
	netz_init();
	wlan_init();
	geraet_init();
	sperre_an = access(sperrdatei, F_OK) != 0;

	int ls = socket(AF_INET, SOCK_STREAM, 0);
	int one = 1;
	setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	struct sockaddr_in a;
	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_port = htons((unsigned short)port);
	a.sin_addr.s_addr = htonl(INADDR_ANY);
	if (ls < 0 || bind(ls, (struct sockaddr *)&a, sizeof a) < 0 || listen(ls, 4) < 0) {
		fprintf(stderr, "radiod: Port %d: %s\n", port, strerror(errno));
		return 1;
	}
	fcntl(ls, F_SETFL, O_NONBLOCK); /* accept darf nie hängen */
	fprintf(stderr, "%s auf Port %d, sysfs %s\n", VERSION, port, sysdir);

	for (int i = 0; i < MAXCL; i++) cl[i].fd = cl[i].up = -1;

	for (;;) {
		if (schluss) { if (!probelauf) { namen_ende(1); inet_ende(); lied_sichern(); if (gr.kind > 0) kill(gr.kind, SIGKILL); } return 0; }
		struct pollfd p[MAXCL + 5];
		int idx[MAXCL + 5], np = 0;
		p[np].fd = ls; p[np].events = POLLIN; idx[np++] = -1;
		for (int i = 0; i < MAXCL; i++)
			if (cl[i].fd >= 0 && !cl[i].warte) { p[np].fd = cl[i].fd; p[np].events = POLLIN; idx[np++] = i; }

		if (gr.fd >= 0 && !gr.ruht) { p[np].fd = gr.fd; p[np].events = POLLIN; idx[np++] = -2; }

		if (mdns_fd >= 0) { p[np].fd = mdns_fd; p[np].events = POLLIN; idx[np++] = -3; }

		if (uk.fd >= 0) { p[np].fd = uk.fd; p[np].events = POLLIN; idx[np++] = -4; }

		if (fern.fd >= 0) { p[np].fd = fern.fd; p[np].events = POLLIN; idx[np++] = -5; }

		static long long naechste;
		if (poll(p, (nfds_t)np, nav_an() ? 100 : 500) < 0) { if (errno == EINTR) continue; return 1; }
		if (ms_jetzt() >= naechste) { if (!such_an) rt_abtasten(); if (!probelauf) geraet_takt(); naechste = ms_jetzt() + 500; }
		if (!probelauf && nav_an()) nav_takt();
		/* Lebenszeichen für "tunerfix wache": bleibt aus, wenn eine Tunerabfrage hängt */
		static long long puls_naechste;
		if (!probelauf && (!nur_test || puls != puls_fest) && ms_jetzt() >= puls_naechste) {
			static unsigned nr;
			char b[40];
			int f = open(puls, O_WRONLY | O_CREAT | O_TRUNC, 0644), m = snprintf(b, sizeof b, "%d %u\n", (int)getpid(), ++nr);
			if (f >= 0) { if (write(f, b, (size_t)m) != m) { /* tmpfs voll: nächstes Mal */ } close(f); }
			puls_naechste = ms_jetzt() + 5000;
		}
		static long long sperre_naechste;
		if (ms_jetzt() >= sperre_naechste) { sperre_pruefen(); wlan_takt(); if (!probelauf) kabel_takt(); mdns_takt(); sperre_naechste = ms_jetzt() + 3000; }
		long long now = ms_jetzt();

		for (int j = 0; j < np; j++) {
			if (!p[j].revents) continue;
			if (idx[j] == -2) { gruppen_lesen(); continue; }
			if (idx[j] == -3) { mdns_lesen(); continue; }
			if (idx[j] == -4) { uk_ereignis(); continue; }
			if (idx[j] == -5) { fern_lesen(); continue; }
			if (idx[j] < 0) {
				int fd = accept(ls, 0, 0);
				if (fd < 0) continue;
				int i;
				for (i = 0; i < MAXCL && cl[i].fd >= 0; i++) ;
				if (i == MAXCL) { close(fd); continue; }
				struct timeval tv = { 4, 0 }; /* abgerissenes WLAN darf den Dienst nicht aufhalten */
				setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
				setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
				cl[i].fd = fd; cl[i].n = 0; cl[i].t = now; cl[i].warte = 0;
				continue;
			}
			struct client *c = &cl[idx[j]];
			ssize_t k = read(c->fd, c->req + c->n, sizeof c->req - 1 - c->n);
			if (k <= 0) { drop(c); continue; }
			c->n += (size_t)k;
			c->req[c->n] = 0;
			int u = c->up >= 0 ? 1 : upload_beginnen(c);
			if (u) {
				c->t = now;
				if (u < 0 || upload_weiter(c)) drop(c);
				continue;
			}
			int da = vollstaendig(c);
			if (da > 0) {
				/* falsches Passwort: Antwort 1 s verzögern, ohne die anderen aufzuhalten */
				if (auth_ok(c->req) == 0) c->warte = now + 1000;
				else { handle(c); drop(c); }
			}
			else if (da < 0 || c->n >= sizeof c->req - 1) { reply(c->fd, "413 Too Large", "text/plain", "zu gross\n", 9); drop(c); }
		}
		/* verzögerte Absagen schicken, hängende Verbindungen nach 10 s schließen */
		for (int i = 0; i < MAXCL; i++)
			if (cl[i].fd >= 0 && cl[i].warte && now >= cl[i].warte) { reply401(cl[i].fd); drop(&cl[i]); }
		for (int i = 0; i < MAXCL; i++)
			if (cl[i].fd >= 0 && now - cl[i].t > 10000) drop(&cl[i]);
	}
}
