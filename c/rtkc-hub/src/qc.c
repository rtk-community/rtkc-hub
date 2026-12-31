/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Contrôle qualité d'un flux RTCM (crates/hub/src/qc.rs). Voir qc.h.
 */
#include <inttypes.h>
#include <math.h>
#include <stdbit.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jansson.h>

#include "json.h"
#include "qc.h"

#include "gnss_codec/gc_bits.h"
#include "gnss_codec/gc_classify.h"
#include "gnss_codec/gc_msm.h"
#include "gnss_codec/gc_time.h"

#include "mh_common.h"

double mh_qc_part_crc(uint32_t frames, uint32_t crc_errors)
{
	/* Le décodeur ne compte dans frames que les trames valides. */
	uint64_t total = (uint64_t)frames + crc_errors;
	return total ? (double)crc_errors / (double)total : NAN;
}

void mh_qc_init(mh_qc_analyzer *a, const char *mountpoint, const gc_ecef *reference)
{
	memset(a, 0, sizeof *a);
	snprintf(a->mountpoint, sizeof a->mountpoint, "%s", mountpoint);
	gc_framer_init(&a->framer);
	mh_qc_set_reference(a, reference);
}

void mh_qc_free(mh_qc_analyzer *a)
{
	gc_framer_free(&a->framer);
	free(a->epochs);
	free(a->latencies);
	a->epochs = nullptr;
	a->latencies = nullptr;
}

void mh_qc_set_reference(mh_qc_analyzer *a, const gc_ecef *reference)
{
	a->has_ref = reference != nullptr;
	if (reference)
		a->reference = *reference;
}

/* BTreeSet<&'static str> : insertion triée (ordre des octets), sans doublon. */
static void band_insert(mh_qc_analyzer *a, int c, const char *b)
{
	size_t n = a->nbands[c], k = 0;
	while (k < n && strcmp(a->bands[c][k], b) < 0)
		k++;
	if (k < n && !strcmp(a->bands[c][k], b))
		return;
	if (n >= 32)
		return; /* 32 signaux au plus par MSM : jamais plus de 32 bandes */
	memmove(&a->bands[c][k + 1], &a->bands[c][k], (n - k) * sizeof a->bands[c][0]);
	a->bands[c][k] = b;
	a->nbands[c] = n + 1;
}

/* epochs.insert((constellation, clé)) : vrai si nouvelle. */
static bool epoch_insert(mh_qc_analyzer *a, gc_constellation c, int64_t key)
{
	for (size_t i = 0; i < a->nepochs; i++)
		if (a->epochs[i].c == c && a->epochs[i].key == key)
			return false;
	if (a->nepochs == a->cap_epochs) {
		size_t nc = a->cap_epochs ? a->cap_epochs * 2 : 64;
		mh_qc_epoch *p = realloc(a->epochs, nc * sizeof *p);
		if (!p) {
			a->oom = true;
			return false;
		}
		a->epochs = p;
		a->cap_epochs = nc;
	}
	a->epochs[a->nepochs++] = (mh_qc_epoch){c, key};
	return true;
}

static void latency_push(mh_qc_analyzer *a, double l)
{
	if (a->nlat == a->cap_lat) {
		size_t nc = a->cap_lat ? a->cap_lat * 2 : 64;
		double *p = realloc(a->latencies, nc * sizeof *p);
		if (!p) {
			a->oom = true;
			return;
		}
		a->latencies = p;
		a->cap_lat = nc;
	}
	a->latencies[a->nlat++] = l;
}

/* Les anciens messages GLONASS portent l'heure de la journée sans le
 * jour de semaine. Le codec choisit alors la journée la plus proche. */
