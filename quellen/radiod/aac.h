/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * aac.h – AAC-Sender für den Durchreicher in internet.h, seit radiod 1.8.
 *
 * Der mplayer des Radios kann AAC nur dumpf (AAC+ ohne Höhen) und blieb damit über yd3app hängen. Deshalb rechnet der
 * Durchreicher AAC selbst in WAV um. mplayer nimmt WAV ohne Ende aber nur, wenn es als audio/mpeg angekündigt wird; bei
 * audio/x-wav liest er bis zum Schluss und spielt nichts (gemessen am Gerät 24.12.26).
 * Decoder: FAAD2 2.11.4 in Festkomma mit Reparaturen, siehe build/aac/. AAC wird mono, sonst reicht die Rechenzeit nicht
 * (AAC 192 kbit/s in Stereo setzte am Gerät aus). MP3 bleibt Stereo.
 * Mono geht als ein Kanal hinaus (halbe Datenmenge); yd3app startet mplayer mit "-af channels=2", das verdoppelt ihn.
 */
#include "neaacdec.h"

#define AAC_MUELL (64 * 1024) /* so viel ohne einen lesbaren Block heißt: das ist kein AAC im ADTS-Rahmen */

/*
 * mplayer beginnt schon mit 0,2 s Vorrat; mit zwei offenen Webseiten setzte der Ton dadurch in den ersten Sekunden aus
 * (am Gerät 24.12.26). Deshalb erst Vorrat sammeln (1,7 s bei 48 kHz) und auf einen Schlag senden.
 */
#define AAC_VORRAT (160 * 1024)

static struct {
	char *vor;
	int vn;
	NeAACDecHandle h;
	unsigned long rate;
	int n, leer, fehler, wav; /* leer: Bytes seit dem letzten Ton; wav: Kopf ist gesendet */
	unsigned char b[2 * 8192];
} *aa;

static int alles_senden(int fd, const void *p, size_t n)
{
	const char *c = p;
	while (n) {
		ssize_t w = send(fd, c, n, MSG_NOSIGNAL);
		if (w <= 0) return -1;
		c += w;
		n -= (size_t)w;
	}
	return 0;
}

static void le(unsigned char *z, unsigned long w, int n) { while (n--) { *z++ = (unsigned char)w; w >>= 8; } }

static int wav_kopf(int fd, unsigned long rate)
{
	unsigned char k[44] = "RIFF....WAVEfmt ";
	le(k + 4, 0x7fffffff, 4);
	le(k + 16, 16, 4);
	le(k + 20, 1, 2);
	le(k + 22, 1, 2);
	le(k + 24, rate, 4);
	le(k + 28, rate * 2, 4);
	le(k + 32, 2, 2);
	le(k + 34, 16, 2);
	memcpy(k + 36, "data", 4);
	le(k + 40, 0x7fffffff - 36, 4);
	return alles_senden(fd, k, sizeof k);
}

static void aac_neu(void) /* neue Verbindung: halbe Blöcke und Zustand weg */
{
	if (!aa) {
		if (!(aa = calloc(1, sizeof *aa)) || !(aa->vor = malloc(AAC_VORRAT))) _exit(1);
		if (!nur_test && nice(5) < 0) { } /* Tasten und Abspieler gehen vor */
	}
	if (aa->h) NeAACDecClose(aa->h);
	aa->h = 0;
	aa->n = aa->fehler = 0;
}

/* ein vollständiger Block. 1 Ton gesendet, 0 nichts, -1 Abspieler weg oder Abtastrate gewechselt */
static int aac_block(int fd, unsigned char *b, int n)
{
	NeAACDecFrameInfo i;
	short *p;
	if (!aa->h) {
		unsigned long r;
		unsigned char k;
		if (!(aa->h = NeAACDecOpen())) _exit(1);
		NeAACDecConfigurationPtr c = NeAACDecGetCurrentConfiguration(aa->h);
		c->outputFormat = FAAD_FMT_16BIT;
		c->downMatrix = 1;
		NeAACDecSetConfiguration(aa->h, c);
		if (NeAACDecInit(aa->h, b, (unsigned long)n, &r, &k) < 0) { NeAACDecClose(aa->h); aa->h = 0; return 0; }
	}
	p = NeAACDecDecode(aa->h, &i, b, (unsigned long)n);
	if (i.error) { if (++aa->fehler >= 10) { NeAACDecClose(aa->h); aa->h = 0; aa->fehler = 0; } return 0; }
	aa->fehler = 0;
	if (!p || !i.samples || i.channels < 1 || i.channels > 2 || i.samples / i.channels > 2048) return 0;
	if (!aa->wav) {
		aa->wav = 1;
		aa->rate = i.samplerate;
		if (wav_kopf(fd, aa->rate)) return -1;
	} else if (aa->rate != i.samplerate) return -1; /* mplayer meldet sich dann selbst neu */
	int m = (int)(i.samples / i.channels);
	if (i.channels == 2) for (int k = 0; k < m; k++) p[k] = (short)((p[2 * k] + p[2 * k + 1]) / 2); /* meist schon gleich */
	if (!aa->vor) return alles_senden(fd, p, (size_t)m * 2) ? -1 : 1;
	memcpy(aa->vor + aa->vn, p, (size_t)m * 2);
	aa->vn += m * 2;
	if (aa->vn + 2 * 2048 > AAC_VORRAT) {
		if (alles_senden(fd, aa->vor, (size_t)aa->vn)) return -1;
		free(aa->vor);
		aa->vor = 0;
	}
	return 1;
}

/* nimmt beliebige Stücke. 1 Ton gesendet, 0 noch nichts, -1 Abspieler weg, -2 kein lesbares AAC */
static int aac_schub(int fd, const char *d, int n)
{
	int ton = 0;
	aa->leer += n;
	while (n > 0) {
		int k = (int)sizeof aa->b - aa->n, p = 0;
		if (k > n) k = n;
		memcpy(aa->b + aa->n, d, (size_t)k);
		aa->n += k;
		d += k;
		n -= k;
		while (aa->n - p >= 9) {
			unsigned char *b = aa->b + p;
			int l = (b[3] & 3) << 11 | b[4] << 3 | b[5] >> 5;
			if (b[0] != 0xff || (b[1] & 0xf6) != 0xf0 || l < 9) { p++; continue; }
			if (aa->n - p < l + 2) break; /* der nächste Rahmen muss sich anschließen, sonst war es Zufall */
			if (b[l] != 0xff || (b[l + 1] & 0xf6) != 0xf0) { p++; continue; }
			int e = aac_block(fd, b, l);
			if (e < 0) return -1;
			if (e) { ton = 1; aa->leer = 0; }
			p += l;
		}
		memmove(aa->b, aa->b + p, (size_t)(aa->n -= p));
	}
	return ton ? 1 : aa->leer > AAC_MUELL ? -2 : 0;
}
