/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * wlan.h – WLAN-Verwaltung für radiod (Teil von radiod.c)
 *
 * yd3app hält seine Profile in WifiSTAProfile.conf (17 Plätze [Profile_0..16], Zeilen "Name = Wert",
 * Wert roh ohne Maskierung, SSID in Anführungszeichen, PreShareKey im Klartext) und schreibt die Datei
 * im Betrieb selbst neu. Deshalb wird jede Änderung bei gestopptem yd3app gemacht, danach Neustart.
 * Rückfall: Hat wifi0 WLAN_FRIST_MS nach dem Start keine Adresse, kommen die alten Dateien zurück.
 * Schlüssel werden nie ausgegeben.
 */
#include <linux/types.h>
#include <linux/wireless.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define WLAN_PROFILE 17
#define WLAN_MAX 24576
#ifdef WLAN_FRIST_KURZ /* nur Test */
#define WLAN_FRIST_MS 3000
#else
#define WLAN_FRIST_MS 240000
#endif
static const char *wlandir = "/yd3/data/Settings";
static const char *ablage = "/root/zusatz";
static const char *iwlist = "/sbin/iwlist";
static const char *scandatei = "/tmp/radiod-scan";
static pid_t scan_pid;
static long long scan_seit;
static int wlan_probe, wlan_neustart;

enum { W_SPEICHERN = 1, W_LOESCHEN, W_VERBINDEN, W_ZURUECK };
struct auftrag { int art, nr, verbinden; char ssid[33], psk[64]; };

static void pfad(char *p, size_t n, const char *dir, const char *name) { snprintf(p, n, "%s/%s", dir, name); }

/* ganze Datei lesen; Länge oder -1 (auch wenn sie nicht in den Puffer passt) */
static int lies_ganz(const char *p, char *b, size_t n)
{
	int fd = open(p, O_RDONLY);
	size_t l = 0;
	ssize_t k = 0;
	if (fd < 0) return -1;
	while (l < n - 1 && (k = read(fd, b + l, n - 1 - l)) > 0) l += (size_t)k;
	close(fd);
	if (k < 0 || l >= n - 1) return -1;
	b[l] = 0;
	return (int)l;
}

/* über Zwischendatei schreiben, damit nie eine halbe Datei liegen bleibt */
static int schreib_ganz(const char *p, const char *b, size_t n)
{
	char t[200];
	snprintf(t, sizeof t, "%s.neu", p);
	int fd = open(t, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) return -1;
	int ok = write(fd, b, n) == (ssize_t)n && fsync(fd) == 0;
	close(fd);
	if (!ok || rename(t, p) < 0) { unlink(t); return -1; }
	return 0;
}

static int kopiere(const char *von, const char *nach)
{
	static char b[WLAN_MAX];
	int n = lies_ganz(von, b, sizeof b);
	return n < 0 ? -1 : schreib_ganz(nach, b, (size_t)n);
}

/* Inhalt von [Profile_nr]: Zeiger auf die Zeile nach der Kopfzeile, *ende = nächste Sektion/Dateiende */
static char *sektion(char *b, int nr, char **ende)
{
	char k[24];
	size_t n = (size_t)snprintf(k, sizeof k, "[Profile_%d]", nr);
	for (char *z = b; *z; ) {
		char *e = strchr(z, '\n');
		if (!strncmp(z, k, n) && (z[n] == '\n' || z[n] == '\r' || !z[n])) {
			char *a = e ? e + 1 : z + strlen(z);
			for (z = a; *z && *z != '['; z = e + 1)
				if (!(e = strchr(z, '\n'))) { z += strlen(z); break; }
			*ende = z;
			return a;
		}
		if (!e) break;
		z = e + 1;
	}
	return 0;
}

/* Wert zu "name = wert" zwischen a und e; 0 bei Erfolg */
static int wert(const char *a, const char *e, const char *name, char *out, size_t n)
{
	size_t l = strlen(name);
	while (a < e) {
		const char *z = memchr(a, '\n', (size_t)(e - a));
		if (!z) z = e;
		if ((size_t)(z - a) > l && !strncmp(a, name, l) && (a[l] == ' ' || a[l] == '=')) {
			const char *w = memchr(a, '=', (size_t)(z - a));
			if (!w) return -1;
			for (w++; w < z && *w == ' '; w++) ;
			const char *x = z;
			while (x > w && (x[-1] == ' ' || x[-1] == '\r')) x--;
			size_t k = (size_t)(x - w) < n - 1 ? (size_t)(x - w) : n - 1;
			memcpy(out, w, k);
			out[k] = 0;
			return 0;
		}
		a = z + 1;
	}
	return -1;
}

