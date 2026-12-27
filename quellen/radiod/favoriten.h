/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * favoriten.h – UKW-Favoriten und Fernbedienung für radiod (Teil von radiod.c, nach wlan.h)
 *
 * yd3app liest FMFavorite.xml nur beim Start und stellt am Gerät nur Favoriten ein, deren <Name> genau
 * die Frequenz ist (getestet 23.12.26: "92.1 Test" -> „Funktion ist nicht verfügbar“). Deshalb steht in
 * der XML immer die Frequenz als Name; eigene Namen liegen in ABLAGE/favoriten-namen ("Kanal<TAB>Name").
 * Nur wenn sich Sender oder Reihenfolge ändern, wird yd3app gestoppt, geschrieben und neu gestartet.
 */
#define FAV_MAX 20
#define FAV_NAME 49
struct favorit { int kanal; char name[FAV_NAME]; };

static int fav_lesen(struct favorit *v)
{
	static char x[24576], n[4096];
	char p[160];
	int z = 0;
	read_file(favfile, x, sizeof x);
	pfad(p, sizeof p, ablage, "favoriten-namen");
	if (lies_ganz(p, n, sizeof n) < 0) n[0] = 0;
	for (const char *q = x; z < FAV_MAX; ) {
		const char *it = strstr(q, "<Item>"), *ie = it ? strstr(it, "</Item>") : 0, *a = it;
		char id[32];
		if (!ie) break;
		q = ie + 7;
		if (xml_tag(&a, ie, "Id", id, sizeof id) < 0) continue;
		int k = (int)(atof(id) * 10 + 0.5) - 875;
		if (k < 0 || k > 205) continue;
		v[z].kanal = k;
		a = it;
		if (xml_tag(&a, ie, "Name", v[z].name, FAV_NAME) < 0) v[z].name[0] = 0;
		xml_dekodieren(v[z].name);
		if (atof(v[z].name) > 0) v[z].name[0] = 0; /* nur die Frequenz: kein eigener Name */
		for (char *l = n; *l; ) {
			char *e = strchr(l, '\n'), *t;
			if (e) *e = 0;
			if (atoi(l) == k && (t = strchr(l, '\t'))) snprintf(v[z].name, FAV_NAME, "%s", t + 1);
			l += strlen(l);
			if (e) { *e = '\n'; l++; }
		}
		z++;
	}
	return z;
}

static void fav_json(struct out *o)
{
	struct favorit v[FAV_MAX];
	int n = fav_lesen(v);
	put(o, "{\"max\":%d,\"ukw\":[", FAV_MAX);
	for (int i = 0; i < n; i++) {
		int f = 875 + v[i].kanal;
		put(o, "%s{\"kanal\":%d,\"frequenz_mhz\":%d.%d,\"name\":", i ? "," : "", v[i].kanal, f / 10, f % 10);
		put_jstr(o, v[i].name, FAV_NAME, 0);
		put(o, ",\"rds\":");
		put_jstr(o, sname_von(v[i].kanal), 48, 0);
		put(o, "}");
	}
	put(o, "]}");
}

