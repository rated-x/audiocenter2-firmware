/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * rds.h – RDS-Rohdaten aus dem Tunertreiber (Teil von geraet.h), seit radiod 1.5; ersetzt das Ablesen vom Display.
 *
 * Der Treiber fragt den TEA5991 jede Sekunde ab und legt die letzte RDS-Gruppe samt Sendername an festen Adressen ab
 * (tea599x_rds_update im Kernel vom 10.12.2012 disassembliert, 23.12.26). radiod liest sie NUR LESEND über /dev/kmem.
 * /dev/radio0 bleibt tabu. Passt die Kernelfassung nicht, bleibt alles aus. Je Sekunde ist nur die letzte von rund
 * 11 Gruppen zu sehen, seltene Angaben (Uhrzeit, Zusatzdienste) tauchen also erst nach einer Weile auf.
 *
 * Der Treiber löscht beim Senderwechsel nichts: auf 107,6 ohne RDS blieb der Name des vorigen Senders stehen. Es zählt deshalb nur, was
 * nach dem Wechsel nachweislich neu empfangen wurde.
 */
#define AZ_NAME 48
static const char *kmem = "/dev/kmem", *kern_soll = "#1 PREEMPT Mon Dec 10 21:17:45 CST 2012";
static int kern_ok;

struct rdsroh { unsigned char typ, ver, pi[2], b[2], c[2], d[2], c2[2], ps[8], psk[8], zahl[8]; }; /* 36 Bytes; psk/zahl: Kandidat und Treffer je Zeichen */

static struct {
	int kanal, pi, pi_k, gruppe0, di, di_da, rtplus, tmc, ct_std, ct_min, ct_mjd, ct_off;
	long long seit, name_seit;
	unsigned char af[26], zahl[8], neu; /* neu: Bit je Zeichen, das seit dem Wechsel empfangen wurde */
	int af_n;
	unsigned grp[32], basis, ok, b[2];
	char kand[AZ_NAME];
} rds = { .kanal = -1, .pi = -1, .ct_std = -1 };

/* ---------- Sendernamen: ABLAGE/sender-rds, Zeilen "Kanal<TAB>Name" ---------- */

static char sname[206][AZ_NAME], sname_jetzt[AZ_NAME]; /* gemerkt; gerade empfangen */

static void sname_laden(void)
{
	static char b[206 * (AZ_NAME + 5)];
	char p[160];
	pfad(p, sizeof p, ablage, "sendernamen"); /* bis 1.4, enthielt falsche Namen */
	if (!probelauf) unlink(p);
	pfad(p, sizeof p, ablage, "sender-rds");
	if (lies_ganz(p, b, sizeof b) < 0) return;
	for (char *z = b; *z; ) {
		char *e = strchr(z, '\n'), *t;
		if (e) *e = 0;
		long k = strtol(z, &t, 10);
		if (t != z && *t == '\t' && k >= 0 && k <= 205) snprintf(sname[k], AZ_NAME, "%s", t + 1);
		if (!e) break;
		z = e + 1;
	}
}

static void sname_sichern(void)
{
	static char b[206 * (AZ_NAME + 5)];
	char p[160];
	int l = 0;
	for (int k = 0; k < 206; k++) if (sname[k][0]) l += snprintf(b + l, sizeof b - (size_t)l, "%d\t%s\n", k, sname[k]);
	mkdir(ablage, 0755);
	pfad(p, sizeof p, ablage, "sender-rds");
	schreib_ganz(p, b, (size_t)l);
}

static const char *sname_von(int k) { return k < 0 || k > 205 ? "" : k == rds.kanal && sname_jetzt[0] ? sname_jetzt : sname[k]; }

/* ---------- Auswertung ---------- */

