/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * gruppen.h – RDS-Gruppen lückenlos mitlesen (Teil von radiod.c), seit 2.1.
 *
 * rds.h sieht nur eine Gruppe je halbe Sekunde. Für Radiotext, Verkehrsdurchsagen und TMC reicht das nicht. Ein Kindprozess schaut
 * deshalb alle 4 ms NUR LESEND in den Treiberspeicher und schickt jede neue Gruppe durch eine Pipe (gemessen 25.12.26: gut 80 % der
 * Gruppen, kaum Last). Der Treiber legt nur fehlerfreie Gruppen ab.
 *
 * Radiotext: der Treiber lässt nur die Zeichen 32 bis 122 durch und macht aus Umlauten Leerzeichen, obwohl der Sender sie richtig
 * schickt. Der Text wird hier deshalb selbst aus den Gruppen 2A/2B zusammengesetzt. Der Treibertext gilt nur noch, wenn keine kommen.
 */
#include <sys/prctl.h>
#include <sys/wait.h>
#define KMEM_RDS 0xc037ab93LL
static int kern_ok, probelauf; /* rds.h, geraet.h */
static const char *kmem;

struct gruppe { unsigned char typ, ver, pi[2], b[2], c[2], d[2], c2[2]; };
_Static_assert(sizeof(struct gruppe) == 12, "gruppe");

static struct {
	pid_t kind;
	int fd, ruht, pi, pi_k, fremd, tp, ta, ta_k, ltn; /* ltn: Ortsliste für TMC aus 3A, -1 unbekannt, 0 verschlüsselt */
	long long ab, seit, ta_zeit;
	unsigned zahl;
	unsigned char rt[64], anz[16];
	int rt_ab, rt_b, rt_da; /* rt_da: seit dem Senderwechsel kam eigener Radiotext */
	char text[65];
} gr = { .fd = -1, .pi = -1, .pi_k = -1, .ltn = -1 };

static void tmc_gruppe(int b, int y, int z); /* tmc.h */

static void gruppen_neu(void) /* Senderwechsel */
{
	gr.pi = gr.pi_k = gr.ltn = -1;
	gr.fremd = gr.tp = gr.ta = gr.ta_k = gr.rt_da = 0;
	gr.zahl = 0;
	gr.seit = ms_jetzt();
	gr.text[0] = 0;
	memset(gr.anz, 0, sizeof gr.anz);
}

static void gruppen_kind(int aus)
{
	struct gruppe a, b, alt;
	int fd = -1;
	prctl(PR_SET_PDEATHSIG, SIGKILL);
	prctl(PR_SET_NAME, "rdsleser"); /* damit "killall radiod" und die Diensteliste nur radiod meinen */
	signal(SIGTERM, SIG_DFL);
	for (int i = 3; i < 64; i++) if (i != aus) close(i); /* vor allem den Port 80 nicht festhalten */
	memset(&alt, 0, sizeof alt);
	for (;;) {
		usleep(4000);
		if (getppid() == 1) _exit(0);
		if (nur_test && fd >= 0) { close(fd); fd = -1; } /* im Test eine Datei, die laufend ersetzt wird */
		if (fd < 0 && (fd = open(kmem, O_RDONLY)) < 0) { if (!nur_test) _exit(1); continue; }
		off_t o = nur_test ? 0 : (off_t)KMEM_RDS;
		if (pread(fd, &a, sizeof a, o) != (ssize_t)sizeof a || pread(fd, &b, sizeof b, o) != (ssize_t)sizeof b) continue;
		/* halb geschriebene Gruppen aussortieren: zweimal gleich, und Block B muss zum Kopf passen */
		if (memcmp(&a, &b, sizeof a) || !memcmp(&a, &alt, sizeof a) || a.b[0] >> 4 != a.typ || (a.b[0] >> 3 & 1) != a.ver) continue;
		alt = a;
		if (write(aus, &a, sizeof a) != (ssize_t)sizeof a) _exit(0);
	}
}

/* alle 0,5 s; still: UKW läuft gerade nicht */
static void gruppen_takt(int still)
{
	int p[2], s;
	if (!kern_ok || probelauf) return;
	if (gr.kind > 0 && waitpid(gr.kind, &s, WNOHANG) == gr.kind) {
		gr.kind = 0;
		if (gr.fd >= 0) close(gr.fd);
		gr.fd = -1;
		gr.ab = ms_jetzt() + (nur_test ? 500 : 10000);
	}
	if (gr.kind > 0 && still != gr.ruht) {
		kill(gr.kind, still ? SIGSTOP : SIGCONT);
		gr.ruht = still;
		gruppen_neu();
	}
	if (gr.kind || still || ms_jetzt() < gr.ab || pipe(p) < 0) return;
	pid_t c = fork();
	if (!c) gruppen_kind(p[1]);
	close(p[1]);
	if (c < 0) { close(p[0]); gr.ab = ms_jetzt() + 10000; return; }
	fcntl(p[0], F_SETFL, O_NONBLOCK);
	fcntl(p[0], F_SETFD, FD_CLOEXEC);
	gr.kind = c;
	gr.fd = p[0];
	gr.ruht = 0;
	gruppen_neu();
}

