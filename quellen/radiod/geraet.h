/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * geraet.h – Gerätefunktionen für radiod (Teil von radiod.c, nach favoriten.h). Alles am Gerät gemessen (23.12.26):
 *
 * - Lautstärke 0..32 steht sofort im ALSA-Regler "PCM Playback Volume" (Tabelle laut_pcm); dspg.conf hinkt nach.
 *   Gesetzt wird über VOL (19) und simulierte Drehrad-Rasten, damit yd3app und Display mitziehen.
 * - Standby: "Speaker PA" aus, wifi0 ohne Adresse, bler eingefroren. Stumm und Lautstärke 0 lassen die Endstufe an.
 *   Im Standby ist das WLAN weg, radiod läuft weiter (Zeitplan).
 * - Suchlauf wie yd3app: Höchstzahl nach autoscan, danach scanlist ("Kanal*2<TAB>0xRSSI"), dBµV = 20*log10(RSSI*0,043).
 *   Der Tuner stellt den alten Sender selbst wieder ein (4 bis 6 s).
 * - sysfs "mode" schaltet den Tuner AB (kein Mono-Schalter!): nie schreiben.
 */
#include <dirent.h>
#include <math.h>
#include <sys/klog.h>
#include <sys/statfs.h>
#include <sys/utsname.h>

static int inet_aktiv(void), nav_an(void); /* internet.h */
static void nav_wuenschen(int ziel, int danach, int kanal);
static void rds_takt(int still);
static const char *sname_von(int k); /* rds.h */
static char sname_jetzt[];
static void lied_sichern(void); /* lieder.h */

/* ---------- Protokoll (nur im Arbeitsspeicher) ---------- */

#define PROT_MAX 150
static struct { long uhr, lauf; char art, text[90]; } prot[PROT_MAX];
static unsigned prot_n; /* laufende Nummer des nächsten Eintrags */

static void protokoll(char art, const char *fmt, ...) /* s System, r Radio, n Netz, w Web */
{
	va_list ap;
	unsigned i = prot_n++ % PROT_MAX;
	prot[i].uhr = (long)time(0);
	prot[i].lauf = (long)((ms_jetzt() - started) / 1000);
	prot[i].art = art;
	va_start(ap, fmt);
	vsnprintf(prot[i].text, sizeof prot[i].text, fmt, ap);
	va_end(ap);
}

/* Ergebnis von "tunerfix patch" beim Hochfahren und letzter Neustart durch "tunerfix wache" */
static void tunerfix_melden(const char *stand, const char *log)
{
	char z[160], letzt[160] = "";
	FILE *f = fopen(stand, "r");
	if (f) {
		if (fgets(z, sizeof z, f)) { z[strcspn(z, "\n")] = 0; protokoll('s', "Fehler im Tunertreiber: %s", z); }
		fclose(f);
	}
	if (!(f = fopen(log, "r"))) return;
	while (fgets(z, sizeof z, f)) if (!strncmp(z, "## ", 3)) { z[strcspn(z, ";\n")] = 0; strcpy(letzt, z + 3); }
	fclose(f);
	if (*letzt) protokoll('s', "Letzter Hänger: %s", letzt);
}

static void protokoll_json(struct out *o)
{
	put(o, "{\"zeilen\":[");
	unsigned a = prot_n > PROT_MAX ? prot_n - PROT_MAX : 0;
	for (unsigned k = a; k < prot_n; k++) {
		unsigned i = k % PROT_MAX;
		put(o, "%s{\"uhr\":%ld,\"seit_start\":%ld,\"art\":\"%c\",\"text\":", k > a ? "," : "", prot[i].uhr, prot[i].lauf, prot[i].art);
		put_jstr(o, prot[i].text, sizeof prot[i].text, 0);
		put(o, "}");
	}
	put(o, "]}");
}

/* ---------- ALSA-Regler ohne Bibliothek ---------- */

struct regler { unsigned numid; int iface; unsigned geraet, unter; char name[44]; unsigned index; /* 64 Bytes */
	unsigned indirekt, fuell; int wert[128]; unsigned zeit[2]; unsigned char rest[120]; }; /* 712 Bytes wie Kernel 2.6.28 */
_Static_assert(sizeof(struct regler) == 712, "snd_ctl_elem_value");

/* w[0..1] = links/rechts. 0 bei Erfolg. Im Test liegen die Werte in Dateien. */
static int regler(const char *name, int schreiben, int *w)
{
	if (nur_test) {
		char p[200], n[60], b[40];
		snprintf(n, sizeof n, "ton-%s", name);
		pfad(p, sizeof p, ablage, n);
		if (schreiben) return schreib_ganz(p, b, (size_t)snprintf(b, sizeof b, "%d %d", w[0], w[1]));
		return lies_ganz(p, b, sizeof b) > 0 && sscanf(b, "%d %d", w, w + 1) >= 1 ? 0 : -1;
	}
	static struct regler r;
	memset(&r, 0, sizeof r);
	r.iface = 2; /* MIXER */
	strncpy(r.name, name, sizeof r.name - 1);
	int fd = open("/dev/snd/controlC0", O_RDWR);
	if (fd < 0) return -1;
	if (schreiben) { r.wert[0] = w[0]; r.wert[1] = w[1]; }
	int k = ioctl(fd, _IOC(_IOC_READ | _IOC_WRITE, 'U', schreiben ? 0x13 : 0x12, sizeof r), &r);
	close(fd);
	if (k < 0) return -1;
	if (!schreiben) { w[0] = r.wert[0]; w[1] = r.wert[1]; }
	return 0;
}

/* ---------- Einstellungen ---------- */

static struct { int hell, vmax, plan, tage, ein, aus, bass, hoehen, start, ta, talaut, tastumm, fern[6]; } es = { -1, 32, 0, 31, 480, 990, 0, 0, -1, 0, 12, 1, { 2, 1, 3, 0, 0, 4 } };
static const struct { const char *name; int *w, min, max; } es_feld[] = {
	{ "hell", &es.hell, -1, 2 }, { "vmax", &es.vmax, 1, 32 }, { "plan", &es.plan, 0, 1 }, { "tage", &es.tage, 0, 127 },
	{ "ein", &es.ein, 0, 1439 }, { "aus", &es.aus, 0, 1439 }, { "bass", &es.bass, -6, 6 }, { "hoehen", &es.hoehen, -6, 6 },
	{ "startlaut", &es.start, -1, 32 },
	{ "ta", &es.ta, 0, 1 }, { "talaut", &es.talaut, 1, 32 }, { "tastumm", &es.tastumm, 0, 1 },
	/* Fernbedienung, siehe fern.h: 0 wie im Original, 1 weiter, 2 zurück, 3 UKW/Internet, 4 Einschlaf-Timer, 11–20 Internetsender, 1000 + Kanal */
	{ "fzur", &es.fern[0], 0, 1205 }, { "fvor", &es.fern[1], 0, 1205 }, { "fplay", &es.fern[2], 0, 1205 },
	{ "fgenre", &es.fern[3], 0, 1205 }, { "fskip", &es.fern[4], 0, 1205 }, { "fsnooze", &es.fern[5], 0, 1205 } }; /* neue Felder nur anhängen: es_post nutzt die Nummern */
