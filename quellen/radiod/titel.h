/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * titel.h – laufender Titel im Display beim Internetradio (Teil von geraet.h), seit radiod 1.7
 *
 * yd3app liest die Titel zwar aus mplayers Ausgabe, verbindet das Signal aber mit keiner Anzeige. Darübermalen flackert
 * immer: yd3app zeichnet das ganze Bild alle 0,8 s neu, und das Display übernimmt es oft schon 10 ms später (gemessen
 * 24.12.26). Deshalb zeichnet yd3app den Titel selbst: der Sendername ist dort ein einziger geteilter QString (Qt 4,
 * Kopf: ref, alloc, size, data, flags, dann UTF-16). Er wird auf TZ_MAX Zeichen verlängert ausgeliefert, und ein
 * Kindprozess trägt per ptrace "Name · Titel" ein. Geschrieben wird nur in Objekte mit stimmigem Kopf und nie über alloc.
 */
#include <sys/ptrace.h>
#define TZ_MAX 96
static const char *schriften = "/yd3/qt4/fonts", *tz_prog = "yd3app";

/* ---------- Schrift (Qt-Format QPF1) ---------- */

struct glyphe { unsigned char zeile, b, h, vor; signed char x, y; const unsigned char *d; };
static struct schrift { unsigned char roh[12288]; int n; struct glyphe g[256]; } gross, klein;
struct knoten { int a, b; };

static int qpf_baum(const unsigned char *d, int n, int *p, struct knoten *k, int *kn)
{
	if (*p + 5 > n || *kn >= 80) return -1;
	const unsigned char *q = d + *p;
	k[*kn].a = q[0] << 8 | q[1];
	k[(*kn)++].b = q[2] << 8 | q[3];
	*p += 5;
	if ((q[4] & 1) && qpf_baum(d, n, p, k, kn) < 0) return -1;
	return (q[4] & 2) ? qpf_baum(d, n, p, k, kn) : 0;
}

static int schrift_laden(struct schrift *s, const char *name)
{
	char p[200];
	struct knoten k[80];
	int kn = 0, pos = 10, m;
	snprintf(p, sizeof p, "%s/%s", schriften, name);
	int fd = open(p, O_RDONLY), n = 0, r;
	if (fd < 0) return -1;
	while (n < (int)sizeof s->roh && (r = (int)read(fd, s->roh + n, sizeof s->roh - (size_t)n)) > 0) n += r;
	close(fd);
	if (n < 20 || qpf_baum(s->roh, n, &pos, k, &kn) < 0) return -1;
	m = pos;
	for (int i = 0; i < kn; i++) { if (k[i].b < k[i].a) return -1; pos += 8 * (k[i].b - k[i].a + 1); }
	for (int i = 0; i < kn; i++)
		for (int c = k[i].a; c <= k[i].b; c++, m += 8) {
			if (m + 8 > n) return -1;
			const unsigned char *q = s->roh + m;
			int len = q[0] * q[2];
			if (pos + len > n) return -1;
			if (c < 256 && q[1] <= q[0] * 8) s->g[c] = (struct glyphe){ q[0], q[1], q[2], q[5], (signed char)q[4], (signed char)q[6], s->roh + pos };
			pos += len;
		}
	s->n = s->g[' '].vor > 0 && s->g['0'].vor > 0;
	return s->n ? 0 : -1;
}

static int text_breite(const struct schrift *s, const unsigned char *t) { int w = 0; for (; *t; t++) w += s->g[*t].vor; return w; }

