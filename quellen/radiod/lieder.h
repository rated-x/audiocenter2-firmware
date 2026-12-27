/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * lieder.h – gespielte Titel merken (Teil von geraet.h), seit radiod 1.5. UKW aus dem Radiotext, Internet aus dem Strom.
 * Gemerkt wird nur, was wie "Interpret - Titel" aussieht. Liegt im Arbeitsspeicher und wird höchstens alle 20 min,
 * beim Ausschalten und beim Beenden nach ABLAGE/lieder geschrieben ("Uhr<TAB>Quelle<TAB>Text").
 */
#define LIED_MAX 200
#define LIED_TEXT 130
static struct lied { long uhr, bis; char quelle[INET_NAME], text[LIED_TEXT]; } lied[LIED_MAX]; /* älteste zuerst */
static int lied_n, lied_neu_da;
static long long lied_gesichert;

static int ist_lied(const char *t)
{
	static const char *nicht[] = { "www.", "http", "hotline", "whatsapp", "telefon", "nachrichten", "wetter", "verkehr", "playlist",
		"show mit", "abendshow", "morgenshow", "morningshow", "das beste", "die besten", "mehr musik", "jetzt im radio", 0 };
	const char *a = strstr(t, " - "), *z;
	int l = 3, ziffern = 0;
	if (!a) a = strstr(t, " / ");
	if (!a && (a = strstr(t, " \xe2\x80\x93 "))) l = 5;
	if (!a || a - t < 2 || strlen(a + l) < 2) return 0;
	for (int i = 0; nicht[i]; i++) if (strcasestr(t, nicht[i])) return 0;
	for (z = t; *z; z++) { ziffern = *z >= '0' && *z <= '9' ? ziffern + 1 : 0; if (ziffern > 4) return 0; } /* Telefonnummer */
	return 1;
}

static void lied_neu(const char *quelle, const char *text)
{
	char t[LIED_TEXT];
	long u = (long)time(0);
	size_t n = 0, q = strlen(quelle);
	if (u < UHR_MIN) return;
	for (; *text == ' '; text++) ;
	for (; *text && n < sizeof t - 1; text++) if ((unsigned char)*text >= 32 && !(*text == ' ' && n && t[n - 1] == ' ')) t[n++] = *text;
	while (n && (t[n - 1] == ' ' || (*text && (t[n - 1] & 0xc0) == 0x80))) n--; /* gekürzt: kein halbes Zeichen */
	if (*text && n && (unsigned char)t[n - 1] >= 0xc0) n--;
	t[n] = 0;
	if (!ist_lied(t) || (q && !strncasecmp(t, quelle, q))) return;
	for (int i = lied_n - 1; i >= 0 && u - lied[i].bis < 900; i--) {
		if (strcmp(lied[i].quelle, quelle)) continue;
		if (!strcmp(lied[i].text, t)) { lied[i].bis = u; return; }
		size_t l = strlen(lied[i].text);
		if (i == lied_n - 1 && u - lied[i].bis < 60 && !strncmp(lied[i].text, t, l)) { strcpy(lied[i].text, t); lied[i].bis = u; lied_neu_da = 1; return; } /* war erst halb empfangen */
	}
	if (lied_n == LIED_MAX) memmove(lied, lied + 1, sizeof *lied * --lied_n);
	struct lied *x = &lied[lied_n++];
	x->uhr = x->bis = u;
	snprintf(x->quelle, sizeof x->quelle, "%s", quelle);
	strcpy(x->text, t);
	lied_neu_da = 1;
}

static void lied_sichern(void)
{
	static char b[LIED_MAX * (LIED_TEXT + INET_NAME + 14)];
	char p[160];
	int l = 0;
	if (!lied_neu_da) return;
	for (int i = 0; i < lied_n; i++) l += snprintf(b + l, sizeof b - (size_t)l, "%ld\t%s\t%s\n", lied[i].uhr, lied[i].quelle, lied[i].text);
	mkdir(ablage, 0755);
	pfad(p, sizeof p, ablage, "lieder");
	if (schreib_ganz(p, b, (size_t)l) == 0) lied_neu_da = 0;
	lied_gesichert = ms_jetzt();
}

static void lied_zeit(long sprung) /* Uhr ging um sprung Sekunden vor: Einträge aus der Zukunft geraderücken */
{
	long u = (long)time(0);
	for (int i = 0; i < lied_n; i++) if (lied[i].uhr > u + 3600) { lied[i].uhr -= sprung; lied[i].bis -= sprung; }
}

static void lied_laden(void)
{
	static char b[LIED_MAX * (LIED_TEXT + INET_NAME + 14)];
	char p[160], *z, *e, *q, *t;
	pfad(p, sizeof p, ablage, "lieder");
	lied_gesichert = ms_jetzt();
	if (lies_ganz(p, b, sizeof b) < 0) return;
	for (z = b; *z && lied_n < LIED_MAX; z = e + 1) {
		if (!(e = strchr(z, '\n'))) break;
		*e = 0;
		if (!(q = strchr(z, '\t')) || !(t = strchr(q + 1, '\t'))) continue;
		*q = *t = 0;
		lied[lied_n].uhr = lied[lied_n].bis = atol(z);
		snprintf(lied[lied_n].quelle, INET_NAME, "%s", q + 1);
		snprintf(lied[lied_n++].text, LIED_TEXT, "%s", t + 1);
	}
}

static void lied_takt(void) /* alle 0,5 s: Radiotext bei UKW */
{
	static char alt[65];
	static int alt_k = -1;
	static long long seit;
	static struct out o; /* Umwandlung RDS-Zeichen nach UTF-8 */
	/* Halb empfangene Texte füllen sich nach und nach ("sd s - Touch me"), deshalb zählt erst, was 5 s so bleibt */
	if (in.an || !radio_an || alt_k != rt_kanal || strcmp(alt, rt_stabil)) {
		strcpy(alt, rt_stabil);
		alt_k = rt_kanal;
		seit = rt_stabil[0] && !in.an && radio_an ? ms_jetzt() : 0;
	}
	if (seit && ms_jetzt() - seit >= (nur_test ? 1000 : 5000)) {
		char q[INET_NAME];
		seit = 0;
		o.n = 0;
		for (const unsigned char *s = (const unsigned char *)rt_stabil; *s; s++) if (*s < 0x80) put(&o, "%c", *s); else put_utf8(&o, ebu[*s - 0x80]);
		if (sname_von(rt_kanal)[0]) snprintf(q, sizeof q, "%s", sname_von(rt_kanal));
		else snprintf(q, sizeof q, "%d,%d MHz", (875 + rt_kanal) / 10, (875 + rt_kanal) % 10);
		lied_neu(q, o.b);
	}
	if (lied_neu_da && ms_jetzt() - lied_gesichert > (nur_test ? 2000 : 1200000)) lied_sichern();
}

static void lied_json(struct out *o)
{
	put(o, "{\"max\":%d,\"lieder\":[", LIED_MAX);
	for (int i = lied_n - 1; i >= 0 && o->n < sizeof o->b - 600; i--) {
		put(o, "%s{\"uhr\":%ld,\"quelle\":", i < lied_n - 1 ? "," : "", lied[i].uhr);
		put_jstr(o, lied[i].quelle, INET_NAME, 0);
		put(o, ",\"text\":");
		put_jstr(o, lied[i].text, LIED_TEXT, 0);
		put(o, "}");
	}
	put(o, "]}");
}
