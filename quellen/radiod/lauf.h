/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * lauf.h – Laufschrift des Radiotexts bei UKW (Teil von geraet.h), seit radiod 1.9
 *
 * yd3app holt den Radiotext alle 5 s und will nur bei geändertem Text neu anfangen. Es leert den gemerkten alten Text aber
 * unmittelbar vor dem Vergleich (0xa1958 ruft 0xa0884), also springt die Laufschrift alle 5 s zurück. Zwei Eingriffe im
 * Arbeitsspeicher von yd3app, der Flash bleibt unverändert:
 *  1. Ist die UKW-Ansicht schon offen, entfällt das Leeren. Der Platz dafür kommt von einer Protokollausgabe.
 *  2. yd3app liest statt der Treiberdatei (die bei jeder Wiederholung geleert und stückweise gefüllt wird) den beruhigten
 *     Text aus lf_datei. Die Datei muss immer da sein: fehlt sie, stürzt yd3app ab (fclose(NULL)).
 * Geschrieben wird nur, wenn alle Stellen genau den erwarteten Inhalt haben.
 */
static const struct { unsigned adr, alt, neu; } lf_code[] = { /* Reihenfolge: jeder Zwischenstand ist lauffähig */
	{ 0xa18e4, 0xe58d5000, 0xea000006 }, /* b 0xa1904  Protokollausgabe überspringen */
	{ 0xa18e8, 0xe591200c, 0xe5903034 }, /* ldr r3, [r0, #52]  offene Ansicht */
	{ 0xa18ec, 0xe1a03007, 0xe1530001 }, /* cmp r3, r1 */
	{ 0xa18f0, 0xe98d0204, 0x012fff1e }, /* bxeq lr */
	{ 0xa18f4, 0xe3a00010, 0xeafffbe2 }, /* b 0xa0884 */
	{ 0xa1958, 0xebfffbc9, 0xebffffe2 }, /* bl 0xa18e8 */
};
#define LF_CODE (sizeof lf_code / sizeof *lf_code)
#define LF_PFAD 0x1e37f8u
#define LF_PLATZ 53
static const char lf_alt[LF_PLATZ] = "/sys/devices/virtual/video4linux/radio0/rdsradiotext";
static char lf_datei[LF_PLATZ] = "/tmp/radiod-rt";
static struct { pid_t kind; int ziel, fd, kanal, versuche; long long ab, bis, wechsel; char ist[65]; } lf = { .fd = -1, .kanal = -1 };

/* Kindprozess: 0 eingetragen (oder schon da), 3 andere Fassung von yd3app, 4 später noch einmal */
static int lf_eintragen(int pid)
{
	char p[64], pfad[LF_PLATZ];
	unsigned w[LF_CODE];
	int st, r = 4;
	if (ptrace(PTRACE_ATTACH, pid, 0, 0) < 0) return 4;
	if (waitpid(pid, &st, __WALL) != pid || !WIFSTOPPED(st)) return 4;
	snprintf(p, sizeof p, "/proc/%d/mem", pid);
	int m = open(p, O_RDONLY);
	if (m < 0) goto ende;
	r = 3;
	if (pread(m, pfad, sizeof pfad, LF_PFAD) != (ssize_t)sizeof pfad) goto ende;
	for (size_t i = 0; i < LF_CODE; i++) {
		if (pread(m, &w[i], 4, lf_code[i].adr) != 4) goto ende;
		if (w[i] != lf_code[i].alt && w[i] != lf_code[i].neu) goto ende;
	}
	if (memcmp(pfad, lf_alt, sizeof pfad) && strncmp(pfad, lf_datei, sizeof pfad)) goto ende;
	r = 4;
#ifdef __arm__
	unsigned reg[18];
	if (ptrace(PTRACE_GETREGS, pid, 0, reg) < 0 || (reg[15] >= 0xa18e0 && reg[15] < 0xa1904)) goto ende; /* steht gerade dort */
#endif
	for (size_t i = 0; i < LF_CODE; i++)
		if (w[i] != lf_code[i].neu && tz_poke(pid, lf_code[i].adr, &lf_code[i].neu, 4) < 0) goto ende;
	if (!strncmp(pfad, lf_datei, sizeof pfad) || tz_poke(pid, LF_PFAD, lf_datei, sizeof lf_datei) == 0) r = 0;
ende:
	ptrace(PTRACE_DETACH, pid, 0, 0);
	return r;
}