/* UTF-8 -> Latin-1, was die Schrift nicht hat wird ersetzt */
static void nach_latin1(const char *u, unsigned char *l, size_t n)
{
	size_t i = 0;
	while (*u && i + 1 < n) {
		const unsigned char *q = (const unsigned char *)u;
		int s = *q < 0x80 ? 1 : utf8_len(q);
		unsigned c = !s ? '?' : s == 1 ? *q : s == 2 ? (q[0] & 31u) << 6 | (q[1] & 63u) : s == 3 ? (q[0] & 15u) << 12 | (q[1] & 63u) << 6 | (q[2] & 63u) : '?';
		if (c == 0x2018 || c == 0x2019 || c == 0x60 || c == 0xb4) c = '\'';
		else if (c == 0x201c || c == 0x201d || c == 0x201e) c = '"';
		else if (c == 0x2013 || c == 0x2014) c = '-';
		else if (c == 0xa0 || c < 0x20) c = ' ';
		if (c > 255 || !klein.g[c].vor) c = '?';
		l[i++] = (unsigned char)c;
		u += s ? s : 1;
	}
	l[i] = 0;
}

/*
 * Name für yd3app: passt er nicht in die Zeile, läuft er durch, mit Titel dauert das lange. Deshalb kürzen: erst das Wort "Radio" weglassen, dann hinten abschneiden.
 */
#define NAME_BREIT 120
static int zu_breit(const char *u) { unsigned char l[INET_NAME]; nach_latin1(u, l, sizeof l); return text_breite(&gross, l) > NAME_BREIT; }

static void name_kurz(const char *u, char *z, size_t n)
{
	snprintf(z, n, "%s", u);
	if (!gross.n || !klein.n || !zu_breit(z)) return;
	for (char *w = z; (w = strcasestr(w, "radio")); w += 5) {
		if ((w > z && w[-1] != ' ') || (w[5] && w[5] != ' ') || (w == z && !w[5])) continue;
		if (w[5]) memmove(w, w + 6, strlen(w + 6) + 1);
		else w[-1] = 0;
		break;
	}
	for (size_t l = strlen(z); l && zu_breit(z); ) {
		do l--; while (l && ((unsigned char)z[l] & 0xc0) == 0x80);
		while (l && z[l - 1] == ' ') l--;
		z[l] = 0;
	}
}

/* ---------- Titel in den Namen eintragen ---------- */

static int tz_pid_suchen(void) /* Hauptprozess; der zweite yd3app-Eintrag ist nur dessen Thread */
{
	int best = 0;
	DIR *d = opendir("/proc");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		char p[64], b[256], *k;
		int pid = atoi(e->d_name);
		if (pid <= 0) continue;
		snprintf(p, sizeof p, "/proc/%d/stat", pid);
		if (read_file(p, b, sizeof b) < 0 || !(k = strchr(b, '(')) || strncmp(k + 1, tz_prog, strlen(tz_prog)) || k[1 + strlen(tz_prog)] != ')') continue;
		if (!best || pid < best) best = pid;
	}
	if (d) closedir(d);
	return best;
}

static int tz_poke(int pid, unsigned long adr, const void *q, size_t n) /* wortweise, Ränder bleiben erhalten */
{
	const unsigned char *s = q;
	while (n) {
		unsigned long w = adr & ~(sizeof(long) - 1), o = adr - w, k = sizeof(long) - o < n ? sizeof(long) - o : n;
		errno = 0;
		long v = ptrace(PTRACE_PEEKDATA, pid, (void *)w, 0);
		if (errno) return -1;
		memcpy((char *)&v + o, s, k);
		if (ptrace(PTRACE_POKEDATA, pid, (void *)w, (void *)v) < 0) return -1;
		adr += k; s += k; n -= k;
	}
	return 0;
}

/* Länge auf das Ende des Namens setzen, sonst liefe er in der Liste am Gerät mitsamt den Leerzeichen durch */
static int tz_kuerzen(int pid, unsigned obj, unsigned laenge, const unsigned char *text)
{
	unsigned n = laenge;
	unsigned short c, null = 0;
	if (laenge != TZ_MAX) return 0;
	while (n && (memcpy(&c, text + 2 * (n - 1), 2), c == ' ')) n--;
	if (!n || n > INET_NAME) return 0;
	return tz_poke(pid, obj + 18 + 2 * n, &null, 2) == 0 && tz_poke(pid, obj + 8, &n, 4) == 0;
}

