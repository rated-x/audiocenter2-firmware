/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * tmc.h – Verkehrsmeldungen (TMC, RDS-Gruppe 8A, ISO 14819-1) in Text übersetzen (Teil von geraet.h), seit 2.1. Nur fürs Webinterface.
 *
 * Orte und Ereignistexte stehen in tmc.dat (tmc_tabelle.py; Quelle: Bundesanstalt für Straßenwesen, LCL 22.0 und ECL 4.01, CC BY 4.0).
 * Gelesen wird immer nur der gebrauchte Eintrag, die Datei liegt nie ganz im Arbeitsspeicher. Fehlt sie, gibt es keine Meldungen.
 * Übersetzt wird nur, wenn der Sender die deutsche Ortsliste ansagt (3A, LTN 1). LTN 0 hieße verschlüsselt.
 */
static const char *tmc_datei = "/yd3/zusatz/tmc.dat";
#define TMC_MAX 60
#define TMC_ALT (nur_test ? 25000 : 20 * 60000) /* jede Meldung kommt etwa im Minutentakt wieder */
struct tmc_ort { unsigned strasse, name; unsigned short neg, pos; unsigned char art, frei[3]; };
struct tmc_ereignis { unsigned t[3]; unsigned char q, klasse, gerichtet, aufhebung; }; /* t: ohne Zahl, bei 1, mit Zahl */
_Static_assert(sizeof(struct tmc_ort) == 16 && sizeof(struct tmc_ereignis) == 16, "tmc.dat");
static struct { char kopf[8]; unsigned ort, ereignis, zusatz, text, ende, frei; } tk; /* 32 Bytes */
static int tmc_fd = -1;
struct meldung {
	int ort, neg, ext, klasse, voll, umleitung, andersrum, laenge, tempo, ab, bis, ne, nz, pi;
	struct { int code, q; } e[4];
	int z[4];
	long uhr;
	long long letzt;
};
static struct meldung tm_l[TMC_MAX];
static int tm_n, tm_unbekannt;
static struct { int ci, y, z, von, maske; unsigned teil[4]; long long t; } tt = { .ci = -1 }; /* Meldung aus mehreren Gruppen */

static void tmc_init(void)
{
	tmc_fd = open(tmc_datei, O_RDONLY | O_CLOEXEC);
	if (tmc_fd >= 0 && (pread(tmc_fd, &tk, sizeof tk, 0) != (ssize_t)sizeof tk || memcmp(tk.kopf, "RM50TMC1", 8))) { close(tmc_fd); tmc_fd = -1; }
}

static int tmc_ort(int c, struct tmc_ort *o)
{
	return c <= 0 || c > 65535 || tmc_fd < 0 || pread(tmc_fd, o, sizeof *o, (off_t)tk.ort + c * 16L) != (ssize_t)sizeof *o || !o->art ? -1 : 0;
}

static int tmc_ereignis(int c, struct tmc_ereignis *e)
{
	return c <= 0 || c > 2047 || tmc_fd < 0 || pread(tmc_fd, e, sizeof *e, (off_t)tk.ereignis + c * 16L) != (ssize_t)sizeof *e || !e->t[0] ? -1 : 0;
}

static void tmc_text(unsigned p, char *b, size_t n)
{
	ssize_t k = p && tmc_fd >= 0 && p < tk.ende - tk.text ? pread(tmc_fd, b, n - 1, (off_t)tk.text + p) : 0;
	b[k > 0 ? k : 0] = 0; /* die Texte in der Datei enden mit 0 */
}

