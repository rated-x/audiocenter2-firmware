/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * tunerfix – behebt einen Hänger im I2C-Treiber des Radios und wacht über den Tuner (seit 1.2).
 *
 * Fehler im Kernel 2.6.28.9 vom 10.12.2012, dw_i2c_xfer (0xc01f07d8): Vor jeder Übertragung wartet der Treiber ohne Zeitlimit darauf,
 * dass der Bus frei ist (Statusbit 8). Der Interrupt weckt aber schon, während das Stoppsignal noch läuft; danach kommt kein Weckruf
 * mehr. Trifft die nächste Übertragung genau diesen Augenblick, schläft sie für immer, hält dabei die Sperre des I2C-Busses, und
 * alles, was den Tuner braucht, bleibt stehen (Anzeige, Tasten, Webseite).
 *
 * "tunerfix patch"  ändert drei Befehle NUR IM ARBEITSSPEICHER: statt endlos zu schlafen, sieht der Treiber alle 10 ms nach.
 *                   Muss vor yd3app laufen. Ändert nichts, wenn Kernel oder Befehle nicht genau passen.
 * "tunerfix zeige"  sieht nur nach (0 behoben, 1 im Original, 2 unbekannt).
 * "tunerfix wache"  startet das Radio neu, wenn radiod 60 s steht und der Tuner in der Zeit nichts übertragen hat.
 */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define AB 0xc01f0894LL
static const char soll_kern[] = "#1 PREEMPT Mon Dec 10 21:17:45 CST 2012";
static const unsigned alt_[7] = { 0xe596300c, 0xe5933004, 0xe5933000, 0xe3130001, 0x1a000062, 0xeb026492, 0xeaffffee };
static const unsigned neu_[7] = { 0xe596300c, 0xe5933004, 0xe5933000, 0xe3a00001, 0xe1a00000, 0xeb0266ec, 0xeaffffee };
/* mov r0,#1 / nop / bl schedule_timeout. Reihenfolge: jeder Zwischenstand ist für sich gültig */
static const int folge[3] = { 4, 3, 5 };

/* im Test umgebogen */
static const char *kmem = "/dev/kmem", *wurzel = "", *kern;
static int frist = 60, mindest = 300, takt = 5;

static int lies(const char *p, char *b, size_t n)
{
	char w[300];
	snprintf(w, sizeof w, "%s%s", wurzel, p);
	int f = open(w, O_RDONLY);
	b[0] = 0;
	if (f < 0) return -1;
	ssize_t k = read(f, b, n - 1);
	close(f);
	b[k > 0 ? k : 0] = 0;
	return k > 0 ? 0 : -1;
}

static int stand(int f)
{
	unsigned w[7];
	if (pread(f, w, sizeof w, AB) != (ssize_t)sizeof w) return 2;
	if (!memcmp(w, neu_, sizeof w)) return 0;
	return memcmp(w, alt_, sizeof w) ? 2 : 1;
}

static int patch(int schreiben)
{
	struct utsname u;
	uname(&u);
	if (strcmp(kern ? kern : u.version, soll_kern)) { puts("unbekannter Kernel, nichts geändert"); return 2; }
	int f = open(kmem, schreiben ? O_RDWR : O_RDONLY);
	if (f < 0) { perror(kmem); return 2; }
	int s = stand(f);
	if (s == 1 && schreiben) {
		for (int i = 0; i < 3; i++) {
			int k = folge[i];
			if (pwrite(f, &neu_[k], 4, AB + 4 * k) != 4) { perror("schreiben"); break; }
		}
		/* Befehlscache: ein Wechsel des Adressraums leert ihn auf dem ARM926 (cpu_arm926_switch_mm) */
		for (int i = 0; i < 2; i++) { pid_t c = fork(); if (!c) _exit(0); if (c > 0) waitpid(c, 0, 0); }
		s = stand(f);
	}
	close(f);
	puts(s == 0 ? "behoben" : s == 1 ? "original" : "unerwartete Befehle, nichts geändert");
	return s;
}