#define ES_N ((int)(sizeof es_feld / sizeof *es_feld))
static int klang_neu = 1;
static long long klang_ab; /* ab dann sind Klang und Startlautstärke nach dem Einschalten dran */
static int start_offen;

static void es_laden(void)
{
	char p[160], b[512];
	pfad(p, sizeof p, ablage, "einstellungen");
	if (lies_ganz(p, b, sizeof b) < 0) return;
	for (char *z = strtok(b, "\n"); z; z = strtok(0, "\n"))
		for (int i = 0; i < ES_N; i++) {
			size_t l = strlen(es_feld[i].name);
			if (strncmp(z, es_feld[i].name, l) || z[l] != '=') continue;
			int w = atoi(z + l + 1);
			if (w >= es_feld[i].min && w <= es_feld[i].max) *es_feld[i].w = w;
		}
}

static int es_schreiben(const int *neu)
{
	char p[160], b[512];
	int l = 0;
	for (int i = 0; i < ES_N; i++) l += snprintf(b + l, sizeof b - (size_t)l, "%s=%d\n", es_feld[i].name, neu[i]);
	mkdir(ablage, 0755);
	pfad(p, sizeof p, ablage, "einstellungen");
	return schreib_ganz(p, b, (size_t)l);
}

/* beliebige Teilmenge der Felder; erst alles prüfen, dann übernehmen */
static int es_post(const char *k)
{
	int neu[ES_N], n = 0, anders = 0;
	char w[16], *e;
	for (int i = 0; i < ES_N; i++) {
		neu[i] = *es_feld[i].w;
		if (feld(k, es_feld[i].name, w, sizeof w) < 0) {
			char s[24];
			snprintf(s, sizeof s, "%s=", es_feld[i].name);
			const char *q = strstr(k, s);
			if (q && (q == k || q[-1] == '&')) return -2; /* vorhanden, aber unlesbar */
			continue;
		}
		long v = strtol(w, &e, 10);
		if (!*w || *e || v < es_feld[i].min || v > es_feld[i].max) return -2;
		if (neu[i] != (int)v) anders = 1;
		neu[i] = (int)v;
		n++;
	}
	if (!n) return -2;
	if (!anders) return 0; /* Flash schonen */
	if (neu[2] && neu[4] == neu[5]) return -2;
	if (es_schreiben(neu) < 0) return -1;
	if (neu[6] != es.bass || neu[7] != es.hoehen) klang_neu = 1;
	for (int i = 0; i < ES_N; i++) *es_feld[i].w = neu[i];
	protokoll('s', "Einstellungen gespeichert");
	return 0;
}

/* 24 oder 12 aus dspg.conf (timerule), 0 = unbekannt */
static const char *dspg = "/yd3/data/Settings/dspg.conf";

static int uhrformat(void)
{
	char b[4096], *z;
	if (lies_ganz(dspg, b, sizeof b) < 0 || !(z = strstr(b, "\ntimerule = "))) return 0;
	return z[12] == '1' ? 24 : z[12] == '0' ? 12 : 0;
}

static void es_json(struct out *o)
{
	put(o, "{");
	for (int i = 0; i < ES_N; i++) put(o, "\"%s\":%d,", es_feld[i].name, *es_feld[i].w);
	put(o, "\"uhrformat\":%d}", uhrformat());
}

/* yd3app liest dspg.conf nur beim Start: anhalten, ändern, neu starten */
static int uhrformat_post(int h)
{
	static char b[4096];
	char *z;
	if (wlan_neustart || (h != 12 && h != 24)) return -2;
	if (uhrformat() == h) return 0;
	pid_t c = fork();
	if (c < 0) return -1;
	if (!c) {
		for (int i = 3; i < 64; i++) close(i);
		setsid();
		if (!nur_test) { sleep(1); if (system("killall -9 yd3app >/dev/null 2>&1") == -1) _exit(1); sleep(1); }
		int ok = 0, n = lies_ganz(dspg, b, sizeof b);
		if (n > 0 && (z = strstr(b, "\ntimerule = "))) { z[12] = h == 24 ? '1' : '0'; ok = schreib_ganz(dspg, b, (size_t)n) == 0; }
		sync();
		if (!nur_test) execl("/sbin/reboot", "reboot", (char *)0);
		_exit(ok ? 0 : 1);
	}
	if (nur_test) { int s; waitpid(c, &s, 0); return WIFEXITED(s) && !WEXITSTATUS(s) ? 0 : -1; }
	wlan_neustart = 1;
	return 0;
}

static int neustart(void)
{
	if (wlan_neustart) return -2;
	protokoll('s', "Neustart angefordert");
	lied_sichern();
	if (nur_test) return 0;
	pid_t c = fork();
	if (c < 0) return -1;
	if (!c) { for (int i = 3; i < 64; i++) close(i); setsid(); sleep(1); sync(); execl("/sbin/reboot", "reboot", (char *)0); _exit(1); }
	wlan_neustart = 1;
	return 0;
}

/* ---------- Tasten und Tastensperre ---------- */

#define GRAB _IOC(_IOC_WRITE, 'E', 0x90, sizeof(int)) /* EVIOCGRAB */
static int sperr_fd = -1; /* >= 0: Gerätetasten gesperrt */
static pid_t laut_pid;

static void tasten_leeren(void)
{
	struct ereignis e[16];
	while (sperr_fd >= 0 && read(sperr_fd, e, sizeof e) > 0) ;
}

/* eigene Ereignisse kommen nur ohne Sperre bei yd3app an */
static void tasten_frei(void) { if (sperr_fd >= 0 && !nur_test) ioctl(sperr_fd, GRAB, 0); }
static void tasten_zu(void) { if (sperr_fd >= 0) { tasten_leeren(); if (!nur_test) ioctl(sperr_fd, GRAB, 1); tasten_leeren(); } }

static int taste(int c) { tasten_frei(); int k = taste_druecken(c); if (!laut_pid) tasten_zu(); return k; }
static int raste(int vor) { tasten_frei(); int k = drehen(vor); if (!laut_pid) tasten_zu(); return k; }

/* Sperre gilt nur bis zum Neustart, damit man sich nicht aussperren kann */
static int tastensperre(int an)
{
	if (an == (sperr_fd >= 0)) return 0;
	if (an) {
		int fd = open(tastengeraet, O_RDWR | O_NONBLOCK);
		if (fd < 0) return -1;
		if (!nur_test && !laut_pid && ioctl(fd, GRAB, 1) < 0) { close(fd); return -1; }
		sperr_fd = fd;
	} else {
		close(sperr_fd); /* gibt die Sperre frei */
		sperr_fd = -1;
	}
	protokoll('s', an ? "Gerätetasten gesperrt" : "Gerätetasten freigegeben");
	return 0;
}

/* gesperrt: nur Ein/Aus durchlassen, und zwar beim Loslassen (vorher würde der Kernel den Druck als doppelt verwerfen) */
static void sperre_lesen(void)
{
	struct ereignis e[16];
	ssize_t n;
	int ein_aus = 0;
	while ((n = read(sperr_fd, e, sizeof e)) > 0)
		for (int i = 0; i < (int)(n / (ssize_t)sizeof *e); i++)
			if (e[i].art == 1 && e[i].code == 18 && !e[i].wert) ein_aus = 1;
	if (ein_aus && !laut_pid && !nav_an()) taste(18);
}

