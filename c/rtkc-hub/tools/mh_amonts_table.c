/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "castercfg.h"
#include "engine.h"
#include "http.h"
#include "mh_amonts_table.h"
#include "text.h"

#include "mh_common.h"

const char mh_amonts_limite[] = "trop de décisions";

NODISCARD static bool prefixe(mh_slice s, const char *mot)
{
	size_t n = strlen(mot);
	return s.n >= n && mh_slice_ieq((mh_slice){s.p, n}, mot);
}

NODISCARD static bool virtuel(mh_slice nom)
{
	return prefixe(nom, "near") || prefixe(nom, "vbs") || prefixe(nom, "vrs");
}

NODISCARD static bool admissible(mh_slice nom)
{
	return nom.n && nom.n <= NOM_MAX && mh_valid_mountpoint(nom.p, nom.n) &&
	       !mh_slice_eq(nom, ".") && !mh_slice_eq(nom, "..");
}

bool mh_amonts_nom_fixe(const char *nom)
{
	mh_slice s = {nom, strlen(nom)};
	return admissible(s) && !virtuel(s);
}

NODISCARD static bool mention_virtuelle(mh_slice s)
{
	/* Mots ASCII complets de l'identifiant et du générateur. */
	size_t debut = 0;
	for (size_t i = 0; i <= s.n; i++) {
		char c = i == s.n ? '\0' : s.p[i];
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
			continue;
		mh_slice mot = {s.p + debut, i - debut};
		if (mh_slice_ieq(mot, "near") || mh_slice_ieq(mot, "near4") || mh_slice_ieq(mot, "vbs") ||
		    mh_slice_ieq(mot, "vrs") || mh_slice_ieq(mot, "virtual") || mh_slice_ieq(mot, "virtuel") ||
		    mh_slice_ieq(mot, "virtuelle"))
			return true;
		debut = i + 1; /* i borné par LIGNE_MAX */
	}
	return false;
}

NODISCARD static mh_amonts_etat classer(mh_slice ligne, char nom_str[NOM_MAX + 1])
{
	mh_strline s;
	if (!mh_srctab_parse_str_line(ligne.p, ligne.n, &s) || s.nf != 19 || !s.fl[3])
		return STR_INVALIDE;
	mh_slice nom = {s.f[1], s.fl[1]}, nmea = {s.f[11], s.fl[11]}, solution = {s.f[12], s.fl[12]};
	if (!admissible(nom) || (!mh_slice_eq(nmea, "0") && !mh_slice_eq(nmea, "1")) ||
	    (!mh_slice_eq(solution, "0") && !mh_slice_eq(solution, "1")))
		return STR_INVALIDE;
	memcpy(nom_str, nom.p, nom.n);
	nom_str[nom.n] = '\0';
	if (mh_slice_eq(nmea, "1") || mh_slice_eq(solution, "1") || virtuel(nom) ||
	    mention_virtuelle((mh_slice){s.f[2], s.fl[2]}) ||
	    mention_virtuelle((mh_slice){s.f[13], s.fl[13]}))
		return STR_VIRTUEL;
	return STR_BASE;
}

NODISCARD static bool texte_valide(mh_slice ligne)
{
	if (!mh_utf8_valid(ligne.p, ligne.n))
		return false;
	for (size_t i = 0; i < ligne.n;) {
		uint32_t cp;
		size_t k = mh_utf8_dec((const unsigned char *)ligne.p + i, ligne.n - i, &cp);
		if (cp < 32 || (cp >= 127 && cp <= 159) || ckd_add(&i, i, k))
			return false;
	}
	return true;
}

const char *mh_amonts_table(const char *buf, size_t n, mh_amonts_profil profil, size_t capacite,
			    mh_amonts_ajout *ajouter, void *arg, size_t *numero)
{
	*numero = 0;
	if (n > FICHIER_MAX)
		return "table trop grande";
	bool fin = false;
	size_t entrees = 0;
	for (size_t pos = 0; pos < n;) {
		const char *lf = memchr(buf + pos, '\n', n - pos);
		size_t bout = lf ? (size_t)(lf - buf) : n;
		mh_slice ligne = {buf + pos, bout - pos};
		if (ckd_add(&pos, bout, lf ? 1u : 0u) || ckd_add(numero, *numero, 1u))
			return "taille excessive";
		if (lf && ligne.n && ligne.p[ligne.n - 1] == '\r')
			ligne.n--;
		if (!ligne.n)
			continue;
		if (fin || ligne.n > LIGNE_MAX || !texte_valide(ligne))
			return "ligne interdite ou trop longue";
		if (mh_slice_eq(ligne, "ENDSOURCETABLE")) {
			fin = true;
			continue;
		}
		if (ligne.p[0] == '#' || (ligne.n >= 4 &&
		    (!memcmp(ligne.p, "CAS;", 4) || !memcmp(ligne.p, "NET;", 4))))
			continue;
		if (ligne.n < 4 || memcmp(ligne.p, "STR;", 4))
			return "type de ligne inconnu";
		if (entrees == capacite || entrees == DECISIONS_MAX)
			return mh_amonts_limite;
		entrees++;
		char nom[NOM_MAX + 1] = {0};
		mh_amonts_etat etat = classer(ligne, nom);
		if (etat == STR_INVALIDE && profil != TABLE_PARTENAIRE)
			return profil == TABLE_LOCALE ? "entrée locale invalide" : "entrée incompatible avec la comparaison";
		if (ajouter)
			ajouter(arg, *numero, etat, nom);
	}
	if (!fin && (profil != TABLE_LOCALE || !entrees))
		return "table incomplète";
	return nullptr;
}
