/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * internet.h – Internetradio über den Originalmodus von yd3app (Teil von geraet.h), seit radiod 1.5. Am Gerät geprüft 23.12.26:
 *
 * - yd3app holt seine Senderlisten von wistron.vtuner.com. radiod überdeckt /etc/hosts und liefert die Listen selbst aus.
 *   Display, Tonweg und mplayer gehören damit ganz yd3app, nichts wird mehr übermalt.
 * - Als Adresse bekommt yd3app http://127.0.0.1/strom/<Kennung>. Dahinter reicht ein Kindprozess den Sender durch,
 *   liest dabei die Titel mit und verbindet nach Abrissen neu.
 * - Start und Stopp von der Webseite aus: ein Kindprozess drückt Tasten und prüft jeden Schritt (Balken unter dem
 *   Modus-Symbol, Abruf der Liste, Abruf des Stroms). Solange ein Start läuft, enthält die Favoritenliste nur den
 *   gewünschten Sender, "Rad drücken" trifft also immer.
 * - Bei einer toten Adresse bliebe yd3app ewig bei "Verbindung wird aufgebaut", deshalb geht es dann zurück auf UKW.
 */
#include <netdb.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/prctl.h>

#define INET_MAX 10 /* Liste muss samt URL-Kodierung in REQMAX passen */
#define INET_NAME 49
#define INET_URL 181
#define IN_MS(x) (nur_test ? (x) / 10 : (x))
struct isender { char name[INET_NAME], url[INET_URL]; };
static struct isender iliste[INET_MAX];
static int iliste_n;

static struct {
	int an, da, ende; /* da: es kommt Ton; ende: Ergebnis des letzten Durchreichers */
	pid_t pid;
	int fd, zn;
	long long weg, still; /* weg: Durchreicher beendet um; still: nach dem Start stand der Ton schon auf Internet */
	struct isender s;
	char titel[128], fehler[110], z[600];
} in = { .fd = -1 };

enum { N_NIX, N_UKW, N_INET };
enum { D_NIX, D_KANAL, D_SUCHE };
static struct { int wunsch, laeuft, danach, kanal; pid_t pid; long long nur_bis; struct isender s; } nav;
static struct zaehler { volatile int listen, stroeme; } *gz, gz_ersatz; /* vom Tastenprozess mitgelesen */

/* ---------- Senderliste: ABLAGE/internet, Zeilen "Name<TAB>Adresse" ---------- */

static const char *isender_pruefen(const char *name, const char *url)
{
	size_t l = strlen(url);
	if (!*name || strlen(name) >= INET_NAME) return "Name fehlt oder ist zu lang (höchstens 48 Bytes)";
	for (const char *u = name; *u; ) {
		unsigned char c = (unsigned char)*u;
		int s = c >= 0x80 ? utf8_len((const unsigned char *)u) : 1;
		if (c < 0x20 || c == 0x7f || !s) return "Name mit unzulässigen Zeichen";
		u += s;
	}
	if ((strncmp(url, "http://", 7) && strncmp(url, "https://", 8)) || l < 12) return "Die Adresse muss mit http:// oder https:// beginnen";
	if (l >= INET_URL) return "Adresse zu lang (höchstens 180 Zeichen)";
	for (const char *u = url; *u; u++) if (*u <= ' ' || *u >= 0x7f) return "Adresse mit unzulässigen Zeichen";
	size_t p = strcspn(url, "?#");
	if (p > 4 && (!strncasecmp(url + p - 4, ".m3u", 4) || !strncasecmp(url + p - 4, ".pls", 4) || !strncasecmp(url + p - 5, ".m3u8", 5)))
		return "Das ist eine Wiedergabeliste, gebraucht wird die direkte Adresse des Senders";
	return 0;
}

/* zerlegt l an Ort und Stelle; Anzahl oder -2 */
static int iliste_lesen(char *l, struct isender *v, const char **grund)
{
	int n = 0;
	for (char *z = l; z && *z; ) {
		char *e = strchr(z, '\n'), *t;
		if (e) *e = 0;
		if (*z) {
			*grund = "höchstens 10 Internetsender";
			if (n == INET_MAX) return -2;
			*grund = "Liste ungültig";
			if (!(t = strchr(z, '\t'))) return -2;
			*t++ = 0;
			const char *g = isender_pruefen(z, t);
			if (g) { *grund = g; return -2; }
			for (int i = 0; i < n; i++) if (!strcmp(v[i].url, t)) { *grund = "Sender doppelt in der Liste"; return -2; }
			strcpy(v[n].name, z);
			strcpy(v[n++].url, t);
		}
		z = e ? e + 1 : 0;
	}
	return n;
}

static char iliste_b[INET_MAX * (INET_NAME + INET_URL + 2) + 8];