static void temoin_ancien(mh_temoin *a, unsigned type, const uint8_t *p, size_t n, int64_t now)
{
	static const unsigned bits[] = {58, 74, 101, 125, 64, 79, 107, 130};
	if (!((type >= 1001 && type <= 1004) || (type >= 1009 && type <= 1012)))
		return;
	bool glo = type >= 1009;
	gc_bitreader r;
	gc_br_init(&r, p, n);
	uint64_t id, date, ns;
	bool suite;
	if (!gc_br_skip(&r, 12) || !gc_br_u(&r, 12, &id) || !gc_br_u(&r, glo ? 27 : 30, &date) ||
	    !gc_br_bool(&r, &suite) || !gc_br_u(&r, 5, &ns) || !ns || !gc_br_skip(&r, 4))
		return;
	if ((gc_br_pos(&r) + ns * bits[type - (glo ? 1005u : 1001u)] + 7) / 8 != n ||
	    date >= (glo ? 86400000u : 604800000u))
		return;
	gc_msm_epoch e = {.kind = glo ? GC_EPOCH_GLONASS : GC_EPOCH_GPS_TOW, .day = 7};
	if (glo)
		e.tod_ms = (uint32_t)date;
	else
		e.tow = (uint32_t)date;
	int64_t age;
	if (gc_latency_ms(&e, now, &age) == GC_OK)
		mh_t_epoch(a, (unsigned)id, type, UINT64_MAX, now, age, suite);
}

static void on_frame(mh_qc_analyzer *a, const gc_frame *f, int64_t now_ms)
{
	a->frames++;
	uint16_t t = gc_frame_msg_type(f->raw, f->len);
	a->msg_counts[t]++;
	a->msg_bytes[t] += f->len;
	a->has_last[t] = true;
	a->last_by_type[t] = now_ms;
	size_t off, pl;
	gc_frame_payload(f->raw, f->len, &off, &pl);
	const uint8_t *payload = f->raw + off;
	switch (gc_family_of(t)) {
	case GC_FAMILY_LEGACY_OBS:
		temoin_ancien(&a->temoin, t, payload, pl, now_ms);
		break;
	case GC_FAMILY_MSM: {
		gc_msm_header h;
		if (gc_msm_observations(payload, pl, &h) != GC_OK) {
			/* Un dernier message sans mesure ferme quand même l'époque commencée. */
			int64_t retard;
			if (gc_decode_msm_header(payload, pl, &h) == GC_OK && !h.cells && !h.multiple_message &&
			    a->temoin.identifie && a->temoin.station == h.station_id &&
			    gc_latency_ms(&h.epoch, now_ms, &retard) == GC_OK && now_ms - retard == a->temoin.dernier)
				a->temoin.fragment = false;
			break;
		}
		int c = (int)h.constellation;
		if (c < 0 || c >= MH_QC_CONST)
			break;
		if (h.constellation == GC_GLONASS)
			a->glonass_seen = true;
		a->sats_seen[c] = true;
		uint64_t sats = 0;
		for (size_t i = 0; i < h.n_satellites; i++)
			if (h.satellites[i] >= 1 && h.satellites[i] <= 64)
				sats |= 1ull << (h.satellites[i] - 1);
		a->sats[c] |= sats;
		const char *b[32];
		size_t nb = 0;
		a->bands_seen[c] = true;
		if (gc_msm_bands(&h, b, &nb) == GC_OK)
			for (size_t i = 0; i < nb; i++)
				band_insert(a, c, b[i]);
		int64_t key = h.epoch.kind == GC_EPOCH_GLONASS
				      ? (int64_t)h.epoch.day * 86400000 + (int64_t)h.epoch.tod_ms
				      : (int64_t)h.epoch.tow;
		/* gc_msm_observations a déjà vérifié la longueur et l'heure. L'en-tête rendu ne garde que
		 * les cellules mesurées : la longueur ne se recalcule pas à partir de lui. */
		int64_t age;
		if ((h.epoch.kind != GC_EPOCH_GLONASS || h.epoch.day <= 6) &&
		    gc_latency_ms(&h.epoch, now_ms, &age) == GC_OK)
			mh_t_epoch(&a->temoin, h.station_id, t, sats, now_ms, age, h.multiple_message);
		/* Latence mesurée une fois par époque et par constellation (premier message). */
		if (epoch_insert(a, h.constellation, key)) {
			int64_t l;
			/* Une latence absurde (horloge du récepteur ou de l'hôte fausse) est écartée. */
			if (gc_latency_ms(&h.epoch, now_ms, &l) == GC_OK && l >= -5000 && l <= 600000)
				latency_push(a, (double)l);
		}
		break;
	}
	case GC_FAMILY_STATION:
		if (t == 1005 || t == 1006) {
			gc_station_position p;
			if (gc_decode_1005(payload, pl, &p) == GC_OK) {
				a->has_1005 = true;
				a->last_1005 = now_ms;
				a->has_position = true;
				a->last_position = p;
				a->recu_position_ms = now_ms;
			}
		} else if (t == 1033) {
			gc_receiver_info r;
			if (gc_decode_1033(payload, pl, &r) == GC_OK) {
				a->has_1033 = true;
				a->last_1033 = now_ms;
				a->has_receiver = true;
				a->last_receiver = r;
			}
		}
		break;
	case GC_FAMILY_GLONASS_BIAS:
		a->has_1230 = true;
		a->last_1230 = now_ms;
		break;
	case GC_FAMILY_EPHEMERIS:
		a->has_eph = true;
		a->last_eph = now_ms;
		break;
	default:
		break;
	}
}

