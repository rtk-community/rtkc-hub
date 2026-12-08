/*
 * Cible libFuzzer : fichier de réglages du contrôle de bascule (bascule.c, propre au hub C), écrit
 * par le back-office ou à la main, et nom d'un relevé lu dans un dossier.
 * Propriétés : jamais de plantage ; un fichier accepté donne des valeurs dans les bornes (dont la
 * conservation de 182 jours au plus), son texte réécrit tient dans 4096 octets et se relit à
 * l'identique ; une date de relevé lue reste dans les années 0000 à 9999.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bascule.h"
#include "buf.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	mh_bascule r, d;
	char err[128];
	mh_basc_defauts(&d);
	if (mh_basc_analyser((const char *)data, size, &r, err, sizeof err) == 0) {
		if (mh_basc_valider(&r) != nullptr)
			abort();
		if (r.conservation_jours < 1 || r.conservation_jours > MH_BASC_CONSERVATION_MAX)
			abort();
		mh_buf b;
		mh_buf_init(&b, MH_BASC_FICHIER_MAX);
		mh_bascule relu;
		if (mh_basc_texte(&r, &b) != 0 || mh_basc_analyser(b.data, b.len, &relu, err, sizeof err) != 0)
			abort();
		if (memcmp(&relu, &r, sizeof r) != 0)
			abort();
		mh_buf_free(&b);
	}
	/* Nom de relevé : l'entrée, bornée et terminée par un zéro. */
	char nom[MH_BASC_RELEVE_NOM_MAX + 8];
	size_t n = size < sizeof nom - 1 ? size : sizeof nom - 1;
	memcpy(nom, data, n);
	nom[n] = '\0';
	int64_t t;
	/* Années 0000 à 9999, comme le script : un relevé daté d'avant 1970 a une date négative (il
	 * est alors périmé pour le hub comme pour le script). */
	if (mh_basc_date_releve(nom, &t) && (t < -(int64_t)62200000000 || t > (int64_t)253402300799 + 86400 * 31))
		abort();
	return 0;
}