/* ---------- Ein/Aus ---------- */

static int radio_an = 1;
static long long strom_ruhe; /* bis dahin ist der gemessene Zustand nicht verlässlich */

/* gesetzte Punkte einer Displayzeile */
static int bild_zeile(const unsigned char *b, int y, int von, int bis)
{
	int n = 0;
	for (int x = von; x <= bis; x++) n += b[y * 16 + (x >> 3)] >> (7 - (x & 7)) & 1;
	return n;
}

/* 1 = Uhr im Standby auf dem Display (der Doppelpunkt der großen Ziffern steht immer an derselben Stelle), 2 = Display ganz leer */
static int standby_uhr(void)
{
	unsigned char b[1024];
	int fd = open(anzeige, O_RDONLY);
	ssize_t n = fd < 0 ? -1 : read(fd, b, sizeof b);
	if (fd >= 0) close(fd);
	if (n != (ssize_t)sizeof b) return 0;
	int leer_ganz = 1;
	for (int i = 0; i < 1024 && leer_ganz; i++) if (b[i]) leer_ganz = 0;
	if (leer_ganz) return 2;
	static const unsigned char punkt[] = { 33, 34, 40, 41 }, leer[] = { 28, 30, 36, 37, 38, 44, 46 };
	for (int i = 0; i < 4; i++) if (bild_zeile(b, punkt[i], 43, 48) != 4 || bild_zeile(b, punkt[i], 44, 47) != 4) return 0;
	for (int i = 0; i < 7; i++) if (bild_zeile(b, leer[i], 43, 48)) return 0;
	for (int y = 13; y < 64; y = y == 22 ? 51 : y + 1) if (bild_zeile(b, y, 0, 127)) return 0;
	return 1;
}

static void strom_messen(void)
{
	static char alt[128];
	static long long rds_seit, aus_seit;
	char v[256];
	int pa[2] = { 0, 0 };
	long long t = ms_jetzt();
	read_sys("bler", v, sizeof v);
	v[127] = 0;
	if (!v[0] || !alt[0]) strcpy(alt, v); /* Tuner ruht oder ist eben erst zurück: sagt nichts über Ein/Aus */
	else if (strcmp(v, alt)) { strcpy(alt, v); rds_seit = t; }
	/* mit Kopfhörer könnte die Endstufe aus sein, daher zusätzlich WLAN-Adresse und laufendes RDS */
	int an = (regler("Speaker PA", 0, pa) == 0 && pa[0]) || (!nur_test && wifi_netz_ip()) || (rds_seit && t - rds_seit < 5000);
	/* Verstärker aus und Standby-Uhr: sicher aus, auch wenn per Kabel Internetradio oder RDS weiterlaufen */
	int uhr = pa[0] ? 0 : standby_uhr(), aus = uhr == 1 || (uhr == 2 && !radio_an); /* geht im Standby nur das Display aus, bleibt es bei "aus" */
	if (aus) an = aus_seit = 0;
	/* Im Kabelmodus fehlt die WLAN-Adresse als Zeichen: laufendes Internetradio zählt, und "aus" muss 8 s anhalten */
	if (netz_modus == NETZ_KABEL && !aus) {
		if (inet_aktiv() || nav_an()) an = 1;
		if (an) aus_seit = 0;
		else if (!aus_seit) aus_seit = t;
		if (!an && radio_an && t - aus_seit < (nur_test ? 800 : 8000)) return;
	}
	if (an != radio_an && t >= strom_ruhe) { radio_an = an; klang_neu = 1; start_offen = an; klang_ab = t + 5000; protokoll('r', an ? "Radio eingeschaltet" : "Radio ausgeschaltet"); }
}

static void namen_ende(int still);
static int strom(int an)
{
	if (ms_jetzt() < strom_ruhe) return -2;
	if (an == radio_an) return 0;
	namen_ende(1);
	lied_sichern();
	int k = taste(18);
	if (k == 0) {
		strom_ruhe = ms_jetzt() + (nur_test ? 2000 : 12000);
		radio_an = an;
		klang_neu = 1;
		start_offen = an;
		klang_ab = strom_ruhe;
		protokoll('r', an ? "Einschalten" : "Ausschalten");
	}
	return k;
}

/* ---------- Lautstärke ---------- */

static const unsigned char laut_pcm[33] = { 0, 25, 40, 50, 58, 65, 71, 76, 80, 84, 87, 90, 93, 96, 98, 101, 103,
	105, 107, 109, 111, 112, 114, 115, 117, 118, 120, 121, 122, 124, 125, 126, 127 };
static struct { int an, i, von, nr, kanal, da; long long seit; } nam; /* Namen nach dem Suchlauf, siehe namen_takt */
static int nav_pid_an(void), such_wartet(void); /* internet.h */
static int laut = -1, laut_ziel = -1, laut_lauf = -1, such_an; /* laut_lauf: Ziel des laufenden Kindprozesses */

static int laut_lesen(void)
{
	int w[2], v = 32;
	if (regler("PCM Playback Volume", 0, w) < 0) return -1;
	while (v > 0 && w[0] < laut_pcm[v]) v--;
	return v;
}

/* Kindprozess: so lange nachregeln, bis der Mixer den Zielwert zeigt */
static void laut_regeln(int ziel)
{
	for (int runde = 0; runde < 6; runde++) {
		int v = laut_lesen();
		if (v < 0) _exit(1);
		if (v == ziel) _exit(0);
		taste_druecken(19);
		usleep(nur_test ? 1000 : 250000);
		for (int d = ziel - v; d; d += d > 0 ? -1 : 1) {
			drehen(d > 0);
			usleep(nur_test ? 1000 : 40000);
		}
		usleep(nur_test ? 1000 : 400000);
	}
	_exit(1);
}

static void ds_eingriff(void); /* durchsage.h */
static int stumm_hw; /* mit der Fernbedienung stummgeschaltet: yd3app schaltet dafür die Wandler ab, die Lautstärke bleibt */
static int fern_druecken(int c); /* fern.h */
#define T_STUMM 11

/* Am Cinch-Ausgang hält yd3app die Lautstärke fest auf 32. Dagegen anzuregeln würde am Gerät nur ständig das Menü wegdrücken */
static int cinch(void)
{
	int w[2];
	return (regler("Left PGA Bypass Mixer HPCOM Swi", 0, w) == 0 && w[0]) || (regler("Left DAC_L1 Mixer HPCOM Switch", 0, w) == 0 && w[0]);
}

static void laut_takt(void)
{
	int s;
	if (laut_pid > 0 && waitpid(laut_pid, &s, WNOHANG) == laut_pid) {
		if (!WIFEXITED(s) || WEXITSTATUS(s)) protokoll('r', "Lautstärke ließ sich nicht einstellen");
		laut_pid = 0;
		laut_lauf = -1;
		tasten_zu();
	}
	if (such_an || nam.an) return; /* während der Suche ist der Ton absichtlich weg */
	int v = laut_lesen();
	if (v >= 0) laut = v;
	if (laut_pid || nav_pid_an() || !radio_an) return;
	if (cinch()) { laut_ziel = -1; return; }
	if (start_offen && ms_jetzt() >= klang_ab) {
		start_offen = 0;
		if (es.start >= 0) ds_eingriff(); /* die Startlautstärke geht vor */
		if (es.start >= 0 && laut_ziel < 0) laut_ziel = es.start < es.vmax ? es.start : es.vmax;
	}
	if (laut_ziel < 0 && laut > es.vmax) { laut_ziel = es.vmax; protokoll('r', "Lautstärke auf %d begrenzt", es.vmax); }
	if (laut_ziel < 0) return;
	int ziel = laut_ziel;
	laut_ziel = -1;
	if (ziel == laut) return;
	tasten_frei();
	pid_t c = fork();
	if (c == 0) { for (int i = 3; i < 64; i++) close(i); laut_regeln(ziel); }
	if (c > 0) { laut_pid = c; laut_lauf = ziel; } else tasten_zu();
}