size_t mh_qc_push(mh_qc_analyzer *a, const uint8_t *data, size_t n, int64_t now_ms)
{
	return mh_qc_push_frames(a, data, n, now_ms, nullptr, nullptr);
}

size_t mh_qc_push_frames(mh_qc_analyzer *a, const uint8_t *data, size_t n, int64_t now_ms, mh_qc_frame_fn fn,
			 void *ctx)
{
	a->bytes += n;
	if (n) {
		a->has_data = true;
		a->last_data_ms = now_ms;
	}
	if (gc_framer_push(&a->framer, data, n) != GC_OK)
		a->oom = true;
	size_t k = 0;
	gc_frame f;
	while (gc_framer_next_frame(&a->framer, &f) == GC_OK) {
		on_frame(a, &f, now_ms);
		if (fn)
			fn(ctx, &f);
		k++;
	}
	return k;
}

static void put_str(mh_buf *out, const char *s, size_t n)
{
	json_t *j = json_stringn(s, n);
	if (!j || mh_json_dump(j, out) != 0)
		out->failed = true;
	json_decref(j);
}

static void put_opt_f64(mh_buf *out, bool has, double v)
{
	if (has)
		mh_json_put_f64(v, out);
	else
		mh_buf_puts(out, "null");
}

void mh_qc_position_json(const gc_station_position *p, mh_buf *out)
{
	mh_buf_putf(out,
		    "{\"msg_type\":%u,\"station_id\":%u,\"itrf_year\":%u,\"gps\":%s,\"glonass\":%s,\"galileo\":%s,"
		    "\"non_physical\":%s,\"single_oscillator\":%s,\"quarter_cycle\":%u,\"x\":",
		    p->msg_type, p->station_id, p->itrf_year, p->gps ? "true" : "false", p->glonass ? "true" : "false",
		    p->galileo ? "true" : "false", p->non_physical ? "true" : "false",
		    p->single_oscillator ? "true" : "false", p->quarter_cycle);
	mh_json_put_f64(p->x, out);
	mh_buf_puts(out, ",\"y\":");
	mh_json_put_f64(p->y, out);
	mh_buf_puts(out, ",\"z\":");
	mh_json_put_f64(p->z, out);
	mh_buf_puts(out, ",\"antenna_height\":");
	put_opt_f64(out, p->has_antenna_height, p->antenna_height);
	mh_buf_putc(out, '}');
}

void mh_qc_receiver_json(const gc_receiver_info *r, mh_buf *out)
{
	mh_buf_putf(out, "{\"station_id\":%u,\"antenna\":", r->station_id);
	put_str(out, r->antenna.s, r->antenna.len);
	mh_buf_putf(out, ",\"antenna_setup_id\":%u,\"antenna_serial\":", r->antenna_setup_id);
	put_str(out, r->antenna_serial.s, r->antenna_serial.len);
	mh_buf_puts(out, ",\"receiver\":");
	put_str(out, r->receiver.s, r->receiver.len);
	mh_buf_puts(out, ",\"firmware\":");
	put_str(out, r->firmware.s, r->firmware.len);
	mh_buf_puts(out, ",\"receiver_serial\":");
	put_str(out, r->receiver_serial.s, r->receiver_serial.len);
	mh_buf_putc(out, '}');
}

void mh_qc_window_free(mh_qc_window *w)
{
	mh_buf_free(&w->msg_counts);
	mh_buf_free(&w->msg_bytes);
	mh_buf_free(&w->last_by_type);
	mh_buf_free(&w->sats);
	mh_buf_free(&w->bands);
	mh_buf_free(&w->score_detail);
	mh_buf_free(&w->json);
}