/* Kindprozess: 0 eingetragen, 3 nicht gefunden, 4 Fehler. name und text in Latin-1; ohne name nur alle Namen kürzen */
__attribute__((optimize("O2"))) static int tz_eintragen(int pid, const unsigned char *name, const unsigned char *text)
{
	static unsigned worte[65536 / 4]; /* wortweise durchsuchen, sonst kostet es dem AAC-Decoder zu viel Zeit */
	unsigned char *b = (unsigned char *)worte;
	unsigned short nw[TZ_MAX], tw[TZ_MAX + 1];
	unsigned nn = 0, tn = 0, von[24], bis[24];
	int rn = 0, st, treffer = 0;
	char p[64], z[400];
	memset(tw, 0, sizeof tw);
	while (name && name[nn] && nn < TZ_MAX) { nw[nn] = name[nn]; nn++; }
	while (name && text[tn] && tn < TZ_MAX) { tw[tn] = text[tn]; tn++; }
	tw[tn] = 0;
	snprintf(p, sizeof p, "/proc/%d/maps", pid);
	FILE *f = fopen(p, "r");
	if (!f || (name && !nn)) return 4;
	while (fgets(z, sizeof z, f) && rn < 24) {
		unsigned long a, e;
		char q[8];
		if (sscanf(z, "%lx-%lx %7s", &a, &e, q) != 3 || q[1] != 'w' || e > 0xfffff000ul) continue;
		if (nur_test ? strstr(z, "TITELTEST") != 0 : strstr(z, "[heap]") != 0) { von[rn] = (unsigned)a; bis[rn++] = (unsigned)e; }
	}
	fclose(f);
	if (!rn) return 3;
	if (ptrace(PTRACE_ATTACH, pid, 0, 0) < 0) return 4;
	if (waitpid(pid, &st, __WALL) != pid || !WIFSTOPPED(st)) return 4;
	snprintf(p, sizeof p, "/proc/%d/mem", pid);
	int m = open(p, O_RDONLY), r = 4;
	/* 2. Durchgang: nach einem Neustart spielt yd3app mit gespeichertem Namen weiter (samt altem Titel), der hat keine Reserve */
	for (int eng = 0; eng < (name ? 2 : 1) && !treffer; eng++)
	for (int i = 0; m >= 0 && i < rn; i++)
		for (unsigned a = von[i]; a < bis[i]; ) {
			size_t l = bis[i] - a < sizeof worte ? bis[i] - a : sizeof worte;
			if (pread(m, b, l, (off_t)a) != (ssize_t)l) break;
			r = 3;
			for (size_t j = 0; j + 18 + 2 * nn <= l; j += 4) {
				unsigned k[4];
				if (worte[j / 4 + 3] != a + j + 18) continue;
				memcpy(k, b + j, 16);
				if (!k[0] || k[0] > 999 || k[1] < (eng ? nn : TZ_MAX) || k[1] > 4 * TZ_MAX || k[2] > k[1] || j + 20 + 2 * k[2] > l) continue;
				if (!name) { treffer += tz_kuerzen(pid, a + (unsigned)j, k[2], b + j + 18); continue; }
				if (k[2] < nn || memcmp(b + j + 18, nw, 2 * nn)) continue;
				unsigned n = tn;
				unsigned short w[TZ_MAX + 1], c = 0;
				memcpy(w, tw, sizeof w);
				if (k[2] > nn) memcpy(&c, b + j + 18 + 2 * nn, 2);
				if (eng && c && c != ' ') continue; /* anderer, längerer Name */
				if (n > k[1]) {
					n = k[1] < nn + 10 ? nn : k[1];
					if (n > nn) w[n - 1] = w[n - 2] = w[n - 3] = '.';
				}
				w[n] = 0;
				/* erst Text samt Endzeichen, dann die Länge */
				if (tz_poke(pid, a + j + 18, w, 2 * n + 2) == 0 && tz_poke(pid, a + j + 8, &n, 4) == 0) treffer++;
			}
			if (l < sizeof worte) break;
			a += (unsigned)(sizeof worte - 1024); /* Überlappung für Objekte auf der Grenze */
		}
	ptrace(PTRACE_DETACH, pid, 0, 0);
	return treffer ? 0 : r;
}