static void tmc_merken(struct meldung *m)
{
	struct tmc_ereignis e;
	struct tmc_ort o;
	int i;
	if (m->e[0].code == 2047 || !m->ort || tmc_ereignis(m->e[0].code, &e) < 0) return; /* 2047: Null-Meldung */
	if (tmc_ort(m->ort, &o) < 0) { tm_unbekannt++; return; }
	m->klasse = e.klasse;
	m->letzt = ms_jetzt();
	m->uhr = (long)time(0);
	m->pi = gr.pi;
	for (i = 0; i < tm_n && !(tm_l[i].ort == m->ort && tm_l[i].neg == m->neg && tm_l[i].klasse == m->klasse); i++) ;
	if (e.aufhebung) { if (i < tm_n) tm_l[i] = tm_l[--tm_n]; return; }
	if (i < tm_n) {
		m->uhr = tm_l[i].e[0].code == m->e[0].code && tm_l[i].ext == m->ext ? tm_l[i].uhr : m->uhr;
		/* Folgegruppen fehlten diesmal: die vollständige Fassung behalten */
		if (!m->voll && tm_l[i].voll && tm_l[i].e[0].code == m->e[0].code && tm_l[i].ext == m->ext) { tm_l[i].letzt = m->letzt; return; }
	} else if (tm_n < TMC_MAX) i = tm_n++;
	else for (int j = i = 0; j < tm_n; j++) if (tm_l[j].letzt < tm_l[i].letzt) i = j;
	tm_l[i] = *m;
}

static void tmc_grund(struct meldung *m, int y, int z)
{
	memset(m, 0, sizeof *m);
	m->ort = z;
	m->neg = y >> 14 & 1;
	m->ext = y >> 11 & 7;
	m->e[0].code = y & 2047;
	m->e[0].q = m->ab = m->bis = -1;
	m->ne = 1;
}

/* Zusatzangaben der Folgegruppen: je 4 Bit Art, dann ein Wert fester Länge */
static void tmc_folge(struct meldung *m)
{
	static const unsigned char lang[16] = { 3, 3, 5, 5, 5, 8, 8, 8, 8, 11, 16, 16, 16, 16, 0, 0 };
	int n = tt.von * 28, p = 0;
#define BITS(k) ({ int v_ = 0; for (int j_ = 0; j_ < (k); j_++, p++) v_ = v_ << 1 | (tt.teil[p / 28] >> (27 - p % 28) & 1); v_; })
	while (p + 4 <= n) {
		int a = BITS(4);
		if (p + lang[a] > n) break;
		int w = BITS(lang[a]);
		/* Steuercodes; an echten Meldungen geprüft (25.12.26): 5 steht bei fast jeder Sperrung */
		if (a == 1 && w == 2) m->andersrum = 1;
		if (a == 1 && w == 5) m->umleitung = 1;
		if (a == 1 && w == 6) m->ext += 8;
		if (a == 1 && w == 7) m->ext += 16;
		if (a == 2) m->laenge = w ? w <= 10 ? w : w <= 15 ? 2 * w - 10 : 5 * w - 55 : 101; /* 101: über 100 km */
		if (a == 3) m->tempo = 5 * w;
		if (a == 4 || a == 5) m->e[m->ne - 1].q = w ? w : a == 4 ? 32 : 256;
		if (a == 6 && w && m->nz < 4) m->z[m->nz++] = w;
		if (a == 7) m->ab = w;
		if (a == 8) m->bis = w;
		if (a == 9 && w && m->ne < 4) { m->e[m->ne].code = w; m->e[m->ne++].q = -1; }
	}
#undef BITS
	m->voll = 1;
}

static void tmc_gruppe(int b, int y, int z)
{
	struct meldung m;
	int ci = b & 7;
	long long t = ms_jetzt();
	if (gr.ltn != 1 || (gr.pi >> 12 != 0xd && gr.pi >> 12 != 1) || b & 16) return; /* Bit 4: Angaben zum Tuner, keine Meldung */
	if (b & 8) {
		tmc_grund(&m, y, z);
		m.umleitung = y >> 15 & 1;
		m.voll = 1;
		tmc_merken(&m);
	} else if (y >> 15) {
		if (tt.ci == ci && tt.y == y && tt.z == z && t - tt.t < 15000) return; /* Wiederholung, Folgegruppen weiter sammeln */
		memset(&tt, 0, sizeof tt);
		tt.ci = ci; tt.y = y; tt.z = z; tt.t = t;
		tmc_grund(&m, y, z);
		tmc_merken(&m);
	} else if (tt.ci == ci && t - tt.t < 15000) {
		int rest = y >> 12 & 3, i;
		if (y >> 14 & 1) { if (tt.von && tt.von != rest + 1) tt.maske = 0; tt.von = rest + 1; i = 0; }
		else i = tt.von - 1 - rest;
		if (!tt.von || i < 0 || (i == 0 && !(y >> 14 & 1)) || tt.maske >> i & 1) return;
		tt.teil[i] = (unsigned)(y & 0xfff) << 16 | (unsigned)z;
		tt.maske |= 1 << i;
		if (tt.maske != (1 << tt.von) - 1) return;
		tmc_grund(&m, tt.y, tt.z);
		tmc_folge(&m);
		tmc_merken(&m);
	}
}

