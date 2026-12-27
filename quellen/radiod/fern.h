/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * fern.h – Tasten der Infrarot-Fernbedienung belegen (Teil von geraet.h, nach internet.h und lauf.h), seit 3.2.
 *
 * Die Fernbedienung ist ein eigenes Eingabegerät (event1 "dw_irda_fw"), yd3app liest es mit. Damit yd3app auf belegte Tasten nicht
 * selbst reagiert ("Funktion ist nicht verfügbar", Musikrichtungen), nimmt radiod das Gerät per EVIOCGRAB für sich, aber nur in der
 * Senderansicht. In Menüs, im Standby und bei fremden Quellen gehen alle Tasten unverändert an yd3app.
 *
 * Nicht belegte Tasten werden weitergereicht: freigeben, "losgelassen" und "gedrückt" nachschicken (der Kernel verwirft einen zweiten
 * Druck ohne Loslassen), bis zum echten Loslassen frei lassen. So geht auch Vol+ gehalten. Am Gerät geprüft 26.12.26.
 * Die eigenen Ereignisse kommen auch bei radiod wieder an und werden über fern.eig übergangen.
 *
 * Beim Wecken sieht das Display aus wie die Senderansicht, nur mit Glocke: Snooze gehört dann immer yd3app.
 */
static const char *ferngeraet = "/dev/input/event1";
#define FERN_N 6
#define FERN_ES 12 /* erste Nummer in es_feld */
static const unsigned char fern_code[FERN_N] = { 3, 5, 12, 17, 16, 23 }; /* Reihenfolge wie in es_feld: ⏮ ⏭ ⏯ Genre Skip Snooze */
static struct { int fd, aus, zu, sperre, gehalten, eig_n, eig[8]; long long seit, eig_bis, wechsel; } fern = { .fd = -1 };

static void fern_ioctl(int zu)
{
	fern.zu = zu;
	if (nur_test) melde(fern.aus, 99, 0, zu); /* im Test spielt test_fern.py den Kernel */
	else ioctl(fern.fd, GRAB, zu);
}

static int fern_unten(int c) /* c < 0: irgendeine Taste */
{
	unsigned char b[96] = { 0 };
	if (nur_test) return c < 0 ? 0 : 1;
	if (ioctl(fern.fd, _IOC(_IOC_READ, 'E', 0x18, sizeof b), b) < 0) return 0; /* EVIOCGKEY */
	if (c >= 0) return b[c >> 3] >> (c & 7) & 1;
	for (int i = 0; i < 4; i++) if (b[i]) return 1;
	return 0;
}

static void fern_senden(int c, int w)
{
	if (fern.eig_n < (int)(sizeof fern.eig / sizeof *fern.eig)) fern.eig[fern.eig_n++] = c << 1 | w;
	fern.eig_bis = ms_jetzt() + 400;
	melde(nur_test ? fern.aus : fern.fd, 1, c, w);
}

/* echt: die Taste ist wirklich gedrückt und bleibt es bis zum Loslassen, sonst sähe yd3app einen zweiten Druck */
static void fern_weiter(int c, int echt)
{
	if (fern.zu) fern_ioctl(0);
	int unten = echt && fern_unten(c);
	if (unten) fern_senden(c, 0);
	fern_senden(c, 1);
	if (unten) { fern.gehalten = c; fern.seit = ms_jetzt(); return; }
	usleep(nur_test ? 1000 : 80000);
	fern_senden(c, 0);
}

/* Taste von radiod aus, etwa Stumm */
static int fern_druecken(int c)
{
	if (fern.fd < 0) return -1;
	fern_weiter(c, 0);
	return 0;
}

/* Glocke in der Kopfzeile (ab Zeile GL_Y); je nach weiteren Symbolen steht sie woanders */
#define GL_Y 2
static const unsigned short gl_bild[] = { 0x60, 0xf0, 0x1f8, 0x1f8, 0x1f8, 0x1f8, 0x3fc, 0x3fc, 0x60 };
static int fern_glocke(const unsigned char *b)
{
	for (int x = 20; x < 100; x++) {
		int i, n = (int)(sizeof gl_bild / sizeof *gl_bild);
		for (i = 0; i < n; i++) {
			unsigned w = 0;
			for (int k = 0; k < 11; k++) w = w << 1 | (b[(GL_Y + i) * 16 + ((x + k) >> 3)] >> (7 - ((x + k) & 7)) & 1);
			if (w != gl_bild[i]) break;
		}
		if (i == n) return 1;
	}
	return 0;
}