static void iliste_laden(void)
{
	char p[160];
	const char *g;
	pfad(p, sizeof p, ablage, "internet");
	if (lies_ganz(p, iliste_b, sizeof iliste_b) < 0)
		strcpy(iliste_b, "Deutschlandfunk\thttp://st01.dlf.de/dlf/01/128/mp3/stream.mp3\n"
			"Deutschlandfunk Kultur\thttp://st02.dlf.de/dlf/02/128/mp3/stream.mp3\n");
	int n = iliste_lesen(iliste_b, iliste, &g);
	iliste_n = n < 0 ? 0 : n;
}

/* Tasten der Fernbedienung (11–20 = Internetsender 1–10) behalten ihren Sender, wenn die Liste umsortiert wird */
static void fern_umziehen(const struct isender *neu, int n)
{
	int w[ES_N], anders = 0;
	for (int i = 0; i < ES_N; i++) w[i] = *es_feld[i].w;
	for (int i = 12; i < 18; i++) {
		int alt = w[i] - 11, j = 0;
		if (alt < 0 || alt >= iliste_n) continue;
		while (j < n && strcmp(neu[j].url, iliste[alt].url)) j++;
		w[i] = j < n ? 11 + j : 0;
		if (j != alt) anders = 1;
	}
	if (anders && es_schreiben(w) == 0) for (int i = 12; i < 18; i++) *es_feld[i].w = w[i];
}

static int iliste_post(const char *k, const char **g)
{
	static struct isender neu[INET_MAX];
	char p[160];
	int n, l = 0;
	*g = "Liste ungültig oder zu lang";
	if (feld(k, "liste", iliste_b, sizeof iliste_b) < 0) return -2;
	if ((n = iliste_lesen(iliste_b, neu, g)) < 0) return -2;
	iliste_b[0] = 0;
	for (int i = 0; i < n; i++) l += snprintf(iliste_b + l, sizeof iliste_b - (size_t)l, "%s\t%s\n", neu[i].name, neu[i].url);
	*g = "Speichern fehlgeschlagen";
	mkdir(ablage, 0755);
	pfad(p, sizeof p, ablage, "internet");
	if (schreib_ganz(p, iliste_b, (size_t)l) < 0) return -1;
	fern_umziehen(neu, n);
	memcpy(iliste, neu, sizeof neu);
	iliste_n = n;
	return 0;
}

static void iliste_json(struct out *o)
{
	put(o, "{\"max\":%d,\"sender\":[", INET_MAX);
	for (int i = 0; i < iliste_n; i++) {
		put(o, "%s{\"name\":", i ? "," : "");
		put_jstr(o, iliste[i].name, INET_NAME, 0);
		put(o, ",\"url\":");
		put_jstr(o, iliste[i].url, INET_URL, 0);
		put(o, "}");
	}
	put(o, "]}");
}

/* ---------- vTuner-Nachbildung ---------- */

static unsigned kennung(const char *u) { unsigned h = 2166136261u; for (; *u; u++) h = (h ^ (unsigned char)*u) * 16777619u; return h; }

static void put_xml(struct out *o, const char *s)
{
	for (; *s; s++)
		if (*s == '&') put(o, "&amp;");
		else if (*s == '<') put(o, "&lt;");
		else if (*s == '>') put(o, "&gt;");
		else put(o, "%c", *s);
}

static void name_polster(const char *u, char *z, size_t n); /* titel.h */

static void vt_sender(struct out *o, const struct isender *s)
{
	char lang[INET_NAME + 300];
	name_polster(s->name, lang, sizeof lang);
	put(o, "<Item><ItemType>Station</ItemType><StationId>%u</StationId><StationName>", kennung(s->url) % 1000000);
	put_xml(o, lang);
	put(o, "</StationName><StationUrl>http://127.0.0.1/strom/%08x</StationUrl><StationDesc>Internet</StationDesc><Logo></Logo>"
		"<StationFormat>Internet</StationFormat><StationLocation>Internet</StationLocation><StationBandWidth>128</StationBandWidth>"
		"<StationMime>MP3</StationMime><Relia>5</Relia><Bookmark></Bookmark></Item>", kennung(s->url));
}

static int nur_einer(void) { return nav.nur_bis && ms_jetzt() < nav.nur_bis; }

/* Antwort auf /setupapp/… */
static void vtuner(const char *path, struct out *o)
{
	static const char *h = "http://wistron.vtuner.com/setupapp/Wistron/asp/browsexpa/navXML.asp?gofile=Sender";
	const char *t = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\" ?>\n<ListOfItems><ItemCount>%d</ItemCount>";
	o->n = 0;
	if (strcasestr(path, "token=0")) { put(o, "<EncryptedToken>3a3f5ac48a1dab4e</EncryptedToken>"); return; }
	if (strcasestr(path, "loginXML")) {
		put(o, t, 1);
		put(o, "<Item><ItemType>Dir</ItemType><Title>Meine Sender</Title><UrlDir>%s</UrlDir><UrlDirBackUp>%s</UrlDirBackUp></Item>", h, h);
	} else if (strcasestr(path, "/AFavXML")) put(o, t, 0);
	else {
		int fav = strcasestr(path, "/FavXML") != 0;
		if (fav && nur_einer()) { put(o, t, 1); vt_sender(o, &nav.s); }
		else { put(o, t, iliste_n); for (int i = 0; i < iliste_n; i++) vt_sender(o, &iliste[i]); }
		if (fav) gz->listen++;
	}
	put(o, "</ListOfItems>");
}