/* POST /api/favoriten, Feld liste = Zeilen "Kanal<TAB>Name". 0 ok, 1 ok mit Neustart, -2 ungültig, -1 Fehler */
static int fav_post(const char *k, const char **grund)
{
	static char l[FAV_MAX * (FAV_NAME + 8) + 8], x[4096];
	struct favorit neu[FAV_MAX], alt[FAV_MAX];
	char p[160];
	int n = 0, na = fav_lesen(alt), gleich, len = 0;
	*grund = "Radio startet bereits neu";
	if (wlan_neustart) return -2;
	*grund = "Liste ungültig oder zu lang";
	if (feld(k, "liste", l, sizeof l) < 0) return -2;
	for (char *z = l; *z; ) {
		char *e = strchr(z, '\n'), *t, *u;
		if (e) *e = 0;
		*grund = "höchstens 20 Favoriten";
		if (n == FAV_MAX) return -2;
		*grund = "Liste ungültig";
		long f = strtol(z, &t, 10);
		if (t == z || *t != '\t' || f < 0 || f > 205) return -2;
		*grund = "Name zu lang oder mit Steuerzeichen (höchstens 48 Bytes)";
		if (strlen(++t) >= FAV_NAME) return -2;
		for (u = t; *u; ) {
			unsigned char c = (unsigned char)*u;
			int s = c >= 0x80 ? utf8_len((unsigned char *)u) : 1;
			if (c < 0x20 || c == 0x7f || !s) return -2;
			u += s;
		}
		*grund = "Sender doppelt in der Liste";
		for (int i = 0; i < n; i++) if (neu[i].kanal == f) return -2;
		neu[n].kanal = (int)f;
		strcpy(neu[n++].name, t);
		z = e ? e + 1 : z + strlen(z);
		if (e) while (*z == '\n') z++;
	}
	*grund = "Speichern fehlgeschlagen";
	x[0] = 0;
	for (int i = 0; i < n; i++)
		len += snprintf(x + len, sizeof x - (size_t)len, "%d\t%s\n", neu[i].kanal, neu[i].name);
	mkdir(ablage, 0755);
	pfad(p, sizeof p, ablage, "favoriten-namen");
	if (schreib_ganz(p, x, (size_t)len) < 0) return -1;
	gleich = n == na;
	for (int i = 0; gleich && i < n; i++) gleich = neu[i].kanal == alt[i].kanal;
	if (gleich) return 0;

	len = snprintf(x, sizeof x, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<root>\n    <FMList>\n");
	for (int i = 0; i < n; i++) {
		int f = 875 + neu[i].kanal;
		len += snprintf(x + len, sizeof x - (size_t)len, "        <Item>\n            <Id>%d.%d</Id>\n"
			"            <Name>%d.%d</Name>\n        </Item>\n", f / 10, f % 10, f / 10, f % 10);
	}
	len += snprintf(x + len, sizeof x - (size_t)len, "    </FMList>\n</root>\n");
	pid_t c = fork();
	if (c < 0) return -1;
	if (!c) {
		for (int i = 3; i < 64; i++) close(i);
		setsid();
		if (!nur_test) { sleep(1); if (system("killall -9 yd3app >/dev/null 2>&1") == -1) _exit(1); sleep(1); }
		int ok = schreib_ganz(favfile, x, (size_t)len) == 0;
		sync();
		if (!nur_test) execl("/sbin/reboot", "reboot", (char *)0);
		_exit(ok ? 0 : 1);
	}
	if (nur_test) { int s; waitpid(c, &s, 0); return WIFEXITED(s) && !WEXITSTATUS(s) ? 1 : -1; }
	wlan_neustart = 1;
	return 1;
}

/* ---------- Fernbedienung ---------- */

static const char *tastengeraet = "/dev/input/event0", *anzeige = "/dev/fb0";

/* Ereignis im Format des alten Kernels (32-Bit-Zeit, 16 Bytes); musl rechnet mit 24 */
struct ereignis { unsigned s, us; unsigned short art, code; int wert; };

static int melde(int fd, int art, int code, int w)
{
	struct ereignis e[2] = { { 0, 0, (unsigned short)art, (unsigned short)code, w }, { 0, 0, 0, 0, 0 } };
	return write(fd, e, sizeof e) == (ssize_t)sizeof e ? 0 : -1;
}

static int taste_druecken(int c)
{
	static const char erlaubt[] = { 1, 7, 8, 13, 14, 15, 16, 17, 18, 19 };
	if (!memchr(erlaubt, c, sizeof erlaubt)) return -2;
	int fd = open(tastengeraet, O_WRONLY);
	if (fd < 0) return -1;
	int k = melde(fd, 1, c, 1);
	usleep(nur_test ? 1000 : 100000);
	if (melde(fd, 1, c, 0) < 0) k = -1; /* Loslassen in jedem Fall schicken */
	close(fd);
	return k;
}

/*
 * Ein Raster drehen: 1 = vorwärts (Liste abwärts), 0 = zurück. Am Gerät gemessen (23.12.26): yd3app wertet jede
 * Änderung auf Achse 20 als +1 und auf Achse 21 als -1, der Wert selbst ist egal. Unveränderte Werte verwirft
 * der Kernel, deshalb erst den jetzigen Wert holen und dann umschalten.
 */
static int drehen(int vor)
{
	int achse = vor ? 20 : 21, abs[8] = { 0 }, k;
	int fd = open(tastengeraet, O_WRONLY);
	if (fd < 0) return -1;
	/* EVIOCGABS; Kernel 2.6.28 liefert 5 int, abs[0] = Wert */
	if (ioctl(fd, _IOC(_IOC_READ, 'E', 0x40 + achse, 5 * sizeof(int)), abs) < 0 && !nur_test) k = -1;
	else k = melde(fd, 3, achse, !abs[0]);
	close(fd);
	return k;
}
