/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * name.h – Name im Netz und eigenes Startbild (Teil von geraet.h), seit 2.4.
 *
 * Der Name steht in ABLAGE/name. Beim Hochfahren schickt ihn die Hülle /yd3/bin/udhcpc an den Router (WLAN und LAN). Der Hostname
 * des Kernels bleibt, wie er ist: yd3app wertet ihn aus. Zusätzlich beantwortet radiod Anfragen nach NAME.local (mDNS, RFC 6762),
 * damit findet z. B. ein iPhone das Radio ohne IP-Adresse, auch am Hotspot. Nur A-Adressen, keine Dienste-Suche.
 *
 * Startbild: ABLAGE/start.raw, 128x64 Punkte, 1 Bit je Punkt, zeilenweise, höchstes Bit links, 1 = leuchtet. Fehlt die Datei,
 * zeigt runmmi.sh das eingebaute Bild. Umgerechnet wird im Browser.
 */
#define NAME_MAX_L 24
#define NAME_STD "radio"
#define BILD_GR 1024
static char rname[NAME_MAX_L + 1] = NAME_STD;
static const char *start_fest = "/yd3/zusatz/start.raw";
static int mdns_fd = -1, mdns_port = 5353;
static struct { const char *name; int nr; unsigned ip; } mdns_netz[2] = { { "wifi0", 0, 0 }, { "eth0", 0, 0 } }; /* ip in Netzreihenfolge */

/* Kleinbuchstaben, Ziffern, Bindestrich (nicht am Rand); wandelt Großbuchstaben um. 0 = gültig */
static int name_pruefen(char *s)
{
	size_t n = strlen(s);
	if (!n || n > NAME_MAX_L || s[0] == '-' || s[n - 1] == '-') return -1;
	for (; *s; s++) {
		if (*s >= 'A' && *s <= 'Z') *s = (char)(*s + 32);
		if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-')) return -1;
	}
	return 0;
}

static void name_laden(void)
{
	char p[160], b[64];
	app_pfad(p, sizeof p, "name");
	if (read_file(p, b, sizeof b)) return;
	b[strcspn(b, "\r\n")] = 0;
	if (name_pruefen(b) == 0) strcpy(rname, b);
}

/* ---------- mDNS ---------- */

static size_t mdns_kopf_name(unsigned char *a) /* NAME.local als DNS-Name */
{
	size_t l = strlen(rname);
	a[0] = (unsigned char)l;
	memcpy(a + 1, rname, l);
	memcpy(a + 1 + l, "\5local", 7); /* mit Endnull */
	return l + 8;
}

/* Name ab o vergleichen; *weiter = erstes Byte danach (0 = kaputt). Verweise dürfen nur rückwärts zeigen, damit nichts kreist */
static int mdns_gleich(const unsigned char *b, size_t n, size_t o, size_t *weiter)
{
	char s[80];
	size_t k = 0, grenze = o;
	int sprung = 0, passt = 1;
	*weiter = 0;
	for (;;) {
		if (o >= n) return 0;
		unsigned l = b[o];
		if (!l) { if (!sprung) *weiter = o + 1; break; }
		if ((l & 0xc0) == 0xc0) {
			if (o + 1 >= n) return 0;
			size_t z = (l & 63u) << 8 | b[o + 1];
			if (!sprung) *weiter = o + 2;
			sprung = 1;
			if (z >= grenze) { *weiter = 0; return 0; }
			grenze = o = z;
			continue;
		}
		if (l > 63 || o + 1 + l > n) return 0;
		if (k + l + 1 < sizeof s) { memcpy(s + k, b + o + 1, l); if (memchr(s + k, '.', l)) passt = 0; k += l; s[k++] = '.'; }
		else passt = 0;
		o += l + 1;
	}
	s[k] = 0;
	size_t l = strlen(rname);
	return passt && k == l + 7 && !strncasecmp(s, rname, l) && !strcasecmp(s + l, ".local.");
}

static size_t satz_a(unsigned char *a, unsigned ip, int alt, unsigned ttl)
{
	unsigned char s[] = { 0xc0, 12, 0, 1, alt ? 0 : 0x80, 1, 0, 0, 0, (unsigned char)ttl, 0, 4 };
	memcpy(a, s, sizeof s);
	memcpy(a + sizeof s, &ip, 4);
	return sizeof s + 4;
}