/* ---------- Ausgabe ---------- */

static void tmc_zahl(int art, int q, char *b, size_t n) /* Tabelle "Quantifier Codes" der ECL */
{
	b[0] = 0;
	if (art == 0) snprintf(b, n, "%d", q <= 28 ? q : 2 * q - 28);
	else if (art == 1) snprintf(b, n, "%d", q <= 4 ? q : q <= 13 ? (q - 4) * 10 : (q - 12) * 50);
	else if (art == 2) snprintf(b, n, "unter %d m", q * 10);
	else if (art == 3) snprintf(b, n, "%d %%", q == 32 ? 0 : q * 5);
	else if (art == 4) snprintf(b, n, "%d km/h", q * 5);
	else if (art == 5) {
		int std = q <= 22 ? q - 10 : (q - 20) * 6;
		if (q <= 10) snprintf(b, n, "bis zu %d Minuten", q * 5);
		else snprintf(b, n, "bis zu %d Stunde%s", std, std == 1 ? "" : "n");
	} else if (art == 6) snprintf(b, n, "%d °C", q - 51);
	else if (art == 7) snprintf(b, n, "%d:%02d Uhr", (q - 1) / 6, (q - 1) % 6 * 10);
	else if (art == 8 || art == 9) {
		int z = q <= 100 ? q : 5 * q - 400; /* Zehntel */
		snprintf(b, n, z % 10 ? "%d,%d %s" : "%d%.0d %s", z / 10, z % 10, art == 8 ? "t" : "m");
	} else if (art == 10) snprintf(b, n, "%d mm", q);
}

static void ersetzen(char *t, size_t n, const char *was, const char *durch)
{
	char *p = strstr(t, was), r[400];
	if (!p) return;
	size_t w = strlen(was);
	if (!*durch && p[w] == ' ') w++;
	snprintf(r, sizeof r, "%s", p + w);
	snprintf(p, n - (size_t)(p - t), "%s%s", durch, r);
}

static void tmc_satz(const struct meldung *m, int i, char *b, size_t n)
{
	struct tmc_ereignis e;
	char z[40], l[24] = "";
	b[0] = 0;
	if (tmc_ereignis(m->e[i].code, &e) < 0) return;
	int q = m->e[i].q, w = q < 0 || !e.t[2] || e.q > 10 ? 0 : q == 1 && e.q < 2 && e.t[1] ? 1 : 2;
	tmc_text(e.t[w], b, n);
	z[0] = 0;
	if (w == 2) tmc_zahl(e.q, q, z, sizeof z);
	ersetzen(b, n, "(Q)", z);
	if (!i && m->laenge) snprintf(l, sizeof l, m->laenge > 100 ? "über 100 km" : "%d km", m->laenge);
	int hat = strstr(b, "(L)") != 0;
	ersetzen(b, n, "(L)", l);
	if (l[0] && !hat) { size_t k = strlen(b); snprintf(b + k, n - k, " auf %s Länge", l); }
	if (b[0] >= 'a' && b[0] <= 'z') b[0] = (char)(b[0] - 32);
	else if (b[0] == (char)0xc3 && (unsigned char)b[1] >= 0xa0) b[1] = (char)(b[1] - 32); /* ä ö ü */
}