/* gewünschter Stand, auch während noch gedreht wird */
static int laut_soll(void) { return laut_ziel >= 0 ? laut_ziel : laut_lauf >= 0 ? laut_lauf : laut; }

static int laut_setzen(int v)
{
	if (!radio_an || such_an || nam.an || cinch()) return -2;
	ds_eingriff();
	start_offen = 0; /* wer jetzt regelt, will die Startlautstärke nicht mehr */
	laut_ziel = v < 0 ? 0 : v < es.vmax ? v : es.vmax;
	if (stumm_hw && laut_ziel > 0 && laut_ziel == laut) { laut_ziel = -1; return fern_druecken(T_STUMM); } /* jede andere Stufe hebt Stumm von selbst auf */
	laut_takt();
	return 0;
}

#include "durchsage.h"

/* Stumm und zurück auf die letzte Lautstärke, die mindestens 3 s stand */
static int laut_vor;
static void stumm_takt(void)
{
	static int v = -1;
	static long long seit;
	/* die angehobene Lautstärke einer Durchsage ist nicht die gewohnte */
	if (cinch()) { v = -1; return; }
	if (laut != v || laut_pid || laut_ziel >= 0 || ds.vorher >= 0 || ds.zurueck >= 0) { v = laut; seit = ms_jetzt(); }
	else if (v > 0 && ms_jetzt() - seit >= (nur_test ? 300 : 3000)) laut_vor = v;
}

static int stumm(int an)
{
	int v = laut_soll();
	if (an) { if (ds.vorher > 0) laut_vor = ds.vorher; else if (v > 0 && ds.vorher < 0) laut_vor = v; return laut_setzen(0); }
	if (v > 0) return stumm_hw ? fern_druecken(T_STUMM) : 0;
	return laut_setzen(laut_vor > 0 ? laut_vor : 5);
}

#include "rds.h"
#define SN_MS(x) (nur_test ? (x) / 4 : (x))
static int ton_auf_internet(void); /* internet.h: gerade kein UKW */
#include "ukw.h"
static int rds_lebt(void) { return rds.ok && rds.ok - rds.basis >= 8; }

/* ---------- Suchlauf ---------- */

#define SUCH_MAX 40
static struct { int kanal, rssi; } fund[SUCH_MAX];
static int fund_n, such_kanal, such_pcm[2], such_stumm;
static long such_uhr;
static long long such_seit, such_ruhig;

static void such_lesen(void)
{
	static char b[2048];
	int k, r;
	fund_n = 0;
	if (read_sys("scanlist", b, sizeof b) < 0) return;
	for (char *z = strchr(b, '\n'); z && fund_n < SUCH_MAX; z = strchr(z, '\n')) {
		z++;
		if (sscanf(z, "%d 0x%x", &k, &r) != 2 || k < 0 || k > 411) continue;
		fund[fund_n].kanal = k / 2;
		fund[fund_n++].rssi = r;
	}
}

static int suchlauf(void)
{
	char v[32];
	if (!radio_an || such_an || laut_pid || ms_jetzt() < strom_ruhe) return -2;
	if (nam.an) return -2;
	if (inet_aktiv() || nav_an()) { nav_wuenschen(1, 2, 0); return 0; } /* erst auf UKW, dann suchen */
	read_sys("channel", v, sizeof v);
	such_kanal = atoi(v);
	such_stumm = regler("PCM Playback Volume", 0, such_pcm) == 0;
	if (such_stumm) { int null[2] = { 0, 0 }; regler("PCM Playback Volume", 1, null); }
	such_an = 1;
	such_seit = such_ruhig = ms_jetzt();
	fund_n = 0;
	snprintf(v, sizeof v, "%d", SUCH_MAX);
	if (write_sys("autoscan", v) == 0) return 0;
	if (such_stumm) regler("PCM Playback Volume", 1, such_pcm);
	such_an = 0;
	return -1;
}

static void namen_beginnen(void);
static void such_takt(void)
{
	static int alt_n;
	char v[32];
	long long t = ms_jetzt();
	if (!such_an) return;
	read_sys("channel", v, sizeof v);
	int da = atoi(v) == such_kanal;
	such_lesen();
	if (!da || fund_n != alt_n) such_ruhig = t;
	alt_n = fund_n;
	if ((t - such_seit < 4000 || t - such_ruhig < 1500) && t - such_seit < 20000) return;
	if (!da) { snprintf(v, sizeof v, "%d", such_kanal); write_sys("channel", v); }
	int jetzt[2];
	/* hat inzwischen jemand am Gerät gedreht, dessen Wert behalten */
	if (such_stumm && regler("PCM Playback Volume", 0, jetzt) == 0 && !jetzt[0]) regler("PCM Playback Volume", 1, such_pcm);
	such_an = 0;
	such_uhr = (long)time(0);
	protokoll('r', "Suchlauf: %d Sender", fund_n);
	namen_beginnen();
}

/*
 * Danach die gefundenen Sender ohne bekannten Namen kurz anhören: der Name kommt per RDS erst nach 2 bis 5 s.
 * Der Ton bleibt so lange aus; Senderwahl, Ausschalten oder "Abbrechen" beenden das sofort.
 */
static unsigned char ohne_rds[206];

static int namen_weiter(void)
{
	char v[16];
	for (nam.i++; nam.i < fund_n; nam.i++) if (fund[nam.i].kanal <= 205 && !sname_von(fund[nam.i].kanal)[0]) break;
	if (nam.i >= fund_n) return 0;
	nam.nr++;
	nam.kanal = fund[nam.i].kanal;
	nam.seit = ms_jetzt();
	nam.da = 0;
	snprintf(v, sizeof v, "%d", nam.kanal);
	return write_sys("channel", v) == 0;
}

static void namen_beginnen(void)
{
	memset(&nam, 0, sizeof nam);
	memset(ohne_rds, 0, sizeof ohne_rds);
	for (int i = 0; i < fund_n; i++) nam.von += fund[i].kanal <= 205 && !sname_von(fund[i].kanal)[0];
	if (!nam.von || !radio_an || !kern_ok) return;
	such_stumm = regler("PCM Playback Volume", 0, such_pcm) == 0;
	if (such_stumm) { int null[2] = { 0, 0 }; regler("PCM Playback Volume", 1, null); }
	nam.i = -1;
	nam.an = 1;
	if (!namen_weiter()) namen_ende(1);
}