static int profil_ssid(char *b, int nr, char *out, size_t n)
{
	char *e, *a = sektion(b, nr, &e);
	size_t l;
	if (!a || wert(a, e, "SSID", out, n) < 0) return -1;
	l = strlen(out);
	if (l >= 2 && out[0] == '"' && out[l - 1] == '"') { memmove(out, out + 1, l - 2); out[l - 2] = 0; }
	return out[0] ? 0 : -1;
}

/* Abschnitt a..e in b durch neu ersetzen */
static int ersetze(char *b, size_t max, char *a, char *e, const char *neu)
{
	size_t l = strlen(neu), rest = strlen(e) + 1;
	if ((size_t)(a - b) + l + rest > max) return -1;
	memmove(a + l, e, rest);
	memcpy(a, neu, l);
	return 0;
}

static int setze_wert(char *b, size_t max, char *a, char *e, const char *name, const char *w)
{
	size_t l = strlen(name);
	char z[80];
	snprintf(z, sizeof z, "%s = %s\n", name, w);
	while (a < e) {
		char *n = memchr(a, '\n', (size_t)(e - a));
		n = n ? n + 1 : e;
		if (!strncmp(a, name, l) && (a[l] == ' ' || a[l] == '=')) return ersetze(b, max, a, n, z);
		a = n;
	}
	return -1;
}

/* freier Platz oder der mit gleicher SSID; -1 = alles belegt */
static int platz_fuer(char *b, const char *ssid)
{
	char s[64], *e;
	int frei = -1;
	for (int i = 0; i < WLAN_PROFILE; i++) {
		if (profil_ssid(b, i, s, sizeof s) == 0) { if (!strcmp(s, ssid)) return i; }
		else if (frei < 0 && sektion(b, i, &e)) frei = i;
	}
	return frei;
}

/* Profil nr nach vorn stellen: höchste AliveTime (16 = zuletzt verbunden) */
static int bevorzuge(char *b, size_t max, int nr)
{
	char s[64], *a, *e;
	for (int i = 0; i < WLAN_PROFILE; i++) {
		if (profil_ssid(b, i, s, sizeof s) < 0 || !(a = sektion(b, i, &e))) continue;
		if (wert(a, e, "AliveTime", s, sizeof s) < 0) continue;
		if (i == nr) { if (setze_wert(b, max, a, e, "AliveTime", "16") < 0) return -1; }
		else if (atoi(s) >= 16 && setze_wert(b, max, a, e, "AliveTime", "15") < 0) return -1;
	}
	return 0;
}

/* Änderung im Puffer; Rückgabe Profilnummer oder -1 */
static int wlan_aendern(char *b, size_t max, const struct auftrag *w)
{
	char *a, *e, neu[768];
	int nr = w->nr;
	if (w->art == W_SPEICHERN) {
		if ((nr = platz_fuer(b, w->ssid)) < 0 || !(a = sektion(b, nr, &e))) return -1;
		snprintf(neu, sizeof neu,
			"%sAliveTime = 15\nAuthType = 0\nChannel = 0\nDHCP = 1\nDNS2 = 127.0.0.1\nDefaultGateway = 127.0.0.1\n"
			"DomainNameServer = 127.0.0.1\nEncryType = %d\nIPAddress = 127.0.0.1\nMAC = 00:00:00:00:00:00\n"
			"NetworkMask = 255.255.255.0\nOperationMode = 0\nPowerSaveMode = 1\nPreShareKey = %s\nRate = 0\n"
			"SSID = \"%s\"\nWepKeyIndex = 0\nWepKeyValue = \nWepKeyValue2 = \nWepKeyValue3 = \nWepKeyValue4 = \n"
			"activeBrowser = 0\n", a > b && a[-1] != '\n' ? "\n" : "", w->psk[0] ? 8 : 0, w->psk, w->ssid);
		if (ersetze(b, max, a, e, neu) < 0) return -1;
		if (w->verbinden && bevorzuge(b, max, nr) < 0) return -1;
	} else if (!(a = sektion(b, nr, &e))) {
		return -1;
	} else if (w->art == W_LOESCHEN) {
		if (ersetze(b, max, a, e, "") < 0) return -1;
	} else if (bevorzuge(b, max, nr) < 0) {
		return -1;
	}
	return nr;
}