/* RDS-Zeichen nach Latin-1, mit Nullbytes aufgefüllt in einem Zug schreiben: yd3app liest nie einen halben Text */
static int lf_schreiben(const char *t)
{
	char u[200], b[65];
	unsigned char l[65];
	int n = 0;
	for (; *t && n < 190; t++) {
		unsigned c = (unsigned char)*t;
		if (c < 0x20) c = ' ';
		if (c >= 0x80) c = ebu[c - 0x80];
		if (c < 0x80) u[n++] = (char)c;
		else if (c < 0x800) { u[n++] = (char)(0xc0 | c >> 6); u[n++] = (char)(0x80 | (c & 63)); }
		else { u[n++] = (char)(0xe0 | c >> 12); u[n++] = (char)(0x80 | (c >> 6 & 63)); u[n++] = (char)(0x80 | (c & 63)); }
	}
	u[n] = 0;
	nach_latin1(u, l, sizeof l);
	memset(b, 0, sizeof b);
	strcpy(b, (char *)l);
	if (lf.fd < 0) lf.fd = open(lf_datei, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	return lf.fd >= 0 && pwrite(lf.fd, b, sizeof b, 0) == (ssize_t)sizeof b ? 0 : -1;
}

/* so lange braucht ein Durchlauf: 6 Punkte alle 0,8 s, dazu bis 5 s, bis yd3app den Text holt */
static int lf_dauer(const char *t)
{
	int w = 0;
	for (; *t; t++) { int c = (unsigned char)*t; w += c < 0x80 && klein.g[c].vor ? klein.g[c].vor : 6; }
	return 6000 + (w > 124 ? w / 6 * 800 : 2000);
}

/* kurze Meldung von radiod in der Textzeile bei UKW */
static int lf_meldung;
static void lf_melden(const char *text)
{
	if (inet_aktiv() || lf.fd < 0 || lf_schreiben(text) < 0) return;
	snprintf(lf.ist, sizeof lf.ist, "%s", text);
	lf.kanal = rt_kanal; /* ein eben erst gewechselter Sender soll die Meldung nicht löschen */
	lf.wechsel = 0;
	lf.bis = ms_jetzt() + IN_MS(9000);
	lf_meldung = 1;
}

static void lf_text(void)
{
	long long t = ms_jetzt();
	if (rt_kanal != lf.kanal) { /* der Kanal liest sich ab und zu kurz als 0 */
		if (!lf.wechsel) lf.wechsel = t;
		if (t - lf.wechsel < IN_MS(1500)) return;
		lf.kanal = rt_kanal;
		lf.bis = 0;
		if (lf.ist[0] && strcmp(lf.ist, rt_stabil) && lf_schreiben("") == 0) lf.ist[0] = 0;
	}
	lf.wechsel = 0;
	if (lf_meldung && t >= lf.bis) { lf_meldung = 0; if (!rt_stabil[0]) { lf_schreiben(""); lf.ist[0] = 0; } }
	if (!rt_stabil[0] || !strcmp(rt_stabil, lf.ist) || t < lf.bis) return;
	if (lf_schreiben(rt_stabil) < 0) return;
	strcpy(lf.ist, rt_stabil);
	lf.bis = t + IN_MS(lf_dauer(lf.ist));
}

static void lf_takt(void) /* alle 0,5 s */
{
	int st;
	if (!klein.n || lf.fd < 0) return;
	lf_text();
	if (lf.kind) {
		pid_t w = waitpid(lf.kind, &st, WNOHANG);
		if (!w) return;
		lf.kind = 0;
		int r = w > 0 && WIFEXITED(st) ? WEXITSTATUS(st) : 4;
		if (r == 4) { kill(lf.ziel, SIGCONT); lf.ab = ms_jetzt() + IN_MS(5000); if (++lf.versuche < 5) lf.ziel = 0; }
		if (r == 3) protokoll('s', "Laufschrift bleibt wie sie ist: unbekannte Fassung der Oberfläche");
		return;
	}
	if (ms_jetzt() < lf.ab || tz.kind) return;
	if (lf.ziel && kill(lf.ziel, 0) == 0) return; /* erledigt, bis yd3app neu startet */
	if (lf.ziel) lf.versuche = 0;
	lf.ab = ms_jetzt() + IN_MS(5000);
	if ((lf.ziel = tz_pid_suchen()) <= 0) { lf.ziel = 0; return; }
	pid_t c = fork();
	if (!c) {
		for (int i = 3; i < 64; i++) close(i);
		signal(SIGALRM, SIG_DFL);
		alarm(3);
		_exit(lf_eintragen(lf.ziel));
	}
	if (c > 0) lf.kind = c; else lf.ziel = 0;
}

static void lf_init(void)
{
	if (probelauf) return;
	if (nur_test) snprintf(lf_datei, sizeof lf_datei, "%s/radiod-rt", ablage);
	/* yd3app zeigt nach einem Neustart von radiod den bisherigen Text weiter, bis ein neuer da ist */
	lf.fd = open(lf_datei, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	lf.ab = ms_jetzt() + IN_MS(8000); /* yd3app erst hochfahren lassen */
	char b[65];
	if (lf.fd >= 0 && pread(lf.fd, b, sizeof b, 0) != (ssize_t)sizeof b) lf_schreiben("");
}