static size_t satz_nsec(unsigned char *a, int alt, unsigned ttl) /* sagt: es gibt nur A. Sonst wartet das iPhone auf IPv6 */
{
	unsigned char s[] = { 0xc0, 12, 0, 47, alt ? 0 : 0x80, 1, 0, 0, 0, (unsigned char)ttl, 0, 5, 0xc0, 12, 0, 1, 0x40 };
	memcpy(a, s, sizeof s);
	return sizeof s;
}

/* Antwort bauen; typ 28 (AAAA): NSEC zuerst. alt: gewöhnlicher DNS-Client (Port nicht 5353), der braucht Kennung und Frage zurück */
static size_t mdns_bauen(unsigned char *a, unsigned ip, int typ, int klasse, int alt, const unsigned char *kennung)
{
	unsigned ttl = alt ? 10 : 120;
	size_t n = 12;
	memset(a, 0, 12);
	if (alt) { a[0] = kennung[0]; a[1] = kennung[1]; a[5] = 1; }
	a[2] = 0x84;
	a[7] = 1;
	a[11] = 1;
	if (alt) {
		n += mdns_kopf_name(a + n);
		a[n++] = (unsigned char)(typ >> 8); a[n++] = (unsigned char)typ;
		a[n++] = (unsigned char)(klasse >> 8 & 0x7f); a[n++] = (unsigned char)klasse;
		if (typ == 28) { n += satz_nsec(a + n, alt, ttl); return n + satz_a(a + n, ip, alt, ttl); }
		n += satz_a(a + n, ip, alt, ttl);
		return n + satz_nsec(a + n, alt, ttl);
	}
	/* ohne Frage: der Name steht im ersten Satz aus, die anderen verweisen auf Stelle 12 */
	unsigned char s[40];
	size_t l = typ == 28 ? satz_nsec(s, 0, ttl) : satz_a(s, ip, 0, ttl);
	n += mdns_kopf_name(a + n);
	memcpy(a + n, s + 2, l - 2);
	n += l - 2;
	return n + (typ == 28 ? satz_a(a + n, ip, 0, ttl) : satz_nsec(a + n, 0, ttl));
}

static void mdns_rundruf(int i) /* an alle im Netz i */
{
	unsigned char a[160];
	struct sockaddr_in z;
	struct ip_mreqn m;
	if (mdns_fd < 0 || !mdns_netz[i].ip) return;
	memset(&m, 0, sizeof m);
	m.imr_address.s_addr = mdns_netz[i].ip;
	m.imr_ifindex = mdns_netz[i].nr;
	if (setsockopt(mdns_fd, IPPROTO_IP, IP_MULTICAST_IF, &m, sizeof m) < 0) return;
	memset(&z, 0, sizeof z);
	z.sin_family = AF_INET;
	z.sin_port = htons(5353);
	z.sin_addr.s_addr = inet_addr("224.0.0.251");
	size_t n = mdns_bauen(a, mdns_netz[i].ip, 1, 1, 0, 0);
	sendto(mdns_fd, a, n, MSG_DONTWAIT, (struct sockaddr *)&z, sizeof z);
}

static void mdns_lesen(void)
{
	unsigned char b[1500], a[160];
	char kopf[128];
	struct sockaddr_in von;
	for (int runde = 0; runde < 8; runde++) { /* ein Schwall darf den Rest nicht aufhalten */
		struct iovec v = { b, sizeof b };
		struct msghdr h = { .msg_name = &von, .msg_namelen = sizeof von, .msg_iov = &v, .msg_iovlen = 1, .msg_control = kopf, .msg_controllen = sizeof kopf };
		ssize_t r = recvmsg(mdns_fd, &h, MSG_DONTWAIT);
		if (r < 0) return;
		size_t n = (size_t)r, o = 12;
		int netz = -1, nr = 0;
		for (struct cmsghdr *c = CMSG_FIRSTHDR(&h); c; c = CMSG_NXTHDR(&h, c))
			if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO) { struct in_pktinfo q; memcpy(&q, CMSG_DATA(c), sizeof q); nr = q.ipi_ifindex; }
		for (int i = 0; i < 2; i++) if (mdns_netz[i].ip && mdns_netz[i].nr == nr) netz = i;
		if (netz < 0 || n < 12 || b[2] & 0xf8) continue; /* Antworten anderer Geräte und Sonderformen überspringen */
		int fragen = b[4] << 8 | b[5], alt = ntohs(von.sin_port) != 5353;
		for (int i = 0; i < fragen && i < 32; i++) {
			size_t w;
			int passt = mdns_gleich(b, n, o, &w);
			if (!w || w + 4 > n) break;
			int typ = b[w] << 8 | b[w + 1], klasse = b[w + 2] << 8 | b[w + 3];
			o = w + 4;
			if (!passt || (typ != 1 && typ != 28 && typ != 255) || ((klasse & 0x7fff) != 1 && (klasse & 0x7fff) != 255)) continue;
			if (alt || klasse & 0x8000) sendto(mdns_fd, a, mdns_bauen(a, mdns_netz[netz].ip, typ, klasse, alt, b), MSG_DONTWAIT, (struct sockaddr *)&von, sizeof von);
			else mdns_rundruf(netz);
			break;
		}
	}
}