/* 0 = Menü oder Ähnliches, 1 = Senderansicht, 2 = Senderansicht mit Glocke (Wecker gestellt oder klingelt) */
static int fern_ansicht(void)
{
	unsigned char b[1024];
	int fd = open(anzeige, O_RDONLY);
	ssize_t n = fd < 0 ? -1 : read(fd, b, sizeof b);
	if (fd >= 0) close(fd);
	if (n != (ssize_t)sizeof b) return 0;
	/* Lautstärke: Linie auf 10, Rahmen des Balkens; liegt nur 2 s über der Senderansicht */
	if (bild_zeile(b, 10, 8, 120) == 113 && bild_zeile(b, 48, 16, 111) == 96 && !bild_zeile(b, 52, 0, 127)) return 1;
	if (bild_zeile(b, 11, 8, 120) != 113) return 0; /* Menüs haben die Linie auf Zeile 10 */
	if (bild_zeile(b, 52, 2, 22) == 21 && bild_zeile(b, 61, 2, 22) == 21) return 0; /* "Auto" am Suchlauf */
	return fern_glocke(b) ? 2 : 1;
}

/* wie fern_ansicht, aber auch während eines Senderwechsels: "Verbindung wird aufgebaut" soll schnelles Blättern nicht bremsen */
static int fern_offen(void)
{
	if (nav_an()) return 1;
	int a = fern_ansicht();
	if (a && in.da) fern.wechsel = 0;
	return a ? a : in.an && ms_jetzt() < fern.wechsel;
}

static int fern_belegt(void)
{
	for (int i = 0; i < FERN_N; i++) if (*es_feld[FERN_ES + i].w) return 1;
	return 0;
}

static int fern_quelle(void) { return radio_an && !such_an && (nav_an() || in.an || !ton_auf_internet()); }

/* n Sender weiter oder zurück, im Kreis; zählt vom gewünschten Sender aus, damit schnelles Drücken geht */
static int fern_blaettern(int d, const char **g)
{
	if (inet_aktiv()) {
		const struct isender *s = nav.wunsch || nav.pid ? &nav.s : &in.s;
		int i = 0;
		*g = "keine Internetsender gespeichert";
		if (!iliste_n) return -2;
		while (i < iliste_n && strcmp(iliste[i].url, s->url)) i++;
		return inet_spielen(i == iliste_n ? (d > 0 ? 1 : iliste_n) : (i + d + iliste_n) % iliste_n + 1, g);
	}
	struct favorit v[FAV_MAX];
	int n = fav_lesen(v), i = 0, k = nav_an() && nav.danach == D_KANAL ? nav.kanal : rt_kanal;
	*g = "keine Favoriten gespeichert";
	if (n < 1) return -2;
	while (i < n && v[i].kanal != k) i++;
	namen_ende(0);
	return kanal_setzen(v[i == n ? (d > 0 ? 0 : n - 1) : (i + d + n) % n].kanal);
}

static char inet_letzter[INET_URL]; /* zuletzt gehörter Internetsender, bleibt gespeichert */

static void fern_tun(int was)
{
	const char *g = "Radio ist aus oder beschäftigt";
	int k = 0, i = 0;
	if (was == 1 || was == 2) k = fern_blaettern(was == 1 ? 1 : -1, &g);
	else if (was == 3 && inet_aktiv()) { inet_stopp(); in.fehler[0] = 0; }
	else if (was == 3) {
		while (i < iliste_n && strcmp(iliste[i].url, inet_letzter)) i++;
		namen_ende(1);
		k = inet_spielen(i < iliste_n ? i + 1 : 1, &g);
	} else if (was == 4) {
		timer_bis = ms_jetzt() + 30 * 60000;
		protokoll('s', "Einschlaf-Timer: %ld min", 30L);
		lf_melden("Aus in 30 Minuten");
	} else if (was > 10 && was <= 10 + INET_MAX) { namen_ende(1); k = inet_spielen(was - 10, &g); }
	else if (was >= 1000 && was <= 1205) { namen_ende(0); k = kanal_setzen(was - 1000); }
	if (k) protokoll('r', "Fernbedienung: %s", g);
	else if (inet_aktiv()) fern.wechsel = ms_jetzt() + 15000;
}