static void namen_ende(int zurueck) /* 0: der neue Sender wird gleich gesetzt */
{
	char v[16];
	int jetzt[2];
	if (!nam.an) return;
	nam.an = 0;
	snprintf(v, sizeof v, "%d", such_kanal);
	if (zurueck) write_sys("channel", v);
	if (such_stumm && regler("PCM Playback Volume", 0, jetzt) == 0 && !jetzt[0]) regler("PCM Playback Volume", 1, such_pcm);
	sname_sichern();
	protokoll('r', "Sendernamen: %d von %d Sendern angehört", nam.nr, nam.von);
}

static void namen_takt(void)
{
	long long t = ms_jetzt() - nam.seit;
	if (!nam.an) return;
	if (!radio_an) { namen_ende(1); return; }
	if (t < 700) return;
	if (rt_kanal != nam.kanal) { if (t > 1500) namen_ende(0); return; } /* jemand hat am Gerät umgeschaltet */
	if (rds_lebt()) nam.da = 1;
	if (sname_jetzt[0]) snprintf(sname[nam.kanal], AZ_NAME, "%s", sname_jetzt);
	else if (t < (nam.da ? SN_MS(12000) : SN_MS(4000))) return;
	else ohne_rds[nam.kanal] = 1;
	if (!namen_weiter()) namen_ende(1);
}

static void such_json(struct out *o)
{
	put(o, "{\"laeuft\":%s,\"uhr\":%ld,\"namen\":{\"laeuft\":%s,\"nr\":%d,\"von\":%d},\"sender\":[", such_an || such_wartet() ? "true" : "false", such_uhr, nam.an ? "true" : "false", nam.nr, nam.von);
	for (int i = 0; i < fund_n; i++) {
		put(o, "%s{\"kanal\":%d,\"rssi\":%d,\"rds\":", i ? "," : "", fund[i].kanal, fund[i].rssi);
		put_jstr(o, sname_von(fund[i].kanal), 48, 0);
		put(o, "%s}", fund[i].kanal <= 205 && ohne_rds[fund[i].kanal] ? ",\"ohne\":true" : "");
	}
	put(o, "]}");
}

/* ---------- zuletzt gehört ---------- */

#define ZULETZT 5
#define ZULETZT_MS 15000
static struct { int kanal; long uhr; } zuletzt[ZULETZT];
static int zuletzt_n;

static void zuletzt_takt(void)
{
	static int k = -1, drin;
	static long long seit;
	long long t = ms_jetzt();
	if (such_an || nam.an) return;
	if (rt_kanal != k) {
		if (k >= 0) protokoll('r', "Sender %d,%d MHz", (875 + rt_kanal) / 10, (875 + rt_kanal) % 10);
		k = rt_kanal; seit = t; drin = 0;
	}
	if (drin || k < 0 || !radio_an || t - seit < (nur_test ? 1000 : ZULETZT_MS)) return;
	drin = 1;
	int i;
	if (k <= 0 || inet_aktiv()) return; /* 87,5 steht dort beim Internetradio und kurz beim Umschalten */
	for (i = 0; i < zuletzt_n && zuletzt[i].kanal != k; i++) ;
	if (i == zuletzt_n) { if (zuletzt_n < ZULETZT) zuletzt_n++; else i--; }
	memmove(zuletzt + 1, zuletzt, (size_t)i * sizeof *zuletzt);
	zuletzt[0].kanal = k;
	zuletzt[0].uhr = (long)time(0);
}

/* ---------- Ortszeit (EU-Sommerzeit), Einschlaf-Timer, Zeitplan ---------- */

static long letzter_sonntag(int jahr, int monat) /* 01:00 UTC am letzten Sonntag; Monat 3 oder 10 (31 Tage) */
{
	struct tm t;
	memset(&t, 0, sizeof t);
	t.tm_year = jahr - 1900; t.tm_mon = monat - 1; t.tm_mday = 31; t.tm_hour = 1;
	time_t x = timegm(&t);
	gmtime_r(&x, &t);
	return (long)x - t.tm_wday * 86400L;
}

static void ortszeit(long u, struct tm *t)
{
	time_t x = u;
	gmtime_r(&x, t);
	int j = t->tm_year + 1900;
	x = u + (u >= letzter_sonntag(j, 3) && u < letzter_sonntag(j, 10) ? 7200 : 3600);
	gmtime_r(&x, t);
}

static long long timer_bis; /* 0 = aus */

/* 1 einschalten, -1 ausschalten, 0 nichts; Aus vor Ein (über Mitternacht) gehört zum Vortag */
static int plan_faellig(long u)
{
	struct tm t;
	ortszeit(u, &t);
	int m = t.tm_hour * 60 + t.tm_min, tag = (t.tm_wday + 6) % 7; /* 0 = Montag */
	if (m == es.ein && es.tage >> tag & 1) return 1;
	if (es.aus < es.ein) tag = (tag + 6) % 7;
	return m == es.aus && es.tage >> tag & 1 ? -1 : 0;
}

static void zeit_takt(void)
{
	static long minute = -1;
	long u = (long)time(0);
	if (timer_bis && ms_jetzt() >= timer_bis) {
		if (!radio_an || strom(0) == 0) { timer_bis = 0; protokoll('s', "Einschlaf-Timer abgelaufen"); }
	}
	if (u < UHR_MIN) { minute = -1; return; }
	if (u / 60 == minute) return;
	int erste = minute < 0;
	if (ms_jetzt() < strom_ruhe) return; /* gleich noch einmal, die Minute ist noch nicht abgehakt */
	minute = u / 60;
	if (erste || !es.plan) return;
	int f = plan_faellig(u);
	if (f) { protokoll('s', f > 0 ? "Zeitplan: ein" : "Zeitplan: aus"); strom(f > 0); }
}

/* ---------- Displayhelligkeit und Klang ---------- */

static const char *licht = "/sys/class/graphics/fb0/device/panel/backlight_level";

static int licht_lesen(void) /* "Dimming(1)" -> 1 */
{
	char v[40], *k;
	return read_file(licht, v, sizeof v) == 0 && (k = strchr(v, '(')) ? atoi(k + 1) : -1;
}

static void licht_takt(void)
{
	if (es.hell < 0 || !radio_an || licht_lesen() == es.hell) return;
	int fd = open(licht, O_WRONLY);
	if (fd < 0) return;
	char c = (char)('0' + es.hell);
	if (write(fd, &c, 1) < 0) protokoll('s', "Helligkeit: Schreibfehler");
	close(fd);
}

/*
 * Kuhschwanzfilter (RBJ Cookbook) für die beiden Biquads des TLV320AIC3x:
 * H(z) = (N0 + 2*N1/z + N2/z²) / (32768 - 2*D1/z - D2/z²). Anhebungen werden als Absenkung des Rests gerechnet,
 * damit nichts übersteuert.
 */
