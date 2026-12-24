/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <crypt.h>
#define MH_ESSAI_SOURCES
#include "../src/castercfg.c"

static void rendu(unsigned n, const char *compte, const char *mot, unsigned attendus, bool valider)
{
	table_source t = reserver_sources(n);
	calculs_sources = 0;
	for (unsigned i = 0; i < n; i++) {
		char nom[32];
		snprintf(nom, sizeof nom, "TEST%u", i);
		const char *user = i ? "relais" : compte;
		const char *pw = i ? "exemple" : mot;
		mh_buf b;
		mh_buf_init(&b, 0);
		source_ligne(&t, true, nom, user, pw, &b);
		assert(!mh_buf_failed(&b) && b.len == 106);
		if (!i || i == n - 1) {
			mh_buf ref;
			mh_buf_init(&ref, 0);
			mh_auth_secret(true, nom, user, pw, &ref);
			assert(!strcmp(b.data, ref.data));
			struct crypt_data cd = {0};
			assert(!strcmp(crypt_r(pw, b.data, &cd), b.data));
			mh_buf_free(&ref);
		}
		mh_buf_free(&b);
	}
	assert(t.n == n && calculs_sources == attendus);
	if (valider)
		remplacer_sources(&precedente, &t);
	vider_sources(&t);
}

int main(void)
{
	rendu(200, "a", "exemple", 200, true);
	rendu(200, "a", "exemple", 0, true);
	rendu(201, "a", "exemple", 1, true);
	rendu(201, "a", "autre", 1, true);
	rendu(201, "a", "exemple", 1, true);
	rendu(201, "b", "exemple", 1, true);
	rendu(200, "b", "exemple", 0, true);
	rendu(201, "b", "exemple", 1, false);
	assert(precedente.n == 200);
	/* Un échec ne conserve aucune nouvelle entrée. */
	for (int i = 0; i < 1000; i++) {
		char val[24];
		snprintf(val, sizeof val, "essai%d", i);
		table_source t = reserver_sources(1);
		mh_buf b;
		mh_buf_init(&b, 0);
		source_ligne(&t, true, "TEST0", "b", val, &b);
		assert(t.n == 1 && precedente.n == 200);
		vider_sources(&t);
		mh_buf_free(&b);
	}
	rendu(200, "b", "exemple", 0, true);
	table_source t = reserver_sources(2);
	mh_buf b;
	mh_buf_init(&b, 0);
	source_ligne(&t, false, "TEST0", "b", "x:y", &b);
	source_ligne(&t, true, "TEST0", "b", "$6$deja", &b);
	assert(!strcmp(b.data, "x y$6$deja") && t.n == 0);
	mh_buf_free(&b);
	mh_buf_init(&b, 0);
	source_ligne(&t, true, "TEST0", "b", "x:y", &b);
	remplacer_sources(&avance, &t);
	mh_buf_free(&b);
	rendu(1, "b", "x y", 0, true);
	vider_sources(&avance);
	vider_sources(&precedente);
	mh_config ici = {0}, autre = {0};
	couvert_cfg = &ici;
	couvert = 8;
	assert(partage_possible(&ici, 8, false));
	assert(!partage_possible(&ici, 9, false));
	assert(!partage_possible(&autre, 7, false));
	assert(!partage_possible(&ici, 7, true));
	couvert_cfg = nullptr;
	assert(!partage_possible(&ici, 7, false));
	puts("Sources : réutilisation, ordre, changements, échecs et compatibilité vérifiés");
	return 0;
}