/* alle 3 s: neue Adresse oder neues Netz? Dann der Gruppe beitreten und sich melden */
static void mdns_takt(void)
{
	static int melden[2];
	if (probelauf || (nur_test && mdns_port == 5353)) return;
	if (mdns_fd < 0) {
		struct sockaddr_in a;
		int eins = 1, ttl = 255, null = 0;
		int f = socket(AF_INET, SOCK_DGRAM, 0);
		if (f < 0) return;
		memset(&a, 0, sizeof a);
		a.sin_family = AF_INET;
		a.sin_port = htons((unsigned short)mdns_port);
		setsockopt(f, SOL_SOCKET, SO_REUSEADDR, &eins, sizeof eins);
		setsockopt(f, IPPROTO_IP, IP_PKTINFO, &eins, sizeof eins);
		setsockopt(f, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
		setsockopt(f, IPPROTO_IP, IP_TTL, &ttl, sizeof ttl);
		setsockopt(f, IPPROTO_IP, IP_MULTICAST_LOOP, &null, sizeof null);
		if (bind(f, (struct sockaddr *)&a, sizeof a) < 0) { close(f); return; }
		fcntl(f, F_SETFL, O_NONBLOCK);
		fcntl(f, F_SETFD, FD_CLOEXEC);
		mdns_fd = f;
	}
	for (int i = 0; i < 2; i++) {
		struct ifreq r;
		unsigned ip = 0;
		int nr = 0;
		memset(&r, 0, sizeof r);
		strcpy(r.ifr_name, nur_test ? (i ? "fehlt0" : "lo") : mdns_netz[i].name);
		if (ioctl(mdns_fd, SIOCGIFADDR, &r) == 0) ip = ((struct sockaddr_in *)&r.ifr_addr)->sin_addr.s_addr;
		if (ip && ioctl(mdns_fd, SIOCGIFINDEX, &r) == 0) nr = r.ifr_ifindex;
		if (ip != mdns_netz[i].ip || nr != mdns_netz[i].nr) {
			struct ip_mreqn m;
			memset(&m, 0, sizeof m);
			m.imr_multiaddr.s_addr = inet_addr("224.0.0.251");
			m.imr_ifindex = mdns_netz[i].nr;
			if (mdns_netz[i].nr) setsockopt(mdns_fd, IPPROTO_IP, IP_DROP_MEMBERSHIP, &m, sizeof m);
			m.imr_ifindex = nr;
			mdns_netz[i].ip = ip;
			mdns_netz[i].nr = nr;
			if (ip) {
				if (setsockopt(mdns_fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof m) < 0 && errno != EADDRINUSE) protokoll('n', "%s.local über %s nicht möglich: %s", rname, mdns_netz[i].name, strerror(errno));
				else protokoll('n', "Erreichbar als %s.local (%s)", rname, mdns_netz[i].name);
				melden[i] = 2;
			}
		}
		if (melden[i]) { melden[i]--; if (!nur_test) mdns_rundruf(i); }
	}
}

/* ---------- Einstellen ---------- */

static int name_post(const char *rumpf, const char **g)
{
	char p[160], b[64];
	*g = "Nur Buchstaben a bis z, Ziffern und Bindestriche, höchstens 24 Zeichen, kein Bindestrich am Rand";
	if (feld(rumpf, "name", b, sizeof b) < 0) return -2;
	app_pfad(p, sizeof p, "name");
	if (!b[0]) { /* leer: Standard */
		if (unlink(p) < 0 && errno != ENOENT) { *g = "Speichern fehlgeschlagen"; return -1; }
		strcpy(b, NAME_STD);
	} else {
		if (name_pruefen(b)) return -2;
		if (strcmp(b, "localhost") == 0) { *g = "Dieser Name ist nicht erlaubt"; return -2; }
		char z[NAME_MAX_L + 2];
		int l = snprintf(z, sizeof z, "%s\n", b);
		if (schreib_ganz(p, z, (size_t)l) < 0) { *g = "Speichern fehlgeschlagen"; return -1; }
	}
	if (strcmp(b, rname)) {
		strcpy(rname, b);
		protokoll('n', "Neuer Name im Netz: %s", rname);
		for (int i = 0; i < 2; i++) if (!nur_test) mdns_rundruf(i);
	}
	return 0;
}

/* Passwort für Webseite und Telnet (Benutzer admin): nur der MD5-Wert liegt in ABLAGE/passwort, login.sh liest ihn auch. Leer = offen.
 * Nur ASCII ohne Leerzeichen, sonst kämen je nach Browser und Telnet-Programm verschiedene Bytes an */
static int passwort_post(const char *rumpf, const char **g)
{
	char p[160], b[40], z[40];
	*g = "4 bis 32 Zeichen: Buchstaben ohne Umlaute, Ziffern und Satzzeichen, keine Leerzeichen";
	int l = feld(rumpf, "passwort", b, sizeof b);
	if (l < 0 || (l && (l < 4 || l > 32))) return -2;
	for (int i = 0; i < l; i++) if (b[i] < 33 || b[i] > 126) return -2;
	app_pfad(p, sizeof p, "passwort");
	*g = "Speichern fehlgeschlagen";
	if (!l) {
		if (unlink(p) < 0 && errno != ENOENT) return -1;
		protokoll('s', "Passwort entfernt");
	} else {
		md5_hex(b, z);
		strcpy(z + 32, "\n");
		mkdir(ablage, 0755);
		if (schreib_ganz(p, z, 33) < 0) return -1;
		protokoll('s', "Passwort gesetzt");
	}
	return 0;
}

static int start_lesen(const char *p, unsigned char *b) /* 0 = gültiges Bild */
{
	unsigned char mehr;
	int f = open(p, O_RDONLY);
	if (f < 0) return -1;
	int ok = read(f, b, BILD_GR) == BILD_GR && read(f, &mehr, 1) == 0;
	close(f);
	return ok ? 0 : -1;
}

static int start_bild(unsigned char *b) /* was beim nächsten Start erscheint: 1 eigenes, 0 eingebautes, -1 keins */
{
	char p[160];
	app_pfad(p, sizeof p, "start.raw");
	if (start_lesen(p, b) == 0) return 1;
	return start_lesen(start_fest, b);
}

static int start_post(const char *rumpf, const char **g)
{
	static char h[BILD_GR * 2 + 1];
	unsigned char b[BILD_GR];
	char p[160];
	int l = feld(rumpf, "bild", h, sizeof h);
	*g = "Das ist kein Startbild";
	app_pfad(p, sizeof p, "start.raw");
	if (l == 0) {
		*g = "Löschen fehlgeschlagen";
		if (unlink(p) < 0 && errno != ENOENT) return -1;
		protokoll('s', "Startbild: Original");
		return 0;
	}
	if (l != BILD_GR * 2) return -2;
	for (int i = 0; i < BILD_GR; i++) {
		int w = 0;
		for (int k = 0; k < 2; k++) {
			char c = h[2 * i + k];
			int z = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
			if (z < 0) return -2;
			w = w * 16 + z;
		}
		b[i] = (unsigned char)w;
	}
	*g = "Speichern fehlgeschlagen";
	if (schreib_ganz(p, (const char *)b, BILD_GR) < 0) return -1;
	protokoll('s', "Startbild: eigenes Bild gespeichert");
	return 0;
}

static void start_json(struct out *o) /* Name und Startbild für die Webseite */
{
	unsigned char b[BILD_GR];
	int k = start_bild(b);
	char p[160];
	app_pfad(p, sizeof p, "passwort");
	put(o, "{\"passwort\":%s,", access(p, F_OK) ? "false" : "true");
	put(o, "\"name\":\"%s\",\"standard\":\"" NAME_STD "\",\"eigenes_bild\":%s,\"bild\":\"", rname, k == 1 ? "true" : "false");
	if (k >= 0) for (int i = 0; i < BILD_GR; i++) put(o, "%02x", b[i]);
	put(o, "\",\"original\":\"");
	if (start_lesen(start_fest, b) == 0) for (int i = 0; i < BILD_GR; i++) put(o, "%02x", b[i]);
	put(o, "\"}");
}
