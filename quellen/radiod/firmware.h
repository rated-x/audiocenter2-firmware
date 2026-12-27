/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * firmware.h – ganze Firmware (rootfs2) über die Webseite einspielen (Teil von geraet.h), seit 2.1.
 *
 * radiod nimmt die Datei nur an und prüft sie. Geschrieben wird erst nach einem Neustart, bevor yd3app läuft: runmmi.sh findet
 * FW/auftrag und startet firmware-update.sh aus dem Arbeitsspeicher. Hinter dem Image hängt ein 2048-Byte-Block mit Kennung,
 * Prüfsumme und Fassung (image_kennung.py); Dateien ohne ihn werden abgelehnt. Der Kernel stört sich nicht daran.
 */
#define FW_ANHANG 2048
#define FW_KENNUNG "RM50-FIRMWARE-1\n"
#define FW_MAX 18874368L /* Größe von rootfs2 (mtd8) */
static const char *fw_dir = "/root/update", *fw_fassung = "/yd3/zusatz/fassung";
static pid_t fw_pid;
static int fw_bereit, fw_laedt;
static char fw_fehler[120], fw_neu[16], fw_jetzt[16], fw_ergebnis[160];

static void fw_pfad(char *p, size_t n, const char *name) { pfad(p, n, fw_dir, name); }

static void fw_weg(void) /* hochgeladene Dateien wegräumen, das Ergebnis des letzten Updates bleibt */
{
	static const char *n[] = { "auftrag", "rootfs2.teil", "rootfs2.img", "rootfs2.md5", "fassung.neu" };
	char p[160];
	for (size_t i = 0; i < sizeof n / sizeof *n; i++) { fw_pfad(p, sizeof p, n[i]); unlink(p); }
	fw_bereit = 0;
	fw_neu[0] = 0;
}

static void fw_init(void)
{
	char p[160];
	read_file(fw_fassung, fw_jetzt, sizeof fw_jetzt);
	fw_pfad(p, sizeof p, "ergebnis");
	read_file(p, fw_ergebnis, sizeof fw_ergebnis);
	if (probelauf) return;
	fw_pfad(p, sizeof p, "rootfs2.teil");
	unlink(p);
	fw_pfad(p, sizeof p, "fassung.neu"); /* wird als Letztes angelegt: dann ist alles geprüft */
	if (read_file(p, fw_neu, sizeof fw_neu) == 0 && fw_neu[0]) fw_bereit = 1;
}

/* Kindprozess: prüft die Datei so, wie sie im Flash steht. Endet mit der Nummer des Fehlers. */
static const char *const fw_grund[] = { "", "Datei nicht lesbar", "Das ist keine Firmware für dieses Radio (Kennung fehlt)", "Datei ist beschädigt (Prüfsumme falsch), bitte noch einmal hochladen", "Ablegen fehlgeschlagen" };

static int fw_pruefen(void)
{
	char p[160], q[160], a[FW_ANHANG + 1], md5[33], soll[33] = "", neu[16] = "", m[5] = "", *z;
	struct stat st;
	fw_pfad(p, sizeof p, "rootfs2.teil");
	int fd = open(p, O_RDONLY);
	if (fd < 0 || fstat(fd, &st) < 0 || pread(fd, m, 4, 0) != 4 || pread(fd, a, FW_ANHANG, st.st_size - FW_ANHANG) != FW_ANHANG) return 1;
	close(fd);
	a[FW_ANHANG] = 0;
	if (memcmp(m, "hsqs", 4) || st.st_size % 2048 || strncmp(a, FW_KENNUNG, strlen(FW_KENNUNG))) return 2;
	if ((z = strstr(a, "\nmd5="))) sscanf(z + 5, "%32[0-9a-f]", soll);
	if ((z = strstr(a, "\nfassung="))) sscanf(z + 9, "%15[0-9A-Za-z.]", neu);
	if (strlen(soll) != 32 || !neu[0]) return 2;
	if (md5_teil(p, st.st_size - FW_ANHANG, md5) < 0) return 1;
	if (strcmp(md5, soll)) return 3;
	if (md5_datei(p, md5) < 0) return 1; /* über alles: damit prüft firmware-update.sh vor und nach dem Schreiben */
	fw_pfad(q, sizeof q, "rootfs2.img");
	if (rename(p, q) < 0) return 4;
	fw_pfad(q, sizeof q, "rootfs2.md5");
	if (schreib_ganz(q, md5, 32) < 0) return 4;
	fw_pfad(q, sizeof q, "fassung.neu");
	if (schreib_ganz(q, neu, strlen(neu)) < 0) return 4;
	sync();
	return 0;
}