static void tmc_zeit(int w, char *b, size_t n) /* Anfangs- und Endezeiten; 96 bis 200 (Tage voraus) sind selten und bleiben weg */
{
	static const char *mon[] = { "Januar", "Februar", "März", "April", "Mai", "Juni", "Juli", "August", "September", "Oktober", "November", "Dezember" };
	b[0] = 0;
	if (w >= 0 && w <= 95) snprintf(b, n, "%d:%02d Uhr", w / 4, w % 4 * 15);
	else if (w >= 201 && w <= 231) snprintf(b, n, "zum %d. des Monats", w - 200);
	else if (w >= 232 && w <= 255) snprintf(b, n, "%s %s", w & 1 ? "Ende" : "Mitte", mon[(w - 232) / 2]);
}

static void tmc_json(struct out *o)
{
	long long t = ms_jetzt();
	char b[600], c[80];
	for (int i = 0; i < tm_n; ) if (t - tm_l[i].letzt > TMC_ALT) tm_l[i] = tm_l[--tm_n]; else i++;
	put(o, "{\"tabelle\":%s,\"ortsliste\":%d,\"unbekannt\":%d,\"meldungen\":[", tmc_fd >= 0 ? "true" : "false", gr.ltn, tm_unbekannt);
	for (int i = 0, k = 0; i < tm_n && o->n < sizeof o->b - 4000; i++) { /* sonst würde die Antwort mitten im Satz enden */
		const struct meldung *m = &tm_l[i];
		struct tmc_ort a, x;
		struct tmc_ereignis e;
		int z = m->ort;
		if (tmc_ort(m->ort, &a) < 0 || tmc_ereignis(m->e[0].code, &e) < 0) continue;
		for (int j = 0; j < m->ext; j++) {
			if (tmc_ort(z, &x) < 0) break;
			int w = m->neg ? x.neg : x.pos;
			if (!w || tmc_ort(w, &x) < 0) break;
			z = w;
		}
		put(o, "%s{\"code\":%d,\"ort\":%d,\"neg\":%d,\"strasse\":", k++ ? "," : "", m->e[0].code, m->ort, m->neg);
		tmc_text(a.strasse, b, sizeof b); put_jstr(o, b, sizeof b, 0);
		put(o, ",\"nach\":");
		tmc_text(a.name, b, sizeof b); put_jstr(o, b, sizeof b, 0);
		put(o, ",\"von\":");
		b[0] = 0;
		if (z != m->ort && tmc_ort(z, &x) == 0) tmc_text(x.name, b, sizeof b);
		put_jstr(o, b, sizeof b, 0);
		/* gefahren wird von "von" nach "nach". Ob nur eine Richtung betroffen ist, kann eine Folgegruppe
		   umkehren, deshalb erst nach vollständigem Empfang */
		put(o, ",\"gerichtet\":%s,\"text\":[", m->voll && (e.gerichtet == 1) != m->andersrum ? "true" : "false");
		for (int j = 0; j < m->ne; j++) { tmc_satz(m, j, b, sizeof b); if (b[0]) { put(o, j ? "," : ""); put_jstr(o, b, sizeof b, 0); } }
		put(o, "],\"zusatz\":[");
		int nz = 0, uml = 0;
		for (int j = 0; j < m->nz; j++) {
			unsigned p = 0;
			if (pread(tmc_fd, &p, 4, (off_t)tk.zusatz + m->z[j] * 4L) != 4 || !p) continue;
			tmc_text(p, b, sizeof b);
			uml |= strstr(b, "mleitung") != 0;
			put(o, nz++ ? "," : ""); put_jstr(o, b, sizeof b, 0);
		}
		if (m->tempo) put(o, "%s\"höchstens %d km/h\"", nz++ ? "," : "", m->tempo);
		if (m->umleitung && !uml) put(o, "%s\"Umleitung empfohlen\"", nz++ ? "," : "");
		tmc_zeit(m->ab, c, sizeof c); if (c[0]) put(o, "%s\"ab %s\"", nz++ ? "," : "", c);
		tmc_zeit(m->bis, c, sizeof c); if (c[0]) put(o, "%s\"bis %s\"", nz++ ? "," : "", c);
		put(o, "],\"seit\":%ld,\"alt_s\":%ld}", m->uhr, (long)((t - m->letzt) / 1000));
	}
	put(o, "]}");
}
