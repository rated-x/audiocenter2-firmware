/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * durchsage.h – Lautstärke bei Verkehrsdurchsagen anheben (Teil von geraet.h, nach der Lautstärke), seit 2.1. Ab Werk aus.
 *
 * Regeln: nur bei UKW; ist das Radio schon lauter, bleibt es so; dreht jemand währenddessen selbst, gilt das und es wird nichts
 * zurückgestellt; nach DS_HOECHST ist Schluss, bis der Sender die Durchsage einmal beendet hat.
 * Der vorherige Stand liegt in ds_datei, damit er auch nach Ausschalten oder einem Absturz mitten in der Durchsage zurückkommt.
 */
#define DS_HOECHST (nur_test ? 6000 : 8 * 60000)
static struct { int an, gesetzt, vorher, erreicht, sperre, kanal, zurueck, zurueck_von, stumm; long long seit; } ds = { .gesetzt = -1, .vorher = -1, .zurueck = -1 };

static void ds_pfad(char *p, size_t n) { if (nur_test) pfad(p, n, ablage, "radiod-durchsage"); else snprintf(p, n, "/tmp/radiod-durchsage"); }

static void ds_merken(int an)
{
	char p[160], b[24];
	ds_pfad(p, sizeof p);
	if (an) schreib_ganz(p, b, (size_t)snprintf(b, sizeof b, "%d %d", ds.vorher, ds.gesetzt));
	else unlink(p);
}

static void ds_init(void)
{
	char p[160], b[24];
	int v, g;
	ds_pfad(p, sizeof p);
	if (!probelauf && lies_ganz(p, b, sizeof b) > 0 && sscanf(b, "%d %d", &v, &g) == 2 && v >= 0 && v <= 32) { ds.zurueck = v; ds.zurueck_von = g; }
}

/* jemand regelt selbst: nichts mehr zurückstellen */
static void ds_eingriff(void)
{
	ds.stumm = 0;
	if (ds.vorher < 0 && ds.zurueck < 0) return;
	ds.vorher = ds.zurueck = -1;
	ds_merken(0);
}

static void ds_ende(const char *warum)
{
	ds.an = 0;
	if (ds.vorher >= 0) { ds.zurueck = ds.vorher; ds.zurueck_von = ds.erreicht ? ds.gesetzt : -1; }
	ds.vorher = -1;
	if (stumm_hw) ds.stumm = 1; /* währenddessen stummgeschaltet: so bleiben */
	protokoll('r', "Verkehrsdurchsage beendet%s", warum);
}

static void ds_takt(void)
{
	long long t = ms_jetzt();
	int ukw = radio_an && !such_an && !nam.an && !inet_aktiv() && !nav_an(), ta = durchsage_jetzt(), ruhig = !laut_pid && laut_ziel < 0 && laut >= 0 && !cinch();
	if (!ta) ds.sperre = 0;
	if (ds.an) {
		if (ds.vorher >= 0 && ruhig) {
			if (laut == ds.gesetzt) ds.erreicht = 1;
			else if (ds.erreicht && radio_an) { protokoll('r', "Lautstärke von Hand geändert, bleibt so"); ds_eingriff(); }
		}
		if (!ukw || rt_kanal != ds.kanal) ds_ende(" (umgeschaltet)");
		else if (!ta || !es.ta) ds_ende("");
		else if (t - ds.seit > DS_HOECHST) { ds.sperre = 1; ds_ende(" (Höchstdauer erreicht)"); }
	} else if (ta && ukw && es.ta && !ds.sperre && ds.zurueck < 0 && ruhig && !start_offen && t >= strom_ruhe) {
		int ziel = es.talaut < es.vmax ? es.talaut : es.vmax;
		ds.an = 1;
		ds.seit = t;
		ds.kanal = rt_kanal;
		ds.erreicht = 0;
		ds.vorher = -1;
		if (laut < ziel && ((laut > 0 && !stumm_hw) || es.tastumm)) {
			ds.stumm = stumm_hw; /* Drehen hebt Stumm auf, danach wieder stumm */
			ds.vorher = laut;
			ds.gesetzt = ziel;
			ds_merken(1);
			laut_ziel = ziel;
			protokoll('r', "Verkehrsdurchsage: Lautstärke von %d auf %d", ds.vorher, ziel);
		} else if (stumm_hw && es.tastumm) { ds.stumm = 1; fern_druecken(T_STUMM); protokoll('r', "Verkehrsdurchsage: Ton an"); }
		else protokoll('r', "Verkehrsdurchsage läuft, Lautstärke bleibt %d", laut);
	}
	/* zurückstellen, sobald es geht (nach dem Ausschalten also beim nächsten Einschalten) */
	if (ds.zurueck >= 0 && radio_an && ruhig && !such_an && !nam.an && !nav_an() && !start_offen && t >= strom_ruhe) {
		if (ds.zurueck_von < 0 || laut == ds.zurueck_von) laut_ziel = ds.zurueck < es.vmax ? ds.zurueck : es.vmax;
		ds.zurueck = -1;
		ds_merken(0);
	} else if (ds.stumm && !ds.an && radio_an && ruhig && !such_an && !nav_an()) {
		ds.stumm = 0;
		if (!stumm_hw) fern_druecken(T_STUMM);
	}
}
