/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ukw.h – sauberer UKW-Ton bei kleiner Lautstärke und fester Pegel am Cinch-Ausgang (Teil von geraet.h), seit 2.6.
 *
 * Bei UKW regelt das Originalsystem die Lautstärke im Tuner (TEA5991, Tabelle fm_vol_tab im Treiber). Klein gestellt rechnet er unsauber:
 * Die Störung liegt bei Stufe 2 nur 23 dB unter der Musik, ab Stufe 14 über 50 dB (gemessen 26.12.26, hörbar als Wummern).
 * Darum bleibt der Tuner auf 1..13 bei der Stufe 14, und der Tonchip dahinter dämpft um genau den fehlenden Betrag.
 *
 * Geändert wird nur die Tabelle im Arbeitsspeicher und nur, wenn Kernel und alle Werte genau passen. Ohne radiod bleibt es beim Original,
 * das Radio wird also nie unerwartet laut. yd3app stellt die Dämpfung nur beim Hochfahren; Änderungen meldet der Kernel sofort.
 */
#define KMEM_UKW 0xc029f458LL
#define UKW_AB 14
static const unsigned uk_alt[33] = { 0, 61, 98, 196, 310, 391, 492, 621, 778, 982, 1239, 1560, 1958, 2473, 3039, 3112, 3407, 3920, 4292, 4935, 6204,
	6802, 7818, 9842, 12098, 12392, 15240, 17097, 19639, 24714, 29369, 31106, 32767 };
/* halbe Dezibel: 40·log10(3039/uk_alt[v]); bei 0 wie bei 1, damit 0 -> 1 nicht knallt */
static const unsigned char uk_dae[UKW_AB] = { 68, 68, 60, 48, 40, 36, 32, 28, 24, 20, 16, 12, 8, 4 };
static struct { int fd, stand; } uk = { -1, 0 }; /* stand: 0 offen, 1 sauber, -1 passt nicht */

static int uk_tabelle(int schreiben, unsigned *t)
{
	char p[200];
	pfad(p, sizeof p, ablage, "fm_vol_tab");
	int fd = open(nur_test ? p : kmem, schreiben ? O_RDWR : O_RDONLY);
	if (fd < 0) return -1;
	off_t o = nur_test ? 0 : (off_t)KMEM_UKW;
	size_t n = schreiben ? UKW_AB * sizeof *t : 33 * sizeof *t;
	ssize_t k = schreiben ? pwrite(fd, t, n, o) : pread(fd, t, n, o);
	close(fd);
	return k == (ssize_t)n ? 0 : -1;
}

/* 1 = schon geändert, 0 = Original, -1 = unbekannt */
static int uk_lesen(void)
{
	unsigned t[33];
	if ((!kern_ok && !nur_test) || uk_tabelle(0, t) < 0 || t[0]) return -1;
	int alt = 1, neu = 1;
	for (int i = 1; i < 33; i++) { alt &= t[i] == uk_alt[i]; neu &= t[i] == uk_alt[i < UKW_AB ? UKW_AB : i]; }
	return alt ? 0 : neu ? 1 : -1;
}

/* Lautsprecher und Klinke immer zusammen, dann ist Umstecken egal. Cinch spielt fest auf 32 und braucht keine Dämpfung */
static void uk_daempfen(int v)
{
	static const struct { const char *name; int voll; } r[2] = { { "Line PGA Bypass Playback Volume", 127 }, { "HP PGA Bypass Playback Volume", 121 } };
	int d = v < UKW_AB ? uk_dae[v < 0 ? 0 : v] : 0, w[2];
	for (int i = 0; i < 2; i++) {
		if (regler(r[i].name, 0, w) == 0 && w[0] == r[i].voll - d && w[1] == w[0]) continue;
		w[0] = w[1] = r[i].voll - d;
		regler(r[i].name, 1, w);
	}
}

/* bei jeder Reglermeldung und alle 0,5 s. Während der Suche hat radiod selbst "PCM" auf 0 gestellt, das ist nicht die Stufe des Tuners */
static void uk_nachfuehren(void)
{
	int v;
	if (uk.stand != 1 || such_an || nam.an || (v = laut_lesen()) < 0) return;
	uk_daempfen(v);
}

static void uk_ereignis(void)
{
	char b[72 * 8];
	while (read(uk.fd, b, sizeof b) > 0) ;
	uk_nachfuehren();
}