/* Ordre des codes de constellation (BTreeMap<String, _>) : C E G I J R S. */
static int code_order(const void *x, const void *y)
{
	const int *a = x, *b = y;
	return strcmp(gc_constellation_code((gc_constellation)*a), gc_constellation_code((gc_constellation)*b));
}

int mh_qc_close_window(mh_qc_analyzer *a, uint32_t window_s, int64_t now_ms, mh_qc_window *w)
{
	memset(w, 0, sizeof *w);
	mh_buf_init(&w->msg_counts, 0);
	mh_buf_init(&w->msg_bytes, 0);
	mh_buf_init(&w->last_by_type, 0);
	mh_buf_init(&w->sats, 0);
	mh_buf_init(&w->bands, 0);
	mh_buf_init(&w->score_detail, 0);
	mh_buf_init(&w->json, 0);
	w->window_s = window_s;
	w->has_1005 = a->has_1005 && now_ms - a->last_1005 <= 60 * 1000;
	w->has_1033 = a->has_1033 && now_ms - a->last_1033 <= 300 * 1000;
	w->has_1230 = a->has_1230 && now_ms - a->last_1230 <= 60 * 1000;
	w->has_eph = a->has_eph && now_ms - a->last_eph <= 300 * 1000;
	if (a->nlat) {
		double s = 0, m = a->latencies[0];
		for (size_t i = 0; i < a->nlat; i++) {
			s += a->latencies[i];
			m = a->latencies[i] > m ? a->latencies[i] : m; /* f64::max */
		}
		w->has_latency = true;
		w->latency_ms_avg = s / (double)a->nlat;
		w->latency_ms_max = m;
	}
	/* sats et bands : clés par code de constellation */
	int order[MH_QC_CONST];
	for (int c = 0; c < MH_QC_CONST; c++)
		order[c] = c;
	qsort(order, MH_QC_CONST, sizeof order[0], code_order);
	uint32_t total = 0;
	size_t max_bands = 0;
	bool first = true;
	mh_buf_putc(&w->sats, '{');
	mh_buf_putc(&w->bands, '{');
	bool bfirst = true;
	for (int k = 0; k < MH_QC_CONST; k++) {
		int c = order[k];
		if (a->sats_seen[c]) {
			unsigned n = (unsigned)stdc_count_ones(a->sats[c]);
			total += n;
			mh_buf_putf(&w->sats, "%s\"%s\":%u", first ? "" : ",", gc_constellation_code((gc_constellation)c), n);
			first = false;
		}
		if (a->bands_seen[c]) {
			mh_buf_putf(&w->bands, "%s\"%s\":[", bfirst ? "" : ",", gc_constellation_code((gc_constellation)c));
			for (size_t i = 0; i < a->nbands[c]; i++)
				mh_buf_putf(&w->bands, "%s\"%s\"", i ? "," : "", a->bands[c][i]);
			mh_buf_putc(&w->bands, ']');
			bfirst = false;
			max_bands = a->nbands[c] > max_bands ? a->nbands[c] : max_bands;
		}
	}
	mh_buf_putc(&w->sats, '}');
	mh_buf_putc(&w->bands, '}');
	w->total_sats = total;
	if (a->has_ref && a->has_position) {
		w->has_pos_dev = true;
		w->pos_dev_m = gc_ecef_distance(a->reference,
						(gc_ecef){a->last_position.x, a->last_position.y, a->last_position.z});
	}
	/* Barème */
	double d_dispo = a->frames > 0 ? 30.0 : 0.0;
	double d_lat = !w->has_latency ? 0.0
		       : w->latency_ms_avg < 1000.0 ? 15.0
		       : w->latency_ms_avg < 2000.0 ? 10.0
		       : w->latency_ms_avg < 5000.0 ? 5.0
						     : 0.0;
	bool glonass_ok = !a->glonass_seen || w->has_1230;
	double d_comp = (w->has_1005 ? 8.0 : 0.0) + (w->has_1033 ? 4.0 : 0.0) + (w->has_eph ? 4.0 : 0.0) +
			(glonass_ok ? 4.0 : 0.0);
	double ratio = (double)total / 24.0;
	double d_sats = 15.0 * (ratio < 1.0 ? ratio : 1.0);
	double d_bandes = max_bands <= 1 ? 0.0 : max_bands == 2 ? 7.0 : 10.0;
	double d_pos = !w->has_pos_dev ? 5.0 : w->pos_dev_m < 0.02 ? 10.0 : w->pos_dev_m < 0.05 ? 5.0 : 0.0;
	/* d.values().sum() : ordre des clés de la BTreeMap */
	double sum = 0.0;
	sum += d_bandes;
	sum += d_comp;
	sum += d_dispo;
	sum += d_lat;
	sum += d_pos;
	sum += d_sats;
	w->score = (uint32_t)round(sum);
	mh_buf_puts(&w->score_detail, "{\"bandes\":");
	mh_json_put_f64(d_bandes, &w->score_detail);
	mh_buf_puts(&w->score_detail, ",\"completude\":");
	mh_json_put_f64(d_comp, &w->score_detail);
	mh_buf_puts(&w->score_detail, ",\"disponibilite\":");
	mh_json_put_f64(d_dispo, &w->score_detail);
	mh_buf_puts(&w->score_detail, ",\"latence\":");
	mh_json_put_f64(d_lat, &w->score_detail);
	mh_buf_puts(&w->score_detail, ",\"position\":");
	mh_json_put_f64(d_pos, &w->score_detail);
	mh_buf_puts(&w->score_detail, ",\"satellites\":");
	mh_json_put_f64(d_sats, &w->score_detail);
	mh_buf_putc(&w->score_detail, '}');
	/* compteurs */
	uint64_t crc_now = a->framer.crc_errors;
	w->bytes = a->bytes;
	w->frames = a->frames;
	w->crc_errors = (uint32_t)(crc_now - a->crc_base);
	w->epochs = (uint32_t)a->nepochs;
	mh_t_fermer(&a->temoin, now_ms, w->bytes, w->crc_errors, w->temoin);
	mh_buf_putc(&w->msg_counts, '{');
	mh_buf_putc(&w->last_by_type, '{');
	mh_buf_putc(&w->msg_bytes, '{');
	bool mf = true, lf = true;
	for (unsigned t = 0; t < MH_QC_TYPES; t++) {
		if (a->msg_counts[t]) {
			mh_buf_putf(&w->msg_counts, "%s\"%u\":%" PRIu32, mf ? "" : ",", t, a->msg_counts[t]);
			mh_buf_putf(&w->msg_bytes, "%s\"%u\":%" PRIu64, mf ? "" : ",", t, a->msg_bytes[t]);
			mf = false;
		}
		if (a->has_last[t]) {
			mh_buf_putf(&w->last_by_type, "%s\"%u\":%" PRId64, lf ? "" : ",", t, a->last_by_type[t]);
			lf = false;
		}
	}
	mh_buf_putc(&w->msg_counts, '}');
	mh_buf_putc(&w->last_by_type, '}');
	mh_buf_putc(&w->msg_bytes, '}');
	w->has_position = a->has_position;
	w->position = a->last_position;
	w->recu_position_ms = a->recu_position_ms;
	a->recu_position_ms = 0;
	w->has_receiver = a->has_receiver;
	w->receiver = a->last_receiver;
	/* serde_json::to_string(&QcWindow) : champs dans l'ordre de la structure */
	mh_buf *j = &w->json;
	mh_buf_puts(j, "{\"mountpoint\":");
	put_str(j, a->mountpoint, strlen(a->mountpoint));
	mh_buf_putf(j, ",\"window_s\":%" PRIu32 ",\"bytes\":%" PRIu64 ",\"frames\":%" PRIu32 ",\"crc_errors\":%" PRIu32
		       ",\"epochs\":%" PRIu32 ",\"latency_ms_avg\":",
		    w->window_s, w->bytes, w->frames, w->crc_errors, w->epochs);
	put_opt_f64(j, w->has_latency, w->latency_ms_avg);
	mh_buf_puts(j, ",\"latency_ms_max\":");
	put_opt_f64(j, w->has_latency, w->latency_ms_max);
	mh_buf_puts(j, ",\"msg_counts\":");
	mh_buf_put(j, w->msg_counts.data, w->msg_counts.len);
	mh_buf_puts(j, ",\"last_by_type\":");
	mh_buf_put(j, w->last_by_type.data, w->last_by_type.len);
	mh_buf_puts(j, ",\"sats\":");
	mh_buf_put(j, w->sats.data, w->sats.len);
	mh_buf_puts(j, ",\"bands\":");
	mh_buf_put(j, w->bands.data, w->bands.len);
	mh_buf_putf(j, ",\"has_1005\":%s,\"has_1033\":%s,\"has_1230\":%s,\"has_eph\":%s,\"position\":",
		    w->has_1005 ? "true" : "false", w->has_1033 ? "true" : "false", w->has_1230 ? "true" : "false",
		    w->has_eph ? "true" : "false");
	if (w->has_position)
		mh_qc_position_json(&w->position, j);
	else
		mh_buf_puts(j, "null");
	mh_buf_puts(j, ",\"pos_dev_m\":");
	put_opt_f64(j, w->has_pos_dev, w->pos_dev_m);
	mh_buf_puts(j, ",\"receiver\":");
	if (w->has_receiver)
		mh_qc_receiver_json(&w->receiver, j);
	else
		mh_buf_puts(j, "null");
	mh_buf_putf(j, ",\"score\":%" PRIu32 ",\"score_detail\":", w->score);
	mh_buf_put(j, w->score_detail.data, w->score_detail.len);
	mh_buf_putc(j, '}');
	/* remise à zéro de la fenêtre (msg_counts pris : std::mem::take) */
	a->crc_base = crc_now;
	a->bytes = 0;
	a->frames = 0;
	memset(a->msg_counts, 0, sizeof a->msg_counts);
	memset(a->msg_bytes, 0, sizeof a->msg_bytes);
	memset(a->sats, 0, sizeof a->sats);
	memset(a->sats_seen, 0, sizeof a->sats_seen);
	memset(a->nbands, 0, sizeof a->nbands);
	memset(a->bands_seen, 0, sizeof a->bands_seen);
	a->nepochs = 0;
	a->nlat = 0;
	bool bad = a->oom || mh_buf_failed(&w->json) || mh_buf_failed(&w->msg_counts) ||
		   mh_buf_failed(&w->last_by_type) || mh_buf_failed(&w->sats) || mh_buf_failed(&w->bands) ||
		   mh_buf_failed(&w->score_detail);
	a->oom = false;
	if (bad) {
		mh_qc_window_free(w);
		return -1;
	}
	return 0;
}

