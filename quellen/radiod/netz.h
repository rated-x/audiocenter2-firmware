/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * netz.h – Kabel oder WLAN (Teil von geraet.h), seit 2.7.
 *
 * Beim Hochfahren entscheidet netz-modus.sh: Steckt ein Kabel, läuft yd3app im Kabelmodus und WLAN bleibt aus. yd3app liest das nur
 * beim Start. Passt der Anschluss im Betrieb nicht mehr zum Modus, startet radiod das Radio deshalb neu. Regeln dafür:
 * - erst wenn der neue Zustand anhält (Stecken 6 s, Ziehen 15 s) und das Radio mindestens eine Minute läuft
 * - nicht im Standby (sonst ginge das Radio von allein an), nicht während Update, Suchlauf oder Senderwechsel
 * - je Umstecken höchstens drei Versuche: ABLAGE/netz-wechsel zählt sie über den Neustart hinweg, damit nie eine Schleife entsteht
 * Ohne Merker /tmp/netzmodus (Firmware bis 1.5) passiert hier nichts. Lässt sich der Anschluss nicht lesen, auch nicht.
 * Ob ein Kabel steckt, sagt der Netzwerkchip (Statusregister 1, Bit 2). /sys/class/net/eth0/carrier meldet nach dem Einschalten
 * auch ohne Kabel 1, bis der Treiber zum ersten Mal nachgesehen hat.
 */
#include <linux/mii.h>
#include <linux/sockios.h>
static const char *netzskript = "/yd3/zusatz/netz-kabel.sh";
#define NZ_MS(x) (nur_test ? (x) / 10 : (x))

static int kabel_da(void) /* 1 steckt, 0 nicht, -1 unbekannt */
{
	char v[8];
	if (kabeldatei) return read_file(kabeldatei, v, sizeof v) ? -1 : v[0] == '1' ? 1 : v[0] == '0' ? 0 : -1; /* Test */
	if (nur_test) return -1;
	struct ifreq r;
	struct mii_ioctl_data *m = (struct mii_ioctl_data *)(void *)&r.ifr_data;
	int s = socket(AF_INET, SOCK_DGRAM, 0), e = -1;
	memset(&r, 0, sizeof r);
	strcpy(r.ifr_name, "eth0");
	if (s >= 0 && ioctl(s, SIOCGMIIPHY, &r) == 0)
		for (int i = 0; i < 2; i++) { /* das Bit merkt sich Aussetzer, erst das zweite Lesen zeigt den Stand von jetzt */
			m->reg_num = MII_BMSR;
			e = ioctl(s, SIOCGMIIREG, &r) || m->val_out == 0xffff || !m->val_out ? -1 : !!(m->val_out & BMSR_LSTATUS);
		}
	if (s >= 0) close(s);
	return e;
}

/* "radiod -L" für netz-modus.sh: 0 = Kabel steckt, 1 = nach 5 s immer noch nicht, 2 = unbekannt */
static int kabel_warten(void)
{
	int k = -1;
	for (int i = 0; i < 20 && (k = kabel_da()) != 1; i++) usleep(250000);
	return k == 1 ? 0 : k == 0 ? 1 : 2;
}

static void netz_adresse_holen(void)
{
	int st;
	pid_t c = fork();
	if (!c) {
		if (fork()) _exit(0); /* Enkel läuft allein weiter */
		for (int i = 3; i < 64; i++) close(i);
		setsid();
		execl("/bin/sh", "sh", netzskript, (char *)0);
		_exit(1);
	}
	if (c > 0) waitpid(c, &st, 0);
}

/* alle 3 s */
static void kabel_takt(void)
{
	static long long seit, weg;
	static int hatte, gemeldet, getan, marke = -1; /* getan: Neustart in diesem Lauf schon ausgelöst */
	char p[160], v[16];
	if (!netz_modus) return;
	long long t = ms_jetzt();
	int da = kabel_da(), soll = da ? NETZ_KABEL : NETZ_WLAN;
	const char *ziel = da ? "kabel" : "wlan";
	if (da < 0) { seit = 0; return; }
	app_pfad(p, sizeof p, "netz-wechsel");
	if (marke < 0) marke = access(p, F_OK) == 0;

	if (soll == netz_modus) {
		seit = gemeldet = getan = 0;
		if (marke) { unlink(p); marke = 0; }
		if (!da) return;
		/* Adresse verloren (z. B. weil yd3app den Anschluss im Standby zurücksetzt)? Neu holen. Gab es nie eine, gilt die Notadresse */
		if (netz_ip("eth0")) { hatte = 1; weg = 0; }
		else if (hatte && !weg) weg = t;
		else if (hatte && t - weg >= NZ_MS(30000)) { weg = t; protokoll('n', "LAN: Adresse verloren, wird neu geholt"); netz_adresse_holen(); }
		return;
	}
	if (!seit) seit = t;
	if (t - seit < NZ_MS(da ? 6000 : 15000)) return;
	int nr = marke && read_file(p, v, sizeof v) == 0 && !strncmp(v, ziel, strlen(ziel)) ? atoi(v + strlen(ziel)) : 0;
	if (nr >= 3) {
		if (!gemeldet) { gemeldet = 1; protokoll('n', "Netzwechsel hat nicht geklappt, bitte Kabel neu stecken oder Radio neu starten"); }
		return;
	}
	if (getan || t < NZ_MS(60000) || !radio_an || nav_an() || such_an || upload_an || fw_laedt || fw_pid || app_pid || wlan_neustart) return;
	int l = snprintf(v, sizeof v, "%s %d\n", ziel, nr + 1);
	if (schreib_ganz(p, v, (size_t)l) < 0) return; /* ohne Merker kein Neustart */
	marke = getan = 1;
	protokoll('n', da ? "Kabel eingesteckt, Neustart mit LAN" : "Kabel gezogen, Neustart mit WLAN");
	neustart();
}