static void uk_anmelden(void)
{
	int an = 1;
	if (nur_test || uk.fd >= 0) return;
	uk.fd = open("/dev/snd/controlC0", O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (uk.fd >= 0 && ioctl(uk.fd, _IOWR('U', 0x16, int), &an) < 0) { close(uk.fd); uk.fd = -1; }
}

/* Tabelle ändern; bei Misserfolg alles zurück */
static int uk_umstellen(int v)
{
	unsigned t[UKW_AB] = { 0 };
	uk_daempfen(v);
	for (int i = 1; i < UKW_AB; i++) t[i] = uk_alt[UKW_AB];
	if (uk_tabelle(1, t) == 0 && uk_lesen() == 1) return 0;
	uk_tabelle(1, memcpy(t, uk_alt, sizeof t));
	uk_daempfen(UKW_AB);
	return -1;
}

/*
 * Kindprozess: Den neuen Wert bekommt der Tuner erst mit der nächsten Raste. Nach dem Hochfahren nimmt yd3app aber eine Weile keine
 * Eingaben an. Deshalb zuerst eine Raste zurück und warten, bis sie ankommt; erst dann umstellen und wieder vor. Wer vorher umstellt,
 * dämpft einen Tuner, der noch leise steht: UKW ist dann 20 dB zu leise (Fehler in 1.7).
 */
static void uk_kind(int v)
{
	for (int i = 0; i < 12; i++) {
		int n = v;
		taste_druecken(19);
		usleep(nur_test ? 1000 : 250000);
		drehen(0);
		for (int k = 0; k < 40 && (n = laut_lesen()) == v; k++) usleep(nur_test ? 5000 : 100000);
		if (ton_auf_internet() || cinch()) _exit(0); /* später noch einmal */
		if (n < 0 || n == v) continue;
		usleep(nur_test ? 1000 : 200000);
		if ((n = laut_lesen()) < 0) _exit(0);
		if (n != v - 1) v = n; /* jemand dreht gerade selbst: dessen Wert gilt */
		if (uk_umstellen(n) == 0 && n == v && v) { drehen(0); usleep(nur_test ? 30000 : 300000); }
		laut_regeln(v); /* endet hier */
	}
	_exit(0);
}

/*
 * Das Radio hat eben auf den Regler reagiert, ist also fertig hochgefahren: die pauschale Wartezeit (45 s) endet hier.
 * Vorher startete Internetradio direkt nach dem Einschalten erst nach 50 s.
 */
static void uk_fertig(void)
{
	int pa[2] = { 0, 0 };
	if (!start_offen || ms_jetzt() >= strom_ruhe || regler("Speaker PA", 0, pa) || !pa[0]) return;
	strom_ruhe = klang_ab = ms_jetzt();
}

static int nav_vorgemerkt(void);
/* Einmal nach dem Start, sobald UKW läuft */
static void uk_takt(void)
{
	static int versuche, gedreht;
	static long long ab;
	if (gedreht && uk.stand == 1 && !laut_pid) { gedreht = 0; uk_fertig(); }
	if (uk.stand == 1) { uk_nachfuehren(); return; }
	if (uk.stand < 0) return;
	int s = uk_lesen();
	if (s) {
		uk.stand = s;
		if (s == 1) { uk_anmelden(); uk_nachfuehren(); if (versuche) protokoll('s', "UKW: sauberer Ton bei kleiner Lautstärke aktiv"); }
		else if (!nur_test) protokoll('s', "UKW-Lautstärke: Treiber unbekannt, bleibt im Original");
		return;
	}
	if (!nur_test && (uk.fd < 0 ? (uk_anmelden(), uk.fd < 0) : 0)) { uk.stand = -1; return; }
	if (!radio_an || such_an || nam.an || laut_pid || laut_ziel >= 0 || nav_pid_an() || cinch() || ms_jetzt() < ab) return;
	/* nach dem Hochfahren nicht erst auf die Startlautstärke warten (45 s), sonst klingt UKW so lange unsauber */
	/* ein vorgemerkter Internetsender wartet selbst auf uk_fertig() und darf hier nicht bremsen */
	int wartet = nav_vorgemerkt();
	if ((!wartet && (inet_aktiv() || nav_an())) || ton_auf_internet() || (!nur_test && ms_jetzt() < started + 10000)) return;
	if (!start_offen && ms_jetzt() < strom_ruhe) return;
	int v = laut_lesen();
	if (v < 0) return;
	if (versuche++ >= 5) { uk.stand = -1; protokoll('s', "UKW-Lautstärke ließ sich nicht umstellen"); return; }
	ab = ms_jetzt() + (nur_test ? 300 : 10000);
	if (!v || v >= UKW_AB) { uk_umstellen(v); return; } /* hier hat der Tuner schon den richtigen Wert */
	tasten_frei();
	pid_t c = fork();
	if (c == 0) { for (int i = 3; i < 64; i++) close(i); uk_kind(v); }
	if (c > 0) { laut_pid = c; laut_lauf = v; gedreht = 1; } else tasten_zu();
}