static void shelf(double db, double f0, int hoch, int *n, int *d)
{
	double A = pow(10, db / 40), w = 2 * M_PI * f0 / 48000, c = cos(w), al = sin(w) / 2 * M_SQRT2, q = 2 * sqrt(A) * al, s = hoch ? -1 : 1;
	double a0 = A + 1 + s * (A - 1) * c + q;
	double b[3] = { A * (A + 1 - s * (A - 1) * c + q), 2 * s * A * (A - 1 - s * (A + 1) * c), A * (A + 1 - s * (A - 1) * c - q) };
	double a1 = -2 * s * (A - 1 + s * (A + 1) * c), a2 = A + 1 + s * (A - 1) * c - q;
	double g = db > 0 ? pow(10, db / 20) : 1;
	for (int i = 0; i < 3; i++) {
		double x = b[i] / a0 / g * (i == 1 ? 0.5 : 1) * 32767;
		n[i] = (int)lrint(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
	}
	d[0] = (int)lrint(-a1 / a0 / 2 * 32767);
	d[1] = (int)lrint(-a2 / a0 * 32767);
}

static void klang_takt(void)
{
	static const char *rn[10] = { "N0", "N1", "N2", "D1", "D2", "N3", "N4", "N5", "D4", "D5" };
	static int angefasst;
	int k[10], w[2], aus[2] = { 0, 0 }, an[2] = { 1, 1 }, flach = !es.bass && !es.hoehen;
	if (!klang_neu || !radio_an || (!nur_test && ms_jetzt() < klang_ab)) return;
	klang_neu = 0;
	if (flach && !angefasst) return; /* nie verstellt: Werkseinstellung unberührt lassen */
	angefasst = 1;
	regler("EQ", 1, aus);
	if (flach) return;
	shelf(es.bass, 200, 0, k, k + 3);
	shelf(es.hoehen, 4000, 1, k + 5, k + 8);
	int ok = 1;
	for (int i = 0; i < 10; i++) { w[0] = w[1] = k[i]; if (regler(rn[i], 1, w) < 0) ok = 0; }
	if (!ok || regler("EQ", 1, an) < 0) protokoll('s', "Klang ließ sich nicht einstellen");
}

/* ---------- Systemdaten ---------- */

static void flash_json(struct out *o, const char *p, int erste)
{
	struct statfs s;
	if (statfs(p, &s) < 0) return;
	put(o, "%s{\"ort\":\"%s\",\"kb\":%ld,\"frei\":%ld}", erste ? "" : ",", p,
	    (long)((long long)s.f_blocks * s.f_bsize / 1024), (long)((long long)s.f_bavail * s.f_bsize / 1024));
}

static void system_json(struct out *o)
{
	static const char *dienst[] = { "yd3app", "radiod", "telnetd", "supplicant", "udhcpc" };
	char v[2048], p[300], *z;
	int da[5] = { 0 };
	struct utsname u;
	uname(&u);
	put(o, "{\"kernel\":\"%s\",\"flash\":[", u.release);
	flash_json(o, "/", 1); flash_json(o, "/yd3", 0); flash_json(o, "/root", 0); flash_json(o, "/yd3/data", 0); flash_json(o, "/tmp", 0);
	put(o, "],\"dienste\":{");
	DIR *d = opendir("/proc");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
		snprintf(p, sizeof p, "/proc/%s/stat", e->d_name);
		if (read_file(p, v, 200) < 0 || !(z = strchr(v, '('))) continue;
		for (int i = 0; i < 5; i++) {
			size_t l = strlen(dienst[i]);
			if (!strncmp(z + 1, dienst[i], l) && z[l + 1] == ')') da[i]++;
		}
	}
	if (d) closedir(d);
	for (int i = 0; i < 5; i++) put(o, "%s\"%s\":%d", i ? "," : "", dienst[i], da[i]);
	put(o, "},\"wlan\":{");
	int sig = 0;
	read_file("/proc/net/wireless", v, sizeof v);
	if ((z = strstr(v, "wifi0:"))) sscanf(z + 6, "%*s %*s %d", &sig);
	put(o, "\"dbm\":%d,\"ssid\":", sig);
	char ssid[33];
	wlan_aktuell(ssid);
	put_jstr(o, ssid, 32, 0);
	put(o, ",\"mac\":\"");
	const char *ifn = netz_modus == NETZ_KABEL ? "eth0:" : "wifi0:";
	read_file(netz_modus == NETZ_KABEL ? "/sys/class/net/eth0/address" : "/sys/class/net/wifi0/address", v, 20);
	put(o, "%s\"},\"daten\":{", v);
	unsigned long long rx = 0, tx = 0;
	read_file("/proc/net/dev", v, sizeof v);
	if ((z = strstr(v, ifn))) sscanf(z + strlen(ifn), "%llu %*s %*s %*s %*s %*s %*s %*s %llu", &rx, &tx);
	put(o, "\"empfangen\":%llu,\"gesendet\":%llu}}", rx, tx);
}

/* Kernelprotokoll (letzte 16 KB) als Text; Länge */
static int kernel_text(char *b, int n)
{
	int k = nur_test ? snprintf(b, (size_t)n, "Testkernel\n") : klogctl(3, b, n);
	return k < 0 ? 0 : k;
}

/* ---------- App-Update aus dem Browser ---------- */

#define APP_MAX (2 * 1024 * 1024)
static const char *app_skript = "/yd3/zusatz/app-update.sh";
static const char *app_quelle; /* diese Datei liefert /api/app-datei an app-update.sh */
static int port = 80;
static pid_t app_pid;
static int upload_an;
static char app_text[200] = "";

static void app_pfad(char *p, size_t n, const char *name) { pfad(p, n, ablage, name); }

static int md5_teil(const char *p, long max, char *hex) /* max < 0: ganze Datei */
{
	struct md5 m = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0, {0} };
	unsigned char b[4096], t[128];
	unsigned long long l = 0;
	size_t r = 0;
	ssize_t k;
	int fd = open(p, O_RDONLY);
	if (fd < 0) return -1;
	while ((k = read(fd, b + r, max >= 0 && (unsigned long long)max - l < sizeof b - r ? (size_t)((unsigned long long)max - l) : sizeof b - r)) > 0) {
		size_t i = 0;
		l += (unsigned long long)k;
		r += (size_t)k;
		for (; i + 64 <= r; i += 64) md5_block(&m, b + i);
		memmove(b, b + i, r - i);
		r -= i;
	}
	close(fd);
	memset(t, 0, sizeof t);
	memcpy(t, b, r);
	t[r] = 0x80;
	size_t tl = r + 9 <= 64 ? 64 : 128;
	for (int i = 0; i < 8; i++) t[tl - 8 + (size_t)i] = (unsigned char)(l * 8 >> (8 * i));
	md5_block(&m, t);
	if (tl == 128) md5_block(&m, t + 64);
	unsigned v[4] = { m.a, m.b, m.c, m.d };
	for (int i = 0; i < 16; i++) sprintf(hex + 2 * i, "%02x", (v[i / 4] >> (8 * (i % 4))) & 0xff);
	return 0;
}

static int md5_datei(const char *p, char *hex) { return md5_teil(p, -1, hex); }