static void fw_geladen(void)
{
	fw_laedt = 0;
	fw_pid = fork();
	if (!fw_pid) { for (int i = 3; i < 64; i++) close(i); _exit(fw_pruefen()); }
	if (fw_pid < 0) { fw_pid = 0; snprintf(fw_fehler, sizeof fw_fehler, "Prüfung ließ sich nicht starten"); fw_weg(); }
}

static void fw_takt(void)
{
	int s;
	if (!fw_pid || waitpid(fw_pid, &s, WNOHANG) != fw_pid) return;
	fw_pid = 0;
	int k = WIFEXITED(s) ? WEXITSTATUS(s) : 1;
	if (k) {
		snprintf(fw_fehler, sizeof fw_fehler, "%s", fw_grund[k < 5 ? k : 1]);
		fw_weg();
		protokoll('s', "Firmware abgelehnt: %.60s", fw_fehler);
		return;
	}
	char p[160];
	fw_pfad(p, sizeof p, "fassung.neu");
	read_file(p, fw_neu, sizeof fw_neu);
	fw_bereit = 1;
	protokoll('s', "Firmware %s geprüft und bereit", fw_neu);
}

/* vor dem Hochladen; 0 = Text in *g */
static int fw_platz(long n, const char **g)
{
	struct statfs s;
	*g = "Datei zu klein oder zu groß für eine Firmware";
	if (n < (nur_test ? 4096 : 1000000) || n > FW_MAX || n % 2048) return -1;
	*g = "Es läuft schon ein Update";
	if (fw_pid || upload_an || app_pid || wlan_neustart) return -1;
	*g = "Bitte erst zurück auf UKW schalten, dann hochladen";
	if (inet_aktiv() || nav_an()) return -1;
	fw_weg();
	fw_fehler[0] = 0;
	mkdir(fw_dir, 0755);
	*g = "Zu wenig freier Speicher im Radio";
	return statfs(fw_dir, &s) == 0 && (long long)s.f_bavail * s.f_bsize > n + 2000000LL ? 0 : -1;
}

static int fw_installieren(const char **g)
{
	char p[160];
	*g = "Es ist keine geprüfte Firmware da";
	if (!fw_bereit || fw_pid || upload_an) return -2;
	*g = "Gerade läuft ein anderes Update oder ein Neustart";
	if (app_pid || wlan_neustart) return -2;
	*g = "Auftrag ließ sich nicht ablegen";
	fw_pfad(p, sizeof p, "ergebnis");
	unlink(p);
	fw_pfad(p, sizeof p, "auftrag");
	if (schreib_ganz(p, "schreiben\n", 10) < 0) return -1;
	protokoll('s', "Firmware %s wird nach dem Neustart geschrieben", fw_neu);
	return neustart();
}

static void fw_json(struct out *o)
{
	put(o, "{\"jetzt\":");
	put_jstr(o, fw_jetzt, sizeof fw_jetzt, 0);
	put(o, ",\"neu\":");
	put_jstr(o, fw_neu, sizeof fw_neu, 0);
	put(o, ",\"stand\":\"%s\",\"fehler\":", fw_laedt ? "laedt" : fw_pid ? "prueft" : fw_bereit ? "bereit" : "leer");
	put_jstr(o, fw_fehler, sizeof fw_fehler, 0);
	put(o, ",\"ergebnis\":");
	put_jstr(o, fw_ergebnis, sizeof fw_ergebnis, 0);
	put(o, "}");
}