static int rds_roh(struct rdsroh *r)
{
	if (!kern_ok) return -1;
	int fd = open(kmem, O_RDONLY);
	if (fd < 0) return -1;
	ssize_t n = pread(fd, r, sizeof *r, nur_test && !probelauf ? 0 : (off_t)KMEM_RDS);
	close(fd);
	return n == (ssize_t)sizeof *r && r->typ < 16 && r->ver < 2 ? 0 : -1;
}

static void rds_neu(int k, unsigned ok, const struct rdsroh *r)
{
	memset(&rds, 0, sizeof rds);
	rds.kanal = k;
	rds.pi = rds.pi_k = rds.ct_std = -1;
	rds.seit = ms_jetzt();
	rds.basis = ok;
	if (r) memcpy(rds.zahl, r->zahl, 8);
	sname_jetzt[0] = 0;
}

/* Wechselnde Namen (Laufschrift) sollen den Flash nicht beschreiben */
static void rds_name(const struct rdsroh *r)
{
	char v[AZ_NAME];
	int n = 0, z = 0;
	long long t = ms_jetzt();
	for (int i = 0; i < 8; i++) {
		if (r->zahl[i] != rds.zahl[i]) rds.neu |= (unsigned char)(1 << i);
		rds.zahl[i] = r->zahl[i];
		if (r->zahl[i] < 2) return;
	}
	if (rds.neu != 255 || !rds.gruppe0 || memcmp(r->ps, r->psk, 8)) return;
	for (int i = 0; i < 8; i++) {
		unsigned char c = r->ps[i];
		if (c < 32 || c > 126) return; /* der Treiber lässt nur 32..122 durch */
		if (c != ' ' || n) v[n++] = (char)c;
		z |= (c | 32) >= 'a' && (c | 32) <= 'z';
	}
	while (n && v[n - 1] == ' ') n--;
	v[n] = 0;
	if (!z || rds.kanal < 0 || rds.kanal > 205) return;
	if (strcmp(v, rds.kand)) { strcpy(rds.kand, v); rds.name_seit = t; }
	strcpy(sname_jetzt, v);
	char *s = sname[rds.kanal];
	if (strcmp(s, v) && t - rds.name_seit >= (nur_test ? 1 : 10) * (s[0] ? 6000 : 1000)) { strcpy(s, v); sname_sichern(); }
}

static void rds_takt(int still) /* alle 0,5 s; still: UKW läuft gerade nicht */
{
	static long long letzt;
	struct rdsroh r;
	char v[256], *nl;
	unsigned ok = 0;
	long long t = ms_jetzt();
	int pause = t - letzt > 2000, da;
	if (still) return;
	letzt = t;
	read_sys("bler", v, sizeof v);
	if ((nl = strchr(v, '\n'))) sscanf(nl + 1, "%*x %*x %*x %x", &ok);
	da = rds_roh(&r) == 0;
	/* beim Suchlauf zählt der Treiber über alle Sender weiter, danach also neu anfangen */
	if (rt_kanal != rds.kanal || pause || ok < rds.basis) { rds_neu(rt_kanal, ok, da ? &r : 0); return; }
	if (t - rds.seit < (nur_test ? 300 : 1300)) { rds.basis = ok; if (da) memcpy(rds.zahl, r.zahl, 8); return; } /* Reste des alten Senders */
	int frisch = ok != rds.ok;
	rds.ok = ok;
	if (!da || !frisch || ok - rds.basis < 8) return;
	int pi = r.pi[0] << 8 | r.pi[1], b1 = r.b[1];
	if (r.b[0] >> 4 != r.typ || (r.b[0] >> 3 & 1) != r.ver) return; /* mitten im Schreiben erwischt */
	if (pi != rds.pi_k) { rds.pi_k = pi; return; }
	rds.pi = pi;
	rds.b[0] = r.b[0];
	rds.grp[r.typ * 2 + r.ver]++;
	rds.b[1] = r.b[1];
	if (r.typ == 0) {
		int a = 3 - (b1 & 3), c;
		rds.gruppe0 = 0x100 | b1;
		rds.di = (rds.di & ~(1 << a)) | (b1 >> 2 & 1) << a;
		rds.di_da |= 1 << a;
		for (int i = 0; !r.ver && i < 2; i++) {
			c = r.c[i];
			if (c < 1 || c > 204 || (i == 1 && r.c[0] == 250) || memchr(rds.af, c, (size_t)rds.af_n) || rds.af_n >= (int)sizeof rds.af) continue; /* 250: Mittelwelle folgt */
			rds.af[rds.af_n++] = (unsigned char)c;
		}
	}
	if (r.typ == 3 && !r.ver) { int id = r.d[0] << 8 | r.d[1]; if (id == 0x4bd7) rds.rtplus = 1; if (id == 0xcd46 || id == 0xcd47) rds.tmc = 1; }
	if (r.typ == 4 && !r.ver) {
		int c = r.c[0] << 8 | r.c[1], d = r.d[0] << 8 | r.d[1], h = (c & 1) << 4 | d >> 12, m = d >> 6 & 63;
		if (h < 24 && m < 60) { rds.ct_std = h; rds.ct_min = m; rds.ct_mjd = (b1 & 3) << 15 | c >> 1; rds.ct_off = (d & 32 ? -1 : 1) * (d & 31); }
	}
	rds_name(&r);
}