void mh_qc_compare_bench(const mh_bench_input *m, size_t n, mh_buf *out, double *east, double *north, double *up,
			 bool *has_enu)
{
	double sx = 0, sy = 0, sz = 0;
	size_t np = 0;
	for (size_t i = 0; i < n; i++)
		if (m[i].position) {
			sx += m[i].position->x;
			sy += m[i].position->y;
			sz += m[i].position->z;
			np++;
		}
	gc_ecef mean = {0};
	if (np) {
		double k = (double)np;
		mean = (gc_ecef){sx / k, sy / k, sz / k};
	}
	mh_buf_putc(out, '[');
	for (size_t i = 0; i < n; i++) {
		bool enu = np && m[i].position;
		double e = 0, no = 0, u = 0;
		if (enu)
			gc_enu_delta(mean, (gc_ecef){m[i].position->x, m[i].position->y, m[i].position->z}, &e, &no, &u);
		if (east)
			east[i] = e;
		if (north)
			north[i] = no;
		if (up)
			up[i] = u;
		if (has_enu)
			has_enu[i] = enu;
		mh_buf_puts(out, i ? ",{\"mountpoint\":" : "{\"mountpoint\":");
		put_str(out, m[i].mountpoint, strlen(m[i].mountpoint));
		mh_buf_puts(out, ",\"score\":");
		if (m[i].score >= 0)
			mh_buf_putf(out, "%" PRId64, m[i].score);
		else
			mh_buf_puts(out, "null");
		mh_buf_putf(out, ",\"sats\":%" PRIu32 ",\"east_m\":", m[i].sats);
		put_opt_f64(out, enu, e);
		mh_buf_puts(out, ",\"north_m\":");
		put_opt_f64(out, enu, no);
		mh_buf_puts(out, ",\"up_m\":");
		put_opt_f64(out, enu, u);
		mh_buf_puts(out, ",\"antenna_height_m\":");
		put_opt_f64(out, m[i].position && m[i].position->has_antenna_height,
			    m[i].position ? m[i].position->antenna_height : 0);
		mh_buf_puts(out, ",\"receiver\":");
		if (m[i].receiver)
			put_str(out, m[i].receiver, m[i].receiver_len);
		else
			mh_buf_puts(out, "null");
		mh_buf_putc(out, '}');
	}
	mh_buf_putc(out, ']');
}