/* Kindprozess: yd3app anhalten, Dateien ändern, neu starten. Kehrt nicht zurück. */
static void wlan_ausfuehren(const struct auftrag *w)
{
	static char b[WLAN_MAX];
	char prof[160], cond[160], aprof[160], acond[160], marke[160], c[128];
	int ok = 0, nr = -1;
	pfad(prof, sizeof prof, wlandir, "WifiSTAProfile.conf");
	pfad(cond, sizeof cond, wlandir, "WifiCondition.conf");
	pfad(aprof, sizeof aprof, ablage, "wlan-alt-profile.conf");
	pfad(acond, sizeof acond, ablage, "wlan-alt-condition.conf");
	pfad(marke, sizeof marke, ablage, "wlan-probe");
	setsid();
	if (!nur_test) { sleep(1); if (system("killall -9 yd3app >/dev/null 2>&1") == -1) _exit(1); sleep(1); }
	if (w->art == W_ZURUECK) {
		unlink(marke); /* zuerst: keine Neustart-Schleife */
		ok = kopiere(aprof, prof) == 0 && kopiere(acond, cond) == 0;
	} else if (kopiere(prof, aprof) == 0 && kopiere(cond, acond) == 0 &&
	           lies_ganz(prof, b, sizeof b) >= 0 && (nr = wlan_aendern(b, sizeof b, w)) >= 0 &&
	           schreib_ganz(marke, "1\n", 2) == 0 && schreib_ganz(prof, b, strlen(b)) == 0) {
		ok = 1;
		if (w->art == W_VERBINDEN || w->verbinden) {
			int k = snprintf(c, sizeof c, "[wifiprofile_index]\nRecoveryTimes = 0\nactive_wifiprofile = %d\n"
				"last_wifiprofile = %d\n", nr, nr);
			ok = schreib_ganz(cond, c, (size_t)k) == 0;
		}
	}
	sync();
	if (!nur_test) execl("/sbin/reboot", "reboot", (char *)0);
	_exit(ok ? 0 : 1);
}

static int wlan_starten(const struct auftrag *w)
{
	pid_t p;
	mkdir(ablage, 0755);
	if (wlan_neustart || (p = fork()) < 0) return -1;
	if (!p) {
		for (int i = 3; i < 64; i++) close(i);
		wlan_ausfuehren(w);
	}
	if (nur_test) { int s; waitpid(p, &s, 0); return WIFEXITED(s) && !WEXITSTATUS(s) ? 0 : -1; }
	wlan_neustart = 1;
	return 0;
}

static void wlan_init(void)
{
	char m[160];
	pfad(m, sizeof m, ablage, "wlan-probe");
	wlan_probe = access(m, F_OK) == 0;
}

/* alle 3 s: Suche einsammeln, nach einer Änderung auf Verbindung warten */
static void wlan_takt(void)
{
	char a[80];
	int st;
	if (scan_pid > 0) {
		pid_t p = waitpid(scan_pid, &st, WNOHANG);
		if (p == 0 && ms_jetzt() - scan_seit > 30000) kill(scan_pid, SIGKILL);
		else if (p != 0) {
			snprintf(a, sizeof a, "%s.neu", scandatei);
			if (p > 0 && WIFEXITED(st) && !WEXITSTATUS(st)) rename(a, scandatei); else unlink(a);
			scan_pid = 0;
		}
	}
	/* im Kabelmodus ist WLAN aus: Probe aufheben bis zum nächsten Start ohne Kabel, sonst kämen die alten Daten zurück */
	if (wlan_probe && !wlan_neustart && netz_modus != NETZ_KABEL) {
		unsigned ip = wifi_netz_ip();
		if (ip && ip >> 16 != 0xa9fe && ip >> 24 != 127) {
			char m[160];
			pfad(m, sizeof m, ablage, "wlan-probe");
			unlink(m);
			wlan_probe = 0;
		} else if (ms_jetzt() - started > WLAN_FRIST_MS) {
			struct auftrag w = { .art = W_ZURUECK };
			wlan_probe = 0;
			wlan_starten(&w);
		}
	}
}