/* startet app-update.sh (Probelauf auf 8081, dann Austausch); die laufende Fassung bleibt als radiod.alt liegen */
static int app_einspielen(const char *datei, const char **grund)
{
	static char q[160];
	char md5[33], kopf[20] = "", befehl[900], jetzt[160], alt[160], erg[160];
	app_pfad(q, sizeof q, datei);
	*grund = "Keine solche Fassung vorhanden";
	int fd = open(q, O_RDONLY);
	if (fd < 0) return -2;
	ssize_t k = read(fd, kopf, sizeof kopf);
	close(fd);
	*grund = "Das ist kein radiod-Programm für dieses Radio";
	if (k < 20 || memcmp(kopf, "\177ELF\1\1", 6) || kopf[18] != 40) return -2; /* 32 Bit, little endian, ARM */
	*grund = "Update läuft bereits";
	if (app_pid) return -2;
	*grund = "Bitte erst zurück auf UKW schalten, dann das Update starten";
	if (inet_aktiv() || nav_an()) return -2;
	namen_ende(1);
	*grund = "Fehler beim Starten des Updates";
	if (md5_datei(q, md5) < 0) return -1;
	app_quelle = q;
	app_pfad(jetzt, sizeof jetzt, "radiod");
	app_pfad(alt, sizeof alt, "radiod.alt");
	app_pfad(erg, sizeof erg, "app-ergebnis");
	unlink(erg);
	/* die Sicherung erst neben die Quelle legen: beim Zurückgehen ist die Quelle selbst radiod.alt */
	snprintf(befehl, sizeof befehl, "[ -f %s ] && cp %s %s.tmp; sh %s http://127.0.0.1:%d/api/app-datei %s >%s 2>&1; [ -f %s.tmp ] && grep -q ^ok %s && mv %s.tmp %s; rm -f %s.tmp; (cat %s/app-verlauf; echo \"$(date +%%s) %.8s $(head -n1 %s)\") 2>/dev/null | tail -n 10 >/tmp/app-v && cp /tmp/app-v %s/app-verlauf; sync",
		jetzt, jetzt, alt, app_skript, port, md5, erg, alt, erg, alt, alt, alt, ablage, md5, erg, ablage);
	if ((size_t)strlen(befehl) >= sizeof befehl - 1) return -1;
	app_pid = fork();
	if (app_pid < 0) { app_pid = 0; return -1; }
	if (!app_pid) { for (int i = 3; i < 64; i++) close(i); setsid(); signal(SIGHUP, SIG_IGN); execl("/bin/sh", "sh", "-c", befehl, (char *)0); _exit(1); }
	strcpy(app_text, "läuft");
	protokoll('s', "App-Update gestartet (%.8s)", md5);
	return 0;
}

static void app_takt(void)
{
	char p[160];
	int s;
	if (!app_pid || waitpid(app_pid, &s, WNOHANG) != app_pid) return;
	app_pid = 0;
	app_pfad(p, sizeof p, "app-ergebnis");
	read_file(p, app_text, sizeof app_text);
	protokoll('s', "Update: %.70s", app_text);
}

static void app_json(struct out *o)
{
	char p[160];
	app_pfad(p, sizeof p, "radiod.alt");
	put(o, "{\"version\":\"" VERSION "\",\"laeuft\":%s,\"vorige\":%s,\"ergebnis\":", app_pid ? "true" : "false", access(p, F_OK) ? "false" : "true");
	put_jstr(o, app_text, sizeof app_text, 0);
	char v[1200];
	app_pfad(p, sizeof p, "app-verlauf");
	read_file(p, v, sizeof v);
	put(o, ",\"verlauf\":[");
	int n = 0;
	for (char *z = strtok(v, "\n"); z; z = strtok(0, "\n")) { put(o, n++ ? "," : ""); put_jstr(o, z, 200, 0); }
	put(o, "]}");
}

#include "internet.h"
#include "titel.h"
#include "lauf.h"
#include "fern.h"
#include "lieder.h"
#include "tmc.h"
#include "firmware.h"
#include "name.h"
#include "netz.h"

static int nav_pid_an(void) { return nav.pid > 0; }
static int such_wartet(void) { return nav.danach == D_SUCHE && nav_an(); }
static int kanal_ziel(int k) { return nav.danach == D_KANAL && nav_an() ? nav.kanal : nam.an ? such_kanal : k; }

/* ---------- gemeinsamer Takt (alle 0,5 s) und Statusteil ---------- */

static int uhr_gleich; /* neue Adresse: Uhr bald prüfen */
static void netz_takt(void)
{
	static unsigned alt;
	unsigned ip = eigene_ip();
	const char *n = netz_modus == NETZ_KABEL ? "LAN" : "WLAN";
	if (ip == alt) return;
	alt = ip;
	uhr_gleich = ip != 0;
	if (ip) protokoll('n', "%s: %u.%u.%u.%u", n, ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
	else protokoll('n', "%s: keine Adresse", n);
}

/*
 * Uhr gegenprüfen: yd3app stellt sie nach dem Start per NTP. Am 24.12.26 stand sie danach zweimal auf Juni 2035, vermutlich
 * wegen eines falsch gehenden Servers. radiod fragt deshalb 45 s nach dem Start und dann alle 6 h time.nist.gov (Port 37).
 */
static void uhr_takt(void)
{
	static pid_t kind;
	static long long ab, start;
	static long vorher;
	int st;
	if (nur_test) return;
	if (!ab) ab = ms_jetzt() + 45000;
	if (uhr_gleich && !kind) { uhr_gleich = 0; if (time(0) < UHR_MIN && ab > ms_jetzt() + 5000) ab = ms_jetzt() + 5000; }
	if (kind) {
		pid_t w = waitpid(kind, &st, WNOHANG);
		if (!w) return;
		kind = 0;
		int e = w > 0 && WIFEXITED(st) ? WEXITSTATUS(st) : 1;
		ab = ms_jetzt() + (e == 0 || e == 10 ? 6 * 3600000LL : time(0) < UHR_MIN ? 20000 : 120000);
		if (e != 10) return;
		long sprung = vorher + (long)((ms_jetzt() - start) / 1000) - (long)time(0);
		if (vorher >= UHR_MIN) lied_zeit(sprung);
		protokoll('s', "Uhr berichtigt");
		return;
	}
	if (ms_jetzt() < ab || !eigene_ip() || sperre_aktiv || nav_an()) return;
	vorher = (long)time(0);
	start = ms_jetzt();
	pid_t c = fork();
	if (!c) {
		unsigned char b[4];
		for (int i = 3; i < 64; i++) close(i);
		signal(SIGALRM, SIG_DFL);
		alarm(30);
		int f = q_verbinden("time.nist.gov", "37"), n = 0, r;
		while (f >= 0 && n < 4 && (r = (int)recv(f, b + n, (size_t)(4 - n), 0)) > 0) n += r;
		if (n < 4) _exit(1);
		long long t = ((long long)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]) - 2208988800LL, d = t - time(0);
		if (t < UHR_MIN || t >= UHR_MAX) _exit(1);
		if (d > -60 && d < 60) _exit(0);
		struct timeval tv = { (time_t)t, 0 };
		_exit(settimeofday(&tv, 0) ? 1 : 10);
	}
	if (c > 0) kind = c;
	else ab = ms_jetzt() + 120000;
}

static void geraet_takt(void)
{
	such_takt();
	strom_messen();
	if (sperr_fd >= 0 && !laut_pid) sperre_lesen();
	fern_takt();
	gruppen_takt(in.an || such_an || !radio_an || nav_an());
	laut_takt();
	uk_takt();
	ds_takt();
	stumm_takt();
	zuletzt_takt();
	zeit_takt();
	uhr_takt();
	licht_takt();
	klang_takt();
	netz_takt();
	app_takt();
	fw_takt();
	inet_takt();
	lf_takt();
	if (!lf.kind) tz_takt(); /* immer nur einer greift auf yd3app zu */
	rds_takt(in.an || such_an || !radio_an || nav_an());
	namen_takt();
	if (!nam.an) lied_takt();
}