/* ---------- Durchreichen (Kindprozess) ---------- */

struct quelle { int fd, n, p; char b[4096]; };

static void melden(int r, char art, const char *t)
{
	char z[600];
	int n = snprintf(z, sizeof z, "%c%.560s", art, t);
	for (int i = 0; i < n; i++) if ((unsigned char)z[i] < 32) z[i] = ' ';
	z[n++] = '\n';
	if (write(r, z, (size_t)n) < 0) _exit(0); /* radiod ist weg */
}

/* wartet auf Daten; 1 da, 0 Zeit um oder Fehler. Hat der Abspieler aufgelegt, ist hier Schluss. */
static int q_warten(int q, int spieler, int ms)
{
	struct pollfd p[2] = { { q, POLLIN, 0 }, { spieler, POLLIN, 0 } };
	char b[64];
	long long bis = ms_jetzt() + ms;
	for (;;) {
		long long r = bis - ms_jetzt();
		if (r <= 0 || poll(p, 2, (int)r) <= 0) return 0;
		if (p[1].revents && recv(spieler, b, sizeof b, MSG_DONTWAIT) <= 0) _exit(0);
		if (p[0].revents) return 1;
	}
}

static int q_byte(struct quelle *q, int spieler)
{
	if (q->p >= q->n) {
		if (!q_warten(q->fd, spieler, IN_MS(10000))) return -1;
		q->n = (int)recv(q->fd, q->b, sizeof q->b, 0);
		q->p = 0;
		if (q->n <= 0) { q->n = 0; return -1; }
	}
	return (unsigned char)q->b[q->p++];
}

static int q_verbinden(const char *host, const char *port)
{
	struct addrinfo w, *a, *e;
	int f = -1;
	memset(&w, 0, sizeof w);
	w.ai_family = AF_INET;
	w.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, port, &w, &a)) return -1;
	for (e = a; e && f < 0; e = e->ai_next) {
		int g = 0;
		socklen_t l = sizeof g;
		if ((f = socket(AF_INET, SOCK_STREAM, 0)) < 0) break;
		fcntl(f, F_SETFL, O_NONBLOCK);
		struct pollfd p = { f, POLLOUT, 0 };
		if (connect(f, e->ai_addr, e->ai_addrlen) == 0 || (errno == EINPROGRESS && poll(&p, 1, IN_MS(8000)) == 1 &&
		    getsockopt(f, SOL_SOCKET, SO_ERROR, &g, &l) == 0 && !g)) { fcntl(f, F_SETFL, 0); break; }
		close(f);
		f = -1;
	}
	freeaddrinfo(a);
	return f;
}

/*
 * Verschlüsselung kann das Radio nicht. Fast alle Sender liefern unter derselben Adresse aber auch ohne (geprüft 24.12.26:
 * 118 von 122 der beliebtesten deutschen HTTPS-Sender ohne jede Umleitung auf HTTPS). Also https:// als http:// abrufen.
 */
static void ohne_tls(char *z, size_t n, const char *u)
{
	if (strncasecmp(u, "https://", 8)) { snprintf(z, n, "%s", u); return; }
	const char *h = u + 8, *pf = h + strcspn(h, "/?#");
	int hl = (int)(pf - h);
	if (hl > 4 && !strncmp(pf - 4, ":443", 4)) hl -= 4;
	snprintf(z, n, "http://%.*s%s", hl, h, pf);
}