static int wlan_suche(void)
{
	char a[80];
	if (scan_pid > 0) return 0;
	snprintf(a, sizeof a, "%s.neu", scandatei);
	scan_seit = ms_jetzt();
	scan_pid = fork();
	if (scan_pid < 0) { scan_pid = 0; return -1; }
	if (!scan_pid) {
		int fd = open(a, O_WRONLY | O_CREAT | O_TRUNC, 0600);
		if (fd < 0 || dup2(fd, 1) < 0) _exit(1);
		for (int i = 3; i < 64; i++) close(i);
		execl(iwlist, "iwlist", "wifi0", "scan", (char *)0);
		_exit(1);
	}
	return 0;
}

static void wlan_aktuell(char *ssid) /* 33 Bytes */
{
	struct iwreq r;
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	memset(&r, 0, sizeof r);
	memset(ssid, 0, 33);
	strcpy(r.ifr_name, "wifi0");
	r.u.essid.pointer = ssid;
	r.u.essid.length = 32;
	if (s < 0 || ioctl(s, SIOCGIWESSID, &r) < 0) ssid[0] = 0;
	if (s >= 0) close(s);
}

#define NETZE 24
static void wlan_json(struct out *o)
{
	static char b[WLAN_MAX];
	static struct { char ssid[33]; int dbm, offen, wpa2; } n[NETZE];
	char p[160], s[64], z[256], ssid[33], *a, *e;
	int erst = 1, belegt = 0, anz = 0, cur = -1;
	wlan_aktuell(ssid);
	pfad(p, sizeof p, wlandir, "WifiSTAProfile.conf");
	if (lies_ganz(p, b, sizeof b) < 0) b[0] = 0;
	put(o, "{\"verbunden\":");
	put_jstr(o, ssid, 33, 0);
	put(o, ",\"probe\":%s,\"suche_laeuft\":%s,\"profile\":[", wlan_probe ? "true" : "false", scan_pid > 0 ? "true" : "false");
	for (int i = 0; i < WLAN_PROFILE; i++) {
		if (profil_ssid(b, i, s, sizeof s) < 0) continue;
		put(o, "%s{\"nr\":%d,\"ssid\":", erst ? "" : ",", i);
		put_jstr(o, s, sizeof s, 0);
		put(o, ",\"aktiv\":%s,\"offen\":%s}", !strcmp(s, ssid) ? "true" : "false",
		    (a = sektion(b, i, &e)) && wert(a, e, "EncryType", s, sizeof s) == 0 && atoi(s) == 0 ? "true" : "false");
		erst = 0;
		belegt++;
	}
	put(o, "],\"frei\":%d,\"netze\":[", WLAN_PROFILE - belegt);

	FILE *f = fopen(scandatei, "r");
	while (f && fgets(z, sizeof z, f)) {
		char *q;
		if (strstr(z, "Cell ") && strstr(z, "Address:")) {
			if (anz == NETZE) break;
			cur = anz++;
			memset(&n[cur], 0, sizeof n[cur]);
			n[cur].dbm = -100;
		}
		if (cur < 0) continue;
		if ((q = strstr(z, "ESSID:\""))) {
			char *x = strrchr(q += 7, '"');
			if (x && x >= q && x - q <= 32) { memcpy(n[cur].ssid, q, (size_t)(x - q)); n[cur].ssid[x - q] = 0; }
		} else if ((q = strstr(z, "Signal level="))) n[cur].dbm = atoi(q + 13);
		else if (strstr(z, "Encryption key:off")) n[cur].offen = 1;
		else if (strstr(z, "WPA2")) n[cur].wpa2 = 1;
	}
	if (f) fclose(f);
	erst = 1;
	for (int i = 0; i < anz; i++) {
		int doppelt = !n[i].ssid[0];
		/* gleiche SSID nur einmal, mit dem stärksten Signal */
		for (int j = 0; j < anz && !doppelt; j++)
			doppelt = j != i && !strcmp(n[i].ssid, n[j].ssid) && (n[j].dbm > n[i].dbm || (n[j].dbm == n[i].dbm && j < i));
		if (doppelt) continue;
		put(o, "%s{\"ssid\":", erst ? "" : ",");
		put_jstr(o, n[i].ssid, 33, 0);
		put(o, ",\"dbm\":%d,\"offen\":%s,\"geht\":%s}", n[i].dbm, n[i].offen ? "true" : "false",
		    n[i].offen || n[i].wpa2 ? "true" : "false");
		erst = 0;
	}
	put(o, "]}");
}