static void geraet_status(struct out *o)
{
	long long t = ms_jetzt();
	put(o, ",\"an\":%s,\"laut\":%d,\"laut_max\":%d,\"suche\":%s,\"timer_s\":%ld,\"tastensperre\":%s,\"fernsperre\":%s,\"stumm\":%s,\"zuletzt\":[", radio_an ? "true" : "false",
	    laut_soll(), es.vmax, such_an || such_wartet() ? "true" : "false", timer_bis > t ? (long)((timer_bis - t) / 1000) : 0L, sperr_fd >= 0 ? "true" : "false",
	    sperr_fd >= 0 && fern.sperre ? "true" : "false", stumm_hw ? "true" : "false");
	for (int i = 0; i < zuletzt_n; i++) {
		put(o, "%s{\"kanal\":%d,\"uhr\":%ld,\"rds\":", i ? "," : "", zuletzt[i].kanal, zuletzt[i].uhr);
		put_jstr(o, sname_von(zuletzt[i].kanal), AZ_NAME, 0);
		put(o, "}");
	}
	put(o, "],\"durchsage\":{\"laeuft\":%s,\"angehoben\":%s}", durchsage_jetzt() ? "true" : "false", ds.vorher >= 0 ? "true" : "false");
	inet_status(o);
}

/* POST-Befehle; -3 = nicht zuständig */
static int geraet_post(const char *path, const char *rumpf, const char **g)
{
	long w;
	*g = "ungültig";
	if (!strcmp(path, "/api/einstellungen")) return es_post(rumpf);
	if (zahl(path, "/api/laut?v=", &w) == 0) { *g = cinch() ? "Am Cinch-Ausgang ist die Lautstärke fest" : "Radio ist aus oder sucht gerade"; return w <= 32 ? laut_setzen((int)w) : -2; }
	if (zahl(path, "/api/stumm?an=", &w) == 0) { *g = cinch() ? "Am Cinch-Ausgang ist die Lautstärke fest" : "Radio ist aus oder sucht gerade"; return w <= 1 ? stumm((int)w) : -2; }
	if (zahl(path, "/api/strom?an=", &w) == 0) { *g = "bitte kurz warten"; return w <= 1 ? strom((int)w) : -2; }
	if (zahl(path, "/api/timer?min=", &w) == 0) {
		if (w > 240) return -2;
		timer_bis = w ? ms_jetzt() + w * 60000 : 0;
		protokoll('s', w ? "Einschlaf-Timer: %ld min" : "Einschlaf-Timer aus", w);
		return 0;
	}
	if (zahl(path, "/api/tastensperre?an=", &w) == 0) { if (w > 2) return -2; fern.sperre = w == 2; return tastensperre(w > 0); } /* 2: auch die Fernbedienung */
	if (zahl(path, "/api/uhrformat?h=", &w) == 0) return uhrformat_post((int)w);
	if (zahl(path, "/api/lauter?um=", &w) == 0 || zahl(path, "/api/leiser?um=", &w) == 0) {
		*g = cinch() ? "Am Cinch-Ausgang ist die Lautstärke fest" : "Radio ist aus oder sucht gerade";
		return w <= 32 ? laut_setzen(laut_soll() + (path[6] == 'a' ? (int)w : -(int)w)) : -2; /* lAuter / lEiser */
	}
	if (zahl(path, "/api/favorit?nr=", &w) == 0) {
		struct favorit v[FAV_MAX];
		*g = "diesen Favoriten gibt es nicht";
		if (such_an || w < 1 || w > fav_lesen(v)) return -2;
		namen_ende(0);
		return kanal_setzen(v[w - 1].kanal);
	}
	if (!strcmp(path, "/api/suchlauf")) { *g = "Radio ist aus oder beschäftigt"; return suchlauf(); }
	if (!strcmp(path, "/api/suchlauf/abbrechen")) { namen_ende(1); return 0; }
	if (!strcmp(path, "/api/lieder/leeren")) { lied_n = 0; lied_neu_da = 1; lied_sichern(); return 0; }
	if (!strcmp(path, "/api/internet")) return iliste_post(rumpf, g);
	if (zahl(path, "/api/internet/spielen?nr=", &w) == 0) { namen_ende(1); return inet_spielen(w > INET_MAX ? 0 : (int)w, g); }
	if (!strcmp(path, "/api/internet/stopp")) { inet_stopp(); in.fehler[0] = 0; return 0; }
	if (!strcmp(path, "/api/neustart")) return neustart();
	if (!strcmp(path, "/api/name")) return name_post(rumpf, g);
	if (!strcmp(path, "/api/passwort")) return passwort_post(rumpf, g);
	if (!strcmp(path, "/api/startbild")) return start_post(rumpf, g);
	if (!strcmp(path, "/api/protokoll/leeren")) { prot_n = 0; return 0; }
	if (!strcmp(path, "/api/firmware/installieren")) return fw_installieren(g);
	if (!strcmp(path, "/api/firmware/verwerfen")) { *g = "Gerade beschäftigt"; if (fw_pid || fw_laedt || wlan_neustart) return -2; fw_weg(); return 0; }
	if (!strcmp(path, "/api/app/vorige")) return app_einspielen("radiod.alt", g);
	return -3;
}

static int geraet_get(const char *path, struct out *o)
{
	static const struct { const char *p; void (*f)(struct out *); } t[] = { { "/api/einstellungen", es_json }, { "/api/suchlauf", such_json },
		{ "/api/protokoll", protokoll_json }, { "/api/system", system_json }, { "/api/app", app_json }, { "/api/internet", iliste_json },
		{ "/api/antenne", antenne_json }, { "/api/lieder", lied_json },
		{ "/api/verkehr", tmc_json }, { "/api/firmware", fw_json }, { "/api/start", start_json } };
	o->n = 0;
	for (size_t i = 0; i < sizeof t / sizeof *t; i++) if (!strcmp(path, t[i].p)) { t[i].f(o); return 0; }
	return -1;
}

static void geraet_init(void)
{
	char v[64], p[160];
	/* Probelauf von app-update.sh: neben der laufenden Fassung keine Tasten drücken und nichts regeln */
	probelauf = nur_test && !strcmp(ablage, "/root/zusatz");
	es_laden();
	ds_init();
	tmc_init();
	fw_init();
	inet_init();
	rds_init();
	tz_init();
	lf_init();
	fern_init();
	lied_laden();
	name_laden();
	app_pfad(p, sizeof p, "app-ergebnis");
	read_file(p, app_text, sizeof app_text);
	read_file("/proc/uptime", v, sizeof v);
	/* beim Hochfahren schaltet yd3app Endstufe und WLAN erst nach und nach ein */
	strom_ruhe = klang_ab = nur_test ? 0 : started + (atol(v) < 90 ? 45000 : 3000);
	start_offen = !nur_test && atol(v) < 90; /* nur nach echtem Hochfahren, nicht nach einem App-Update */
	protokoll('s', "%s gestartet, Radio läuft seit %ld s", VERSION, atol(v));
	if (!nur_test) tunerfix_melden("/tmp/tunerfix", "/root/zusatz/haenger.log");
}