static void fern_druck(int c)
{
	int zu = fern.zu;
	if (sperr_fd >= 0 && fern.sperre) { if (zu && (c == 22 || c == 23)) fern_weiter(c, 1); return; }
	for (int i = 0; i < FERN_N; i++) {
		int was = *es_feld[FERN_ES + i].w, a;
		if (fern_code[i] != c || !was || !fern_quelle()) continue;
		a = fern_offen();
		if (!a || (a == 2 && c == 23)) break;
		/* Umschalten und Timer nur einmal je Druck: der Treiber zerlegt langes Drücken in Stücke mit Pausen bis 0,25 s (gemessen) */
		static long long zuletzt;
		static int zuletzt_c;
		int noch = c == zuletzt_c && ms_jetzt() - zuletzt < 1200;
		zuletzt = ms_jetzt();
		zuletzt_c = c;
		if (noch && (was == 3 || was == 4)) return;
		fern_tun(was);
		return;
	}
	if (zu) fern_weiter(c, 1);
}

static void fern_lesen(void)
{
	struct ereignis e;
	while (fern.fd >= 0 && read(fern.fd, &e, sizeof e) == (ssize_t)sizeof e) {
		if (e.art != 1) continue;
		if (fern.eig_n && fern.eig[0] == (e.code << 1 | (e.wert == 1)) && e.wert != 2) { memmove(fern.eig, fern.eig + 1, sizeof fern.eig - sizeof *fern.eig); fern.eig_n--; continue; }
		if (!e.wert && fern.gehalten == e.code) fern.gehalten = 0;
		if (e.wert == 1) fern_druck(e.code);
	}
}

static void fern_takt(void) /* alle 0,5 s */
{
	int w[2];
	if (in.an && in.da && strcmp(inet_letzter, in.s.url)) {
		char p[160];
		snprintf(inet_letzter, sizeof inet_letzter, "%s", in.s.url);
		pfad(p, sizeof p, ablage, "internet-zuletzt");
		schreib_ganz(p, inet_letzter, strlen(inet_letzter));
	}
	stumm_hw = radio_an && !cinch() && regler("Line DAC Playback Switch", 0, w) == 0 && !w[0];
	if (fern.fd < 0) return;
	if (fern.eig_n && ms_jetzt() > fern.eig_bis) fern.eig_n = 0;
	/* Loslassen verpasst (echte Drücke dauern höchstens 0,7 s)? Der Kernel würde die Taste sonst endlos wiederholen */
	if (fern.gehalten && ms_jetzt() - fern.seit > 1200) { fern_senden(fern.gehalten, 0); fern.gehalten = 0; }
	fern_lesen();
	int gesperrt = sperr_fd >= 0 && fern.sperre, soll = radio_an && (gesperrt || (fern_belegt() && fern_quelle() && fern_offen()));
	if (soll == fern.zu || fern.gehalten || fern.eig_n || fern_unten(-1)) return;
	fern_ioctl(soll);
}

static void fern_init(void)
{
	char p[160];
	if (probelauf) return;
	pfad(p, sizeof p, ablage, "internet-zuletzt");
	ssize_t n = lies_ganz(p, inet_letzter, sizeof inet_letzter);
	inet_letzter[n > 0 ? n : 0] = 0;
	if (nur_test) { snprintf(p, sizeof p, "%s-aus", ferngeraet); if ((fern.aus = open(p, O_RDWR | O_NONBLOCK)) < 0) return; }
	fern.fd = open(ferngeraet, O_RDWR | O_NONBLOCK | O_CLOEXEC);
}