static int sys_zahl(const char *n) { char v[64]; return read_sys(n, v, sizeof v) == 0 && v[0] ? atoi(v) : -1; }

static void antenne_json(struct out *o)
{
	int e = 0;
	put(o, "{\"rohdaten\":%s,\"kanal\":%d,\"seit_s\":%ld,\"pi\":", kern_ok ? "true" : "false", rds.kanal, (long)((ms_jetzt() - rds.seit) / 1000));
	if (rds.pi < 0) put(o, "null");
	else put(o, "\"%04X\"", rds.pi);
	put(o, ",\"ps\":");
	put_jstr(o, sname_jetzt, AZ_NAME, 0);
	if (rds.pi >= 0) put(o, ",\"pty\":%d,\"tp\":%s", (rds.b[0] & 3) << 3 | rds.b[1] >> 5, rds.b[0] & 4 ? "true" : "false");
	if (rds.gruppe0) put(o, ",\"ta\":%s,\"musik\":%s,\"di\":%d,\"di_da\":%d", rds.gruppe0 & 16 ? "true" : "false", rds.gruppe0 & 8 ? "true" : "false", rds.di, rds.di_da);
	if (rds.ct_std >= 0) put(o, ",\"ct\":{\"std\":%d,\"min\":%d,\"mjd\":%d,\"versatz\":%d}", rds.ct_std, rds.ct_min, rds.ct_mjd, rds.ct_off);
	put(o, ",\"rtplus\":%s,\"tmc\":%s,\"af\":[", rds.rtplus ? "true" : "false", rds.tmc ? "true" : "false");
	for (int i = 0; i < rds.af_n; i++) put(o, "%s%d", i ? "," : "", rds.af[i]);
	put(o, "],\"gruppen\":{");
	for (int i = 0; i < 32; i++) if (rds.grp[i]) put(o, "%s\"%d%c\":%u", e++ ? "," : "", i / 2, i & 1 ? 'B' : 'A', rds.grp[i]);
	put(o, "},\"tuner\":{\"stoprssi\":%d,\"guete\":%d,\"softmute\":%d}}", sys_zahl("stoprssi"), sys_zahl("qualitythreshold"), sys_zahl("softmute"));
}

static void rds_init(void)
{
	struct utsname u;
	uname(&u);
	kern_ok = !strcmp(u.version, kern_soll) || (nur_test && strcmp(kmem, "/dev/kmem"));
	if (!kern_ok) protokoll('s', "Unbekannter Kernel: keine RDS-Rohdaten");
	sname_laden();
}