/* öffnet den Sender, folgt Umleitungen. 0 ok, -1 später noch einmal, -2 zwecklos (gemeldet) */
static int q_oeffnen(struct quelle *q, const char *start, int spieler, int r, int *meta, char *typ, size_t tn)
{
	char url[600], host[200], port[8], z[1024];
	ohne_tls(url, sizeof url, start);
	for (int um = 0; um < 6; um++) {
		const char *h = url + 7, *pf = h + strcspn(h, "/?#"), *dp = memchr(h, ':', (size_t)(pf - h));
		int hl = (int)((dp ? dp : pf) - h), st = 0;
		char neu[600] = "";
		snprintf(host, sizeof host, "%.*s", hl, h);
		snprintf(port, sizeof port, "%.*s", dp ? (int)(pf - dp - 1) : 2, dp ? dp + 1 : "80");
		*meta = 0;
		snprintf(typ, tn, "audio/mpeg");
		if ((q->fd = q_verbinden(host, port)) < 0) return -1;
		q->n = q->p = 0;
		struct timeval tv = { 10, 0 };
		setsockopt(q->fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
		int n = snprintf(z, sizeof z, "GET %s%.*s HTTP/1.0\r\nHost: %.*s\r\nUser-Agent: MPlayer/1.0\r\nAccept: */*\r\nIcy-MetaData: 1\r\nConnection: close\r\n\r\n",
			*pf == '/' ? "" : "/", (int)strcspn(pf, "#"), pf, (int)(pf - h), h);
		if (send(q->fd, z, (size_t)n, MSG_NOSIGNAL) != n) { close(q->fd); return -1; }
		for (int zeile = 0; zeile < 100; zeile++) {
			int c, k = 0;
			while ((c = q_byte(q, spieler)) >= 0 && c != '\n') if (c != '\r' && k < (int)sizeof z - 1) z[k++] = (char)c;
			z[k] = 0;
			if (c < 0) { close(q->fd); return -1; }
			if (!zeile) { const char *l = strchr(z, ' '); st = l ? atoi(l) : 0; continue; }
			if (!k) break;
			char *w = strchr(z, ':');
			if (!w) continue;
			*w++ = 0;
			while (*w == ' ') w++;
			if (!strcasecmp(z, "location")) snprintf(neu, sizeof neu, "%s", w);
			else if (!strcasecmp(z, "icy-metaint")) *meta = atoi(w);
			else if (!strcasecmp(z, "content-type")) snprintf(typ, tn, "%.60s", w);
		}
		if (st == 200) {
			if (*meta < 0) *meta = 0;
			if (strcasestr(typ, "mp4") || strcasestr(typ, "ogg") || strcasestr(typ, "opus") || strcasestr(typ, "flac")) {
				close(q->fd);
				melden(r, 'F', "Der Sender sendet weder MP3 noch AAC. Bitte eine andere Adresse nehmen");
				return -2;
			}
			if (!strcasestr(typ, "mpegurl") && !strcasestr(typ, "scpls") && !strcasestr(typ, "text/html")) return 0;
			close(q->fd);
			melden(r, 'F', "Unter der Adresse liegt kein Radiostrom");
			return -2;
		}
		close(q->fd);
		if (st < 300 || st > 399 || !*neu) {
			if (st == 404 || st == 410 || st == 403 || st == 401) { snprintf(z, sizeof z, "Sender lehnt ab (HTTP %d)", st); melden(r, 'F', z); return -2; }
			return -1;
		}
		if (!strncasecmp(neu, "https://", 8)) {
			ohne_tls(z, 600, neu);
			if (!strcmp(z, url)) { melden(r, 'F', "Diesen Sender gibt es nur verschlüsselt (HTTPS), das kann das Radio nicht"); return -2; }
			strcpy(url, z);
		} else if (!strncasecmp(neu, "http://", 7)) strcpy(url, neu);
		else if (*neu == '/') { int hp = (int)(pf - url); snprintf(z, sizeof z, "%.*s%s", hp, url, neu); snprintf(url, sizeof url, "%.599s", z); }
		else return -1;
	}
	return -1;
}

#include "aac.h"

/* Rückgabe = Endezustand: 0 Abspieler hat aufgelegt, 1 Quelle tot, 2 zwecklos */
static int durchreichen(int fd, int r, const char *url)
{
	static struct quelle q;
	static char meta[4096], alt[4096];
	char typ[64], kopf[200];
	int m, gestartet = 0, fehlschlag = 0, kopf_weg = 0, aac = -1;
	long long gut = ms_jetzt();
	struct timeval tv = { 60, 0 };
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	while (ms_jetzt() - gut < IN_MS(25000) && fehlschlag < (gestartet ? 5 : 3)) {
		if (fehlschlag++) q_warten(-1, fd, IN_MS(fehlschlag * 700));
		int k = q_oeffnen(&q, url, fd, r, &m, typ, sizeof typ);
		if (k == -2) return 2;
		if (k < 0) continue;
		if (aac < 0) aac = strcasestr(typ, "aac") != 0;
		else if (aac != (strcasestr(typ, "aac") != 0)) { close(q.fd); return 0; } /* Sender hat das Format gewechselt: neu anfangen */
		if (aac) { aac_neu(); snprintf(typ, sizeof typ, "audio/mpeg"); }
		if (!kopf_weg) {
			kopf_weg = 1;
			int n = snprintf(kopf, sizeof kopf, "HTTP/1.0 200 OK\r\nContent-Type: %s\r\nConnection: close\r\n\r\n", typ);
			if (send(fd, kopf, (size_t)n, MSG_NOSIGNAL) != n) return 0;
		}
		for (int rest = m;;) {
			if (q.p >= q.n) {
				int c = q_byte(&q, fd);
				if (c < 0) break;
				q.p--;
			}
			if (m && !rest) {
				int l = q_byte(&q, fd) * 16, c = 0, i;
				if (l < 0) break;
				for (i = 0; i < l && (c = q_byte(&q, fd)) >= 0; i++) meta[i] = (char)c;
				if (c < 0) break;
				meta[l < (int)sizeof meta ? l : (int)sizeof meta - 1] = 0;
				if (l && strcmp(meta, alt)) { strcpy(alt, meta); melden(r, 'T', meta); }
				rest = m;
				continue;
			}
			int n = q.n - q.p;
			if (m && n > rest) n = rest;
			int e = aac ? aac_schub(fd, q.b + q.p, n) : alles_senden(fd, q.b + q.p, (size_t)n) ? -1 : 1;
			if (e == -1) return 0;
			if (e == -2) { melden(r, 'F', "Das AAC dieses Senders kann das Radio nicht lesen"); return 2; }
			q.p += n;
			rest -= n;
			if (!e) continue;
			gut = ms_jetzt();
			fehlschlag = 0;
			if (!gestartet) { gestartet = 1; melden(r, 'D', ""); }
		}
		close(q.fd);
	}
	return 1;
}

static void in_abraeumen(void) /* alter Durchreicher weg, bevor sein Ergebnis das neue überschreibt */
{
	int s;
	if (in.pid) { kill(in.pid, SIGKILL); waitpid(in.pid, &s, 0); }
	if (in.fd >= 0) close(in.fd);
	in.pid = 0;
	in.fd = -1;
}

/*
 * UKW-Sender vor dem Internetradio. yd3app merkt sich ihn nicht: nach einem Neustart im Internetmodus stünde UKW auf
 * 87,5 MHz (am Gerät gesehen 23.12.26). Deshalb ABLAGE/ukw-kanal, geschrieben nur bei Änderung.
 */
static int ukw_kanal, ukw_datei = -1; /* gewünschter Sender nach der Rückkehr; Stand der Datei */
static long long ukw_bis, ruht_bis; /* ruht_bis: hochgefahren ins Internetradio, der erste Abruf steht noch aus */

static int ton_auf_internet(void);
/* in.still: radiod neu gestartet, während Internetradio lief. Der Tuner ist dann aus, Abfragen ergäben I2C-Fehler (85 Stück am 24.12.26) */
static int tuner_ruht(void) { return in.an || (ruht_bis && ms_jetzt() < ruht_bis) || (in.still && ton_auf_internet()); }

static void ukw_merken(void)
{
	char p[160], v[16];
	if (rt_kanal <= 0 || nam.an || such_an) return;
	ukw_kanal = rt_kanal;
	if (ukw_kanal == ukw_datei) return;
	ukw_datei = ukw_kanal;
	mkdir(ablage, 0755);
	pfad(p, sizeof p, ablage, "ukw-kanal");
	schreib_ganz(p, v, (size_t)snprintf(v, sizeof v, "%d", ukw_kanal));
}

static void ukw_holen(void) /* in den ersten Sekunden nach der Rückkehr */
{
	char v[16];
	if (!ukw_bis || in.an || nav_an() || such_an || nam.an) return;
	if (ms_jetzt() > ukw_bis) { ukw_bis = 0; return; }
	if (read_sys("channel", v, sizeof v) || atoi(v) || ukw_kanal <= 0) return;
	snprintf(v, sizeof v, "%d", ukw_kanal);
	if (write_sys("channel", v) == 0) rt_senderwechsel(ukw_kanal);
}

/* GET /strom/<Kennung>: ab hier gehört die Verbindung dem Kindprozess */
static int strom_beginnen(int fd, unsigned id)
{
	int r[2], i;
	const struct isender *s = nur_einer() && kennung(nav.s.url) == id ? &nav.s : 0;
	for (i = 0; !s && i < iliste_n; i++) if (kennung(iliste[i].url) == id) s = &iliste[i];
	if (!s) return -1;
	/* auf dem Weg zu UKW klopft mplayer (-loop 3) noch einmal an: abweisen, sonst ginge es von vorn los */
	if (nav.pid && nav.laeuft == N_UKW) return -1;
	gz->stroeme++;
	if (!in.an) ukw_merken();
	if (am_hotspot && sperre_an) { in_abraeumen(); snprintf(in.fehler, sizeof in.fehler, "Datensperre am iPhone-Hotspot ist an"); in.s = *s; in.an = 1; in.ende = 2; in.weg = ms_jetzt(); return -1; }
	if (pipe(r) < 0) return -1;
	pid_t vater = getpid(), c = fork();
	if (c < 0) { close(r[0]); close(r[1]); return -1; }
	if (!c) {
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		if (getppid() != vater) _exit(0);
		signal(SIGTERM, SIG_DFL);
		for (i = 3; i < 64; i++) if (i != fd && i != r[1]) close(i);
		_exit(durchreichen(fd, r[1], s->url));
	}
	close(r[1]);
	in_abraeumen();
	fcntl(r[0], F_SETFL, O_NONBLOCK);
	fcntl(r[0], F_SETFD, FD_CLOEXEC);
	if (!in.an || strcmp(in.s.url, s->url)) { in.titel[0] = 0; protokoll('r', "Internetradio: %s", s->name); }
	in.s = *s;
	in.fd = r[0];
	in.pid = c;
	in.an = 1;
	ruht_bis = 0;
	in.da = in.zn = 0;
	in.weg = in.still = 0;
	return 0;
}

static void lied_neu(const char *quelle, const char *text); /* lieder.h */

/* "StreamTitle='…';…" */
static void in_titel(const char *z)
{
	const char *a = strstr(z, "StreamTitle='"), *e;
	size_t n = 0;
	if (!a) return;
	a += 13;
	if (!(e = strstr(a, "';"))) e = a + strlen(a);
	while (a < e && n < sizeof in.titel - 5) {
		int l = (unsigned char)*a < 0x80 ? 1 : utf8_len((const unsigned char *)a);
		if (l) { memcpy(in.titel + n, a, (size_t)l); n += (size_t)l; a += l; }
		else { unsigned char c = (unsigned char)*a++; in.titel[n++] = (char)(0xc0 | c >> 6); in.titel[n++] = (char)(0x80 | (c & 63)); } /* Latin-1 */
	}
	in.titel[n] = 0;
	lied_neu(in.s.name, in.titel);
}

static void in_lesen(void)
{
	char b[1024];
	ssize_t k;
	for (int runde = 0; runde < 16 && in.fd >= 0 && (k = read(in.fd, b, sizeof b)) > 0; runde++)
		for (ssize_t i = 0; i < k; i++) {
			if (b[i] != '\n') { if (in.zn < (int)sizeof in.z - 1) in.z[in.zn++] = b[i]; continue; }
			in.z[in.zn] = 0;
			in.zn = 0;
			if (in.z[0] == 'D') { in.da = 1; in.fehler[0] = 0; }
			else if (in.z[0] == 'T') in_titel(in.z + 1);
			else if (in.z[0] == 'F') snprintf(in.fehler, sizeof in.fehler, "%.100s", in.z + 1);
		}
}

/* ---------- Bedienung über die Tasten (Kindprozess) ---------- */

/* Modus-Auswahl auf dem Display? Balken unter 0 = UKW, 1 = Internet, 2 = Heimnetz; sonst -1 */
static int modus_lage(void)
{
	unsigned char b[1024];
	int fd = open(anzeige, O_RDONLY);
	ssize_t n = fd < 0 ? -1 : read(fd, b, sizeof b);
	if (fd >= 0) close(fd);
	if (n != (ssize_t)sizeof b) return -1;
	for (int l = 0; l < 3; l++) {
		int ok = 1;
		for (int y = 45; y <= 46; y++)
			for (int x = 0; x < 128; x++)
				if ((b[y * 16 + (x >> 3)] >> (7 - (x & 7)) & 1) != (x >= 17 + 38 * l && x <= 34 + 38 * l)) ok = 0;
		if (ok) return l;
	}
	return -1;
}

static int lage_warten(int nicht, int ms) /* bis eine andere Lage als nicht da ist */
{
	int l;
	for (long long bis = ms_jetzt() + IN_MS(ms); (l = modus_lage()) == nicht && ms_jetzt() < bis; ) usleep(30000);
	return l;
}

static int zahl_warten(const volatile int *z, int alt, int ms)
{
	for (long long bis = ms_jetzt() + IN_MS(ms); *z == alt; usleep(30000)) if (ms_jetzt() > bis) return 0;
	return 1;
}

static int nav_modus(int ziel)
{
	for (int v = 0; v < 12; v++) { /* beim Verbindungsaufbau übergeht yd3app die Taste, das kann dauern */
		taste_druecken(14);
		int l = lage_warten(-1, 2000);
		for (int i = 0; l >= 0 && l != ziel && i < 4; i++) { usleep(nur_test ? 5000 : 120000); drehen(ziel > l); l = lage_warten(l, 1000); }
		if (l != ziel) continue;
		usleep(nur_test ? 5000 : 200000);
		if (modus_lage() != ziel) continue; /* jemand dreht gerade selbst */
		taste_druecken(1);
		if (lage_warten(ziel, 2000) < 0) return 0;
	}
	return -1;
}

static int ton_auf_internet(void) { int w[2]; return regler("Left DAC_L1 Mixer Line Switch", 0, w) == 0 && w[0]; }

static int nav_ukw(void)
{
	if (nav_modus(0) < 0) return 1;
	for (int i = 0; i < 40; i++) { if (!ton_auf_internet()) { usleep(nur_test ? 5000 : 600000); return 0; } usleep(nur_test ? 10000 : 100000); }
	return 1;
}

static int nav_inet(int spielt)
{
	for (int v = 0; v < 3; v++) {
		if ((v || !spielt) && nav_modus(1) < 0) return 1;
		int l = gz->listen, da = 0;
		for (int i = 0; i < 8 && !da; i++) { usleep(nur_test ? 5000 : 500000); taste_druecken(8); da = zahl_warten(&gz->listen, l, 1500); }
		if (!da) continue;
		usleep(nur_test ? 20000 : 800000);
		int s = gz->stroeme;
		for (int i = 0; i < 3; i++) { taste_druecken(1); if (zahl_warten(&gz->stroeme, s, 3000)) return 0; }
	}
	return 1;
}

/* ---------- Bedienung von radiod aus ---------- */

static int suchlauf(void);

static void nav_wuenschen(int ziel, int danach, int kanal) { nav.wunsch = ziel; nav.danach = danach; nav.kanal = kanal; }
static int nav_an(void) { return nav.wunsch || nav.pid; }
/* Internetradio gewünscht, das Radio fährt aber noch hoch */
static int nav_vorgemerkt(void) { return nav.wunsch == N_INET && !nav.pid && !in.an && ms_jetzt() < strom_ruhe; }
/* wohin es geht oder wo wir sind */
static int inet_aktiv(void) { int z = nav.wunsch ? nav.wunsch : nav.pid ? nav.laeuft : N_NIX; return z ? z == N_INET : in.an; }

static void nav_takt(void)
{
	int s;
	if (nav.pid) {
		if (waitpid(nav.pid, &s, WNOHANG) != nav.pid) return;
		nav.pid = 0;
		tasten_zu();
		int ok = WIFEXITED(s) && !WEXITSTATUS(s), war = nav.laeuft;
		nav.laeuft = N_NIX;
		if (war == N_INET) nav.nur_bis = 0;
		if (!ok && !nav.wunsch) {
			nav.danach = D_NIX;
			snprintf(in.fehler, sizeof in.fehler, "Das Radio ließ sich nicht umschalten");
			protokoll('r', "Umschalten auf %s hat nicht geklappt", war == N_INET ? "Internetradio" : "UKW");
		}
		if (ok && war == N_UKW && !nav.wunsch) {
			int d = nav.danach;
			char v[16];
			nav.danach = D_NIX;
			in.an = 0;
			protokoll('r', "Zurück auf UKW");
			if (d == D_KANAL) { ukw_kanal = nav.kanal; snprintf(v, sizeof v, "%d", nav.kanal); if (write_sys("channel", v) == 0) rt_senderwechsel(nav.kanal); }
			if (d == D_SUCHE && suchlauf() == 0 && such_kanal <= 0) such_kanal = ukw_kanal; /* nach Neustart im Internetradio steht dort 87,5 */
		}
	}
	if (!nav.wunsch || laut_pid || nav.pid) return;
	if (!radio_an) { nav.wunsch = nav.danach = 0; return; }
	if (nav.wunsch == N_INET && ms_jetzt() < strom_ruhe) return; /* fährt noch hoch: vormerken */
	int ziel = nav.wunsch, spielt = in.an && in.da && in.pid;
	/* läuft schon: yd3app übergeht die erneute Wahl desselben Senders, der Tastenprozess wartete vergeblich */
	if (ziel == N_INET && in.an && in.pid && !strcmp(in.s.url, nav.s.url)) { nav.wunsch = N_NIX; nav.nur_bis = 0; return; }
	if (ziel == N_INET) nav.nur_bis = ms_jetzt() + 120000;
	tasten_frei();
	pid_t c = fork();
	if (c == 0) { prctl(PR_SET_PDEATHSIG, SIGKILL); for (int i = 3; i < 64; i++) close(i); _exit(ziel == N_INET ? nav_inet(spielt) : nav_ukw()); }
	if (c < 0) { tasten_zu(); return; }
	nav.pid = c;
	nav.laeuft = ziel;
	nav.wunsch = N_NIX;
	ruht_bis = 0;
}

static void inet_stopp(void)
{
	if (!inet_aktiv()) return;
	nav_wuenschen(N_UKW, D_NIX, 0);
}

static int kanal_setzen(int k)
{
	char v[16];
	if (inet_aktiv() || nav_an()) { nav_wuenschen(N_UKW, D_KANAL, k); in.fehler[0] = 0; return 0; }
	ukw_kanal = k;
	snprintf(v, sizeof v, "%d", k);
	if (write_sys("channel", v) < 0) return -1;
	rt_senderwechsel(k);
	return 0;
}

static int inet_spielen(int nr, const char **g)
{
	*g = "diesen Internetsender gibt es nicht";
	if (nr < 1 || nr > iliste_n) return -2;
	*g = "Radio ist aus oder beschäftigt";
	if (!radio_an || such_an || wlan_neustart || app_pid) return -2;
	*g = "Die Datensperre am iPhone-Hotspot ist an. Internetradio braucht rund 58 MB pro Stunde.";
	if (am_hotspot && sperre_an) return -2;
	nav.s = iliste[nr - 1];
	in.fehler[0] = 0;
	nav_wuenschen(N_INET, D_NIX, 0);
	return 0;
}

static void inet_takt(void)
{
	int s;
	long long t = ms_jetzt();
	static int war;
	if (war && !in.an) ukw_bis = t + 8000;
	war = in.an;
	in_lesen();
	if (in.pid && waitpid(in.pid, &s, WNOHANG) == in.pid) {
		in_lesen();
		close(in.fd);
		in.fd = -1;
		in.pid = 0;
		in.weg = t;
		in.ende = WIFEXITED(s) ? WEXITSTATUS(s) : 0;
	}
	/* im Internetradio ausgeschaltet: der Tuner bleibt stromlos, bis der Strom nach dem Einschalten wieder abgerufen wird
	   (sonst 136 I2C-Fehler und ein springender Sender, am Gerät 24.12.26) */
	static int aus_inet;
	if (radio_an) aus_inet = 0;
	else if (in.an) aus_inet = 1;
	if (aus_inet) ruht_bis = t + IN_MS(25000);
	/* per Kabel hält yd3app die Verbindung im Standby und spielt nach dem Einschalten weiter */
	if (!radio_an) { if (!in.pid) { in.an = 0; in.titel[0] = 0; } }
	/* mplayer legt beim Senderwechsel auf und meldet sich gleich wieder, deshalb kurz warten */
	else if (in.an && !in.pid && (in.ende || t - in.weg > IN_MS(4000)) && !nav_an()) {
		if (in.ende) {
			if (!in.fehler[0]) snprintf(in.fehler, sizeof in.fehler, "%s", in.da ? "Verbindung abgerissen, UKW läuft wieder" : "Sender nicht erreichbar");
			protokoll('r', "Internetradio: %s", in.fehler);
			nav_wuenschen(N_UKW, D_NIX, 0);
		} else protokoll('r', "Internetradio beendet");
		in.an = 0;
		in.titel[0] = 0;
		in.ende = 0;
	}
	if (in.still && t > in.still) { in.still = 0; if (!in.an && !nav_an() && radio_an) nav_wuenschen(N_UKW, D_NIX, 0); }
	nav_takt();
	ukw_holen();
}

static void inet_status(struct out *o)
{
	int nr = 0, an = radio_an && inet_aktiv(), wechselt = nav_an();
	const struct isender *s = wechselt ? &nav.s : &in.s;
	for (int i = 0; an && i < iliste_n; i++) if (!strcmp(iliste[i].url, s->url)) nr = i + 1;
	put(o, ",\"internet\":{\"an\":%s,\"laeuft\":%s,\"wechselt\":%s,\"nr\":%d,\"name\":", an ? "true" : "false", an && !wechselt && in.pid && in.da ? "true" : "false", wechselt ? "true" : "false", nr);
	put_jstr(o, an ? s->name : "", INET_NAME, 0);
	put(o, ",\"titel\":");
	put_jstr(o, an && !wechselt ? in.titel : "", sizeof in.titel, 0);
	put(o, ",\"fehler\":");
	put_jstr(o, in.fehler, sizeof in.fehler, 0);
	put(o, "}");
}

static void inet_init(void)
{
	static const char *q = "/tmp/radiod-hosts", h[] = "127.0.0.1 localhost\n127.0.0.1 wistron.vtuner.com Wistron.vtuner.com wistron2.vtuner.com\n";
	char p[160], v[16], b[4096];
	iliste_laden();
	pfad(p, sizeof p, ablage, "ukw-kanal");
	if (lies_ganz(p, v, sizeof v) >= 0) ukw_kanal = ukw_datei = atoi(v);
	if (ukw_kanal < 0 || ukw_kanal > 205) ukw_kanal = 0;
	gz = mmap(0, sizeof *gz, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (gz == MAP_FAILED) gz = &gz_ersatz;
	if (probelauf) return;
	if (lies_ganz("/proc/uptime", b, sizeof b) >= 0 && (nur_test || atoi(b) < 90) && lies_ganz(dspg, b, sizeof b) >= 0 && strstr(b, "\nlastappid = 2")) ruht_bis = ms_jetzt() + IN_MS(60000);
	if (ton_auf_internet()) in.still = ms_jetzt() + IN_MS(15000); /* radiod neu gestartet, während Internetradio lief */
	if (nur_test) return;
	for (int i = 0; i < 5 && umount2("/etc/hosts", MNT_DETACH) == 0; i++) ;
	if (schreib_ganz(q, h, sizeof h - 1) < 0 || mount(q, "/etc/hosts", 0, MS_BIND, 0) < 0) protokoll('s', "Senderliste für das Internetradio ließ sich nicht einrichten");
}

static void inet_ende(void) { if (in.pid) kill(in.pid, SIGKILL); if (nav.pid) kill(nav.pid, SIGKILL); }