static long zaehler(void) /* Interrupts des I2C-Treibers */
{
	char b[2048], *p;
	if (lies("/proc/interrupts", b, sizeof b) || !(p = strstr(b, "dw_i2c"))) return -1;
	while (p > b && p[-1] != '\n') p--;
	return (p = strchr(p, ':')) ? atol(p + 1) : -1;
}

static long laufzeit(void) { char b[64]; return lies("/proc/uptime", b, sizeof b) ? -1 : atol(b); }

/* welche Prozesse wo warten; läuft im Kindprozess, damit ein Hänger dabei den Neustart nicht aufhält */
static void protokoll(long z)
{
	char p[300], b[512], w[64];
	struct stat st;
	snprintf(p, sizeof p, "%s/root/zusatz/haenger.log", wurzel);
	FILE *o = fopen(p, !stat(p, &st) && st.st_size < 24000 ? "a" : "w");
	if (!o) return;
	setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1); /* deutsche Zeit, ohne Zeitzonendateien */
	tzset();
	time_t t = time(0);
	strftime(b, sizeof b, "%d.%m.%Y %H:%M:%S", localtime(&t));
	fprintf(o, "## %s Tuner steht, Neustart; Laufzeit %ld s, I2C-Interrupts %ld\n", b, laufzeit(), z);
	snprintf(p, sizeof p, "%s/proc", wurzel);
	DIR *d = opendir(p);
	for (struct dirent *e; d && (e = readdir(d)); ) {
		if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
		snprintf(p, sizeof p, "%s/proc/%.20s/task", wurzel, e->d_name);
		DIR *q = opendir(p);
		for (struct dirent *g; q && (g = readdir(q)); ) {
			if (g->d_name[0] == '.') continue;
			snprintf(p, sizeof p, "/proc/%.20s/task/%.20s/stat", e->d_name, g->d_name);
			char *k;
			if (lies(p, b, sizeof b) || !(k = strrchr(b, ')')) || !k[1]) continue;
			k[3] = 0; /* bis zum Zustand */
			snprintf(p, sizeof p, "/proc/%.20s/task/%.20s/wchan", e->d_name, g->d_name);
			lies(p, w, sizeof w);
			fprintf(o, "%s %s\n", b, w);
		}
		if (q) closedir(q);
	}
	if (d) closedir(d);
	fflush(o);
	fsync(fileno(o));
	fclose(o);
}

static int wache(void)
{
	long z = -1, seit = 0;
	char alt[64] = "", b[64];
	mlockall(MCL_CURRENT | MCL_FUTURE);
	for (;; sleep((unsigned)takt)) {
		long l = laufzeit(), n = zaehler();
		int da = !lies("/tmp/radiod-puls", b, sizeof b); /* "<pid> <laufende Nummer>" */
		/* alles in Ordnung, solange sich eins von beiden bewegt, oder radiod gar nicht läuft */
		if (!da || strcmp(b, alt) || n != z || n < 0 || atoi(b) <= 1 || (kill(atoi(b), 0) && errno == ESRCH)) {
			strcpy(alt, b);
			z = n;
			seit = l;
			continue;
		}
		if (l - seit < frist || l < mindest) continue;
		pid_t c = fork();
		if (!c) { protokoll(n); _exit(0); }
		for (int i = 0; c > 0 && i < 150 && waitpid(c, 0, WNOHANG) != c; i++) usleep(100000);
		if (*wurzel) { puts("NEUSTART"); return 0; }
		reboot(RB_AUTOBOOT);
	}
}

int main(int n, char **a)
{
	const char *t = getenv("TUNERFIX_TEST"); /* Ordner statt /, kurze Fristen */
	static char k[256];
	if (t) {
		wurzel = t; frist = 3; mindest = 10; takt = 1; kern = getenv("TUNERFIX_KERN");
		snprintf(k, sizeof k, "%s/kmem", t);
		kmem = k;
	}
	if (n == 2 && !strcmp(a[1], "patch")) return patch(1);
	if (n == 2 && !strcmp(a[1], "zeige")) return patch(0);
	if (n == 2 && !strcmp(a[1], "wache")) return wache();
	fputs("tunerfix patch|zeige|wache\n", stderr);
	return 2;
}