static struct { pid_t kind; int ziel, versuche, listen, kurz; long long ab, zuletzt, liste; char ist[TZ_MAX + 1], soll[TZ_MAX + 1]; } tz;

static void tz_los(const unsigned char *name, const unsigned char *text)
{
	if ((tz.ziel = tz_pid_suchen()) <= 0) { tz.versuche = 5; return; }
	pid_t c = fork();
	if (!c) {
		for (int i = 3; i < 64; i++) close(i);
		signal(SIGALRM, SIG_DFL);
		alarm(3);
		_exit(tz_eintragen(tz.ziel, name, text));
	}
	if (c > 0) { tz.kind = c; tz.kurz = !name; }
}

static void tz_takt(void) /* alle 0,5 s */
{
	unsigned char l[TZ_MAX + 1], kl[INET_NAME];
	char kurz[INET_NAME], v[sizeof in.titel + INET_NAME + 8];
	int st;
	if (tz.kind) {
		pid_t w = waitpid(tz.kind, &st, WNOHANG);
		if (!w) return;
		if (w < 0) st = 4 << 8;
		tz.kind = 0;
		if (!WIFEXITED(st) || WEXITSTATUS(st) == 4) kill(tz.ziel, SIGCONT); /* niemals angehalten zurücklassen */
		if (tz.kurz) ;
		else if (WIFEXITED(st) && WEXITSTATUS(st) == 0) { strcpy(tz.ist, tz.soll); tz.versuche = 0; tz.zuletzt = ms_jetzt(); }
		else tz.ab = ms_jetzt() + IN_MS(++tz.versuche * 3000);
	}
	if (!klein.n) return;
	if (tz.listen != gz->listen) { tz.listen = gz->listen; tz.liste = ms_jetzt(); }
	if (tz.liste && ms_jetzt() - tz.liste < IN_MS(6000) && !nav_an() && !tz.kurz) { tz_los(0, 0); return; }
	tz.kurz = 0; /* sonst im Wechsel mit dem Eintragen */
	if (!in.an || !in.da || !radio_an || nav_an()) { tz.ist[0] = 0; tz.versuche = 0; tz.ab = ms_jetzt() + IN_MS(2000); return; }
	name_kurz(in.s.name, kurz, sizeof kurz);
	snprintf(v, sizeof v, in.titel[0] ? "%s \xc2\xb7 %s" : "%s", kurz, in.titel);
	nach_latin1(v, l, sizeof l);
	nach_latin1(kurz, kl, sizeof kl);
	/* am Gerät neu gewählt: yd3app nimmt das frische Objekt aus der Liste, also nachtragen */
	if (tz.ist[0] && ms_jetzt() - tz.zuletzt > IN_MS(tz.liste && ms_jetzt() - tz.liste < IN_MS(120000) ? 5000 : 60000)) tz.ist[0] = 0;
	if (strcmp((char *)l, tz.soll)) { strcpy(tz.soll, (char *)l); tz.versuche = 0; }
	if (!strcmp(tz.soll, tz.ist) || tz.versuche > 4 || ms_jetzt() < tz.ab || (!tz.ist[0] && !in.titel[0])) return;
	tz_los(kl, l);
}

/* Name mit Leerzeichen als Platz für den Titel; tz_kuerzen() nimmt sie gleich nach dem Laden der Liste aus der Länge */
static void name_polster(const char *u, char *z, size_t n)
{
	size_t l, k = 0;
	name_kurz(u, z, n);
	if (!klein.n) return;
	for (const char *q = z; *q; q++) k += ((unsigned char)*q & 0xc0) != 0x80;
	for (l = strlen(z); k < TZ_MAX && l + 1 < n; k++) z[l++] = ' ';
	z[l] = 0;
}

static void tz_init(void)
{
	if (schrift_laden(&gross, "88591_140_50.qpf") < 0) gross.n = 0;
	if (schrift_laden(&klein, "88591_90_50.qpf") < 0) { klein.n = 0; protokoll('s', "Schrift nicht lesbar, kein Titel im Display"); }
}