/* Text ist fertig, wenn bis zum Endezeichen (0x0D) oder bis zum 64. Zeichen alles da ist; ohne beides nach drei gleichen Durchläufen */
static void rt_zusammen(void)
{
	int laenge = -1, max = gr.rt_b ? 32 : 64, je = gr.rt_b ? 2 : 4, n = 0, oft = 1;
	for (int i = 0; i < 16 && laenge < 0; i++) {
		if (!gr.anz[i]) {
			for (int j = i; j < 16; j++) if (gr.anz[j]) return; /* Lücke */
			if (!i || !oft) return;
			laenge = i * je;
			break;
		}
		if (gr.anz[i] < 3) oft = 0;
		for (int j = 0; j < je; j++) if (gr.rt[i * je + j] == 13) { laenge = i * je + j; break; }
	}
	if (laenge < 0) laenge = max;
	char t[65];
	for (int i = 0; i < laenge; i++) {
		unsigned char c = gr.rt[i];
		if (c == 0x1f) continue; /* weiche Trennung */
		t[n++] = (char)(c < 32 || c == 127 ? ' ' : c);
	}
	while (n && t[n - 1] == ' ') n--;
	t[n] = 0;
	strcpy(gr.text, t);
}

static void rt_gruppe(const struct gruppe *g)
{
	int i = g->b[1] & 15, ab = g->b[1] >> 4 & 1, je = g->ver ? 2 : 4;
	unsigned char n[4] = { g->c[0], g->c[1], g->d[0], g->d[1] };
	const unsigned char *z = g->ver ? n + 2 : n;
	unsigned char *ziel = gr.rt + i * je;
	/* neuer Text: Kennung gewechselt, oder ein schon bekanntes Stück lautet plötzlich anders */
	if (!gr.rt_da || ab != gr.rt_ab || g->ver != gr.rt_b || (gr.anz[i] && memcmp(ziel, z, (size_t)je))) memset(gr.anz, 0, sizeof gr.anz);
	gr.rt_da = 1;
	gr.rt_ab = ab;
	gr.rt_b = g->ver;
	memcpy(ziel, z, (size_t)je);
	if (gr.anz[i] < 255) gr.anz[i]++;
	rt_zusammen();
}

static void gruppe_neu(const struct gruppe *g)
{
	int pi = g->pi[0] << 8 | g->pi[1], b1 = g->b[1], y = g->c[0] << 8 | g->c[1], z = g->d[0] << 8 | g->d[1];
	long long t = ms_jetzt();
	if (gr.ruht || t - gr.seit < (nur_test ? 300 : 1300)) return; /* Reste des alten Senders */
	if (gr.pi < 0) {
		if (pi != gr.pi_k) { gr.pi_k = pi; return; }
		gr.pi = pi;
	} else if (pi != gr.pi) {
		if (++gr.fremd >= 10) gruppen_neu();
		return;
	}
	gr.fremd = 0;
	gr.zahl++;
	gr.tp = g->b[0] >> 2 & 1;
	if (g->typ == 0 || (g->typ == 15 && g->ver)) { /* TA zweimal gleich gesehen, dann gilt es */
		int ta = b1 >> 4 & 1;
		gr.ta_zeit = t;
		if (ta == gr.ta) gr.ta_k = 0;
		else if (++gr.ta_k >= 2) { gr.ta = ta; gr.ta_k = 0; }
	}
	if (g->typ == 2) rt_gruppe(g);
	if (g->typ == 3 && !g->ver && (b1 & 31) == 16 && (z == 0xcd46 || z == 0xcd47) && !(y >> 14)) gr.ltn = y >> 6 & 63;
	if (g->typ == 8 && !g->ver) tmc_gruppe(b1, y, z);
}

static void gruppen_lesen(void)
{
	struct gruppe g[32];
	ssize_t n;
	if (gr.fd < 0) return;
	while ((n = read(gr.fd, g, sizeof g)) > 0)
		for (int i = 0; i < (int)(n / (ssize_t)sizeof *g); i++) gruppe_neu(&g[i]);
	if (!n) { close(gr.fd); gr.fd = -1; } /* Leser beendet; nur hier schließen, gr.fd kann inzwischen schon der nächste sein */
}

/* 1, solange der Sender eine Verkehrsdurchsage meldet (TP und TA) */
static int durchsage_jetzt(void) { return gr.kind > 0 && !gr.ruht && gr.tp && gr.ta && ms_jetzt() - gr.ta_zeit < (nur_test ? 2000 : 15000); }