/* Feld aus application/x-www-form-urlencoded; Länge oder -1 (fehlt, zu lang, ungültig) */
static int feld(const char *k, const char *name, char *out, size_t n)
{
	size_t l = strlen(name), i = 0;
	while (k && !(strncmp(k, name, l) == 0 && k[l] == '=')) { k = strchr(k, '&'); if (k) k++; }
	if (!k) return -1;
	for (k += l + 1; *k && *k != '&'; k++) {
		unsigned c = (unsigned char)*k;
		if (c == '+') c = ' ';
		else if (c == '%') {
			char h[3] = { k[1], k[1] ? k[2] : 0, 0 }, *x;
			c = (unsigned)strtoul(h, &x, 16);
			if (x != h + 2 || h[0] == '+' || h[0] == '-' || h[0] == ' ' || !c) return -1;
			k += 2;
		}
		if (i >= n - 1) return -1;
		out[i++] = (char)c;
	}
	out[i] = 0;
	return (int)i;
}

/* POST /api/wlan/…: -2 ungültig, -1 Fehler, 0 ok; *grund = Klartext für die Seite */
static int wlan_post(const char *path, const char *k, const char **grund)
{
	static char b[WLAN_MAX];
	struct auftrag w;
	char p[160], v[8], s[64], ssid[33];
	int n;
	memset(&w, 0, sizeof w);
	*grund = "ungültige Anfrage";
	if (!strcmp(path, "/api/wlan/suche")) return wlan_suche();
	*grund = "Radio startet bereits neu";
	if (wlan_neustart) return -2;
	*grund = "WLAN-Datei nicht lesbar";
	pfad(p, sizeof p, wlandir, "WifiSTAProfile.conf");
	if (lies_ganz(p, b, sizeof b) < 0) return -1;
	if (!strcmp(path, "/api/wlan/speichern")) {
		w.art = W_SPEICHERN;
		*grund = "Netzname fehlt, ist zu lang (32 Bytes) oder enthält Steuerzeichen";
		if ((n = feld(k, "ssid", w.ssid, sizeof w.ssid)) < 1) return -2;
		for (int i = 0; i < n; i++) {
			unsigned char c = (unsigned char)w.ssid[i];
			int u = c >= 0x80 ? utf8_len((unsigned char *)w.ssid + i) : 1;
			if (c < 0x20 || c == 0x7f || !u) return -2;
			i += u - 1;
		}
		*grund = "Passwort: 8 bis 63 Zeichen ohne Umlaute, ohne Leerzeichen am Anfang oder Ende (leer = offenes Netz)";
		if ((n = feld(k, "psk", w.psk, sizeof w.psk)) < 0 || (n > 0 && n < 8)) return -2;
		for (int i = 0; i < n; i++) if (w.psk[i] < 0x20 || w.psk[i] > 0x7e) return -2;
		if (n && (w.psk[0] == ' ' || w.psk[n - 1] == ' ')) return -2;
		w.verbinden = feld(k, "verbinden", v, sizeof v) == 1 && v[0] == '1';
		*grund = "alle 17 Plätze belegt, bitte erst ein Netz löschen";
		if (platz_fuer(b, w.ssid) < 0) return -2;
	} else {
		w.art = !strcmp(path, "/api/wlan/loeschen") ? W_LOESCHEN : !strcmp(path, "/api/wlan/verbinden") ? W_VERBINDEN : 0;
		*grund = "Netz nicht gefunden";
		if (!w.art || feld(k, "nr", v, sizeof v) < 1 || v[0] < '0' || v[0] > '9') return -2;
		w.nr = atoi(v);
		/* SSID gegenprüfen: Die Plätze können sich seit dem Anzeigen verschoben haben */
		if (profil_ssid(b, w.nr, s, sizeof s) < 0 || feld(k, "ssid", w.ssid, sizeof w.ssid) < 1 || strcmp(s, w.ssid)) return -2;
		wlan_aktuell(ssid);
		*grund = "das verbundene Netz kann nicht gelöscht werden";
		if (w.art == W_LOESCHEN && !strcmp(s, ssid)) return -2;
	}
	*grund = "Speichern fehlgeschlagen";
	return wlan_starten(&w);
}
