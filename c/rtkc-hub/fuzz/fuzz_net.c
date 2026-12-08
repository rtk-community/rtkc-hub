/*
 * Cible libFuzzer : réponses du caster lues par le hub (mapi.c) et entrées des tâches de fond
 * (poller.c). Le premier octet choisit le lecteur : /net (Mapi::net, champs typés comme serde),
 * /sourcetables, /rtcm, date RFC 3339 de chrono, horodatage de PostgreSQL, ligne STR.
 * Suivi des rovers (rovers.c) : chaque session lue passe par le logiciel (User-Agent), l'heure
 * UTC de la GGA et une piste ; le dernier lecteur fait d'octets bruts une suite de GGA (réels
 * quelconques : NaN, infinis, dates qui reculent) poussée dans une piste, classée et signalée.
 * Propriétés : jamais de plantage ; en cas de succès, sessions triées par id avec un type,
 * entrées de sourcetable nommées, dates dans les bornes de l'an 0 à 9999, fenêtres bornées.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "mapi.h"
#include "poller.h"
#include "rovers.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size == 0)
		return 0;
	const char *s = (const char *)data + 1;
	size_t n = size - 1;
	switch (data[0] % 7) {
	case 0: {
		mh_cnet net;
		if (mh_cnet_parse(s, n, &net) != 0)
			return 0;
		mh_rv_track t;
		mh_rv_track_init(&t, 0);
		for (size_t i = 0; i < net.n; i++) {
			const mh_cnet_session *x = &net.v[i];
			if (!x->kind.p)
				abort();
			if (i && net.v[i - 1].id > x->id)
				abort();
			mh_buf lab;
			mh_buf_init(&lab, 0);
			mh_rv_class h;
			mh_rv_software(x->user_agent.p, x->user_agent.n, &lab, &h);
			mh_buf_free(&lab);
			mh_rv_sample smp = {.t_ms = x->id, .lat = x->lat, .lon = x->lon, .quality = x->quality,
					    .has_alt = x->has_alt, .alt = x->alt};
			if (x->gga_utc.p)
				smp.has_utc = mh_rv_parse_utc(x->gga_utc.p, x->gga_utc.n, &smp.utc_s);
			double v;
			mh_rv_counts(&t, x->id, x->gga_count, x->gga_bad_count);
			mh_rv_push(&t, &smp, &v);
		}
		mh_rv_class c;
		double conf;
		if (mh_rv_classify(&t, 0, MH_RV_INCONNU, &c, &conf) != 0)
			abort();
		mh_rv_track_free(&t);
		mh_cnet_free(&net);
		break;
	}
	case 6: {
		/* suite de GGA : 8 octets de date, 8 de latitude, 8 de longitude, 1 de qualité, 8 d'altitude */
		mh_rv_track t;
		mh_rv_track_init(&t, 0);
		size_t k = 0;
		for (; k + 33 <= n; k += 33) {
			mh_rv_sample smp = {0};
			int64_t d;
			memcpy(&d, s + k, 8);
			smp.t_ms = d % 100000000;
			memcpy(&smp.lat, s + k + 8, 8);
			memcpy(&smp.lon, s + k + 16, 8);
			smp.quality = (unsigned char)s[k + 24] % 8;
			memcpy(&smp.alt, s + k + 25, 8);
			smp.has_alt = smp.quality & 1;
			smp.has_utc = true;
			smp.utc_s = (double)(smp.quality % 3);
			double v;
			mh_rv_counts(&t, smp.t_ms, (int64_t)k, (int64_t)(k / 2));
			mh_rv_push(&t, &smp, &v);
			mh_rv_class c;
			double conf;
			if (mh_rv_classify(&t, smp.t_ms, (mh_rv_class)(smp.quality % MH_RV_NCLASS), &c, &conf) != 0)
				abort();
			if (t.sn > MH_RV_MAX || t.cn > MH_RV_MAX || t.jn > MH_RV_MAX)
				abort();
		}
		mh_rv_ctx ctx = {.now_ms = 1000000, .source_virtual = true, .has_distance = true, .distance_km = 1e300,
				 .max_distance_km = 50.0};
		mh_rv_flag fl[6];
		size_t nf;
		if (mh_rv_session_flags(&t, &ctx, fl, &nf) == 0)
			mh_rv_flags_free(fl, nf);
		bool tie;
		(void)mh_rv_dominant(&t, &tie);
		mh_rv_track_free(&t);
		break;
	}
	case 1: {
		mh_sourcetables st;
		if (mh_sourcetables_parse(s, n, &st) != 0)
			return 0;
		for (size_t i = 0; i < st.n; i++)
			if (!st.v[i].name.p || !st.v[i].host.p || !st.v[i].str.p)
				abort();
		mh_sourcetables_free(&st);
		break;
	}
	case 2: {
		mh_rtcm rt;
		if (mh_rtcm_parse(s, n, &rt) == 0)
			mh_rtcm_free(&rt);
		break;
	}
	case 3: {
		mh_instant t;
		/* bornes : 0000-01-01 − 1 jour .. 9999-12-31 + 1 jour ; microsecondes sans débordement */
		if (mh_rfc3339(s, n, &t) == 0) {
			if (t.s < -62167305600LL || t.s > 253402387200LL || t.ns < 0 || t.ns >= 2000000000)
				abort();
			if (mh_instant_us(t) / 1000000 < t.s - 2 || mh_instant_us(t) / 1000000 > t.s + 2)
				abort();
		}
		break;
	}
	case 4: {
		char *z = malloc(n + 1);
		if (!z)
			return 0;
		memcpy(z, s, n);
		z[n] = '\0';
		int64_t us;
		if (mh_pg_ts_us(z, &us) == 0 && (us < -62167305600LL * 1000000LL || us > 253402387200LL * 1000000LL))
			abort();
		free(z);
		break;
	}
	default: {
		mh_buf a, b, c;
		mh_buf_init(&a, 0);
		mh_buf_init(&b, 0);
		mh_buf_init(&c, 0);
		mh_str_fields(s, n, &a, &b, &c);
		if (a.len > n || b.len > n || c.len > n)
			abort();
		mh_buf_free(&a);
		mh_buf_free(&b);
		mh_buf_free(&c);
	}
	}
	return 0;
}
