// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Fichiers de l'ancien caster lus avec ses règles (d'après les contrats), conversion de la
// blocklist, comparaisons : voir ancien.h.

#define _POSIX_C_SOURCE 200809L

#include "reprise/ancien.h"

#include <arpa/inet.h>
#include <inttypes.h>
#include <limits.h>
#include <openssl/crypto.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "commun/fichier.h"
#include "net/adresse.h"

// Agrandit un tableau (`*tab`, `*nb` éléments de `taille` octets, capacité `*cap`) pour un
// élément de plus. Faux si la mémoire manque.
[[nodiscard]] static bool agrandir(void **tab, size_t nb, size_t *cap, size_t taille)
{
	if (nb < *cap) {
		return true;
	}
	size_t c;
	size_t octets;
	if (ckd_mul(&c, *cap == 0 ? (size_t)16 : *cap, (size_t)2) || ckd_mul(&octets, c, taille)) {
		return false;
	}
	void *nv = realloc(*tab, octets);
	if (nv == nullptr) {
		return false;
	}
	*tab = nv;
	*cap = c;
	return true;
}

[[nodiscard]] static char *copier(const char *d, size_t n)
{
	char *s = malloc(n + 1);
	if (s != nullptr) {
		memcpy(s, d, n);
		s[n] = '\0';
	}
	return s;
}

// --- source.auth, host.auth -------------------------------------------------------------------

// Détail d'une entrée dont le fichier entier est refusé par le nouveau caster.
#define FICHIER_REFUSE                                                                                     \
	"fichier entier refusé par le nouveau caster (lignes en cause nommées à part) : inutilisable tant "  \
	"qu'il n'est pas corrigé"

static const struct ancien_compte *trier_base; // pour qsort (un seul fil)

[[nodiscard]] static int comparer_rangs_comptes(const void *x, const void *y)
{
	const struct ancien_compte *a = &trier_base[*(const size_t *)x];
	const struct ancien_compte *b = &trier_base[*(const size_t *)y];
	int c = strcmp(a->cle, b->cle);
	if (c != 0) {
		return c;
	}
	return a->ligne < b->ligne ? -1 : (a->ligne > b->ligne ? 1 : 0);
}

[[nodiscard]] bool ancien_auth_lire(const char *texte, size_t n, struct anciens_comptes *a)
{
	*a = (struct anciens_comptes){};
	size_t cap = 0;
	size_t cap_ref = 0;
	struct lignes l;
	const char *d;
	size_t m;
	lignes_debut(&l, texte, n);
	while (lignes_suivante(&l, &d, &m)) {
		if (m == 0 || d[0] == '#') {
			continue;
		}
		const char *p1 = memchr(d, ':', m);
		const char *p2 = p1 != nullptr ? memchr(p1 + 1, ':', (size_t)(d + m - p1 - 1)) : nullptr;
		const char *p3 = p2 != nullptr ? memchr(p2 + 1, ':', (size_t)(d + m - p2 - 1)) : nullptr;
		if (p2 == nullptr || p3 != nullptr) {
			if (!agrandir((void **)&a->lignes_refusees, a->nb_refusees, &cap_ref, sizeof *a->lignes_refusees)) {
				anciens_comptes_liberer(a);
				return false;
			}
			a->lignes_refusees[a->nb_refusees++] = l.numero;
			continue;
		}
		if (!agrandir((void **)&a->c, a->nb, &cap, sizeof *a->c)) {
			anciens_comptes_liberer(a);
			return false;
		}
		struct ancien_compte c = {
			.cle = copier(d, (size_t)(p1 - d)),
			.utilisateur = copier(p1 + 1, (size_t)(p2 - p1 - 1)),
			.mdp = copier(p2 + 1, (size_t)(d + m - p2 - 1)),
			.longueur_mdp = (size_t)(d + m - p2 - 1),
			.ligne = l.numero,
			.ligne_gagnante = l.numero,
		};
		a->c[a->nb++] = c; // libéré même incomplet
		if (c.cle == nullptr || c.utilisateur == nullptr || c.mdp == nullptr) {
			anciens_comptes_liberer(a);
			return false;
		}
	}
	// Doublons : la première ligne d'une clé décide (auth.md § 1).
	if (a->nb > 1) {
		size_t *rang = malloc(a->nb * sizeof *rang);
		if (rang == nullptr) {
			anciens_comptes_liberer(a);
			return false;
		}
		for (size_t k = 0; k < a->nb; k++) {
			rang[k] = k;
		}
		trier_base = a->c;
		qsort(rang, a->nb, sizeof *rang, comparer_rangs_comptes);
		for (size_t k = 1; k < a->nb; k++) {
			struct ancien_compte *p = &a->c[rang[k - 1]];
			struct ancien_compte *c = &a->c[rang[k]];
			if (strcmp(p->cle, c->cle) == 0) {
				c->ligne_gagnante = p->ligne_gagnante;
			}
		}
		free(rang);
	}
	return true;
}

void anciens_comptes_liberer(struct anciens_comptes *a)
{
	for (size_t k = 0; k < a->nb; k++) {
		free(a->c[k].cle);
		free(a->c[k].utilisateur);
		if (a->c[k].mdp != nullptr) {
			OPENSSL_cleanse(a->c[k].mdp, a->c[k].longueur_mdp);
		}
		free(a->c[k].mdp);
	}
	free(a->c);
	free(a->lignes_refusees);
	*a = (struct anciens_comptes){};
}

// --- blocklist ----------------------------------------------------------------------------------

[[nodiscard]] static bool est_blanc(char c)
{
	return c == ' ' || c == '\t';
}

// Octets d'hôte nuls après `longueur` bits.
[[nodiscard]] static bool aligne(const unsigned char *a, unsigned int octets, unsigned int longueur)
{
	for (unsigned int bit = longueur; bit < octets * 8; bit++) {
		if ((a[bit / 8] >> (7 - bit % 8)) & 1) {
			return false;
		}
	}
	return true;
}

// Une ligne utile de blocklist (deux champs), lue comme l'ancien (auth.md § 4.1).
static void lire_regle(const char *a, size_t na, const char *q, size_t nq, struct ancienne_regle *r)
{
	char adresse[INET6_ADDRSTRLEN + 8];
	r->effet = REGLE_APPLIQUEE;
	if (na >= sizeof adresse) {
		r->effet = REGLE_SANS_EFFET;
		r->raison = "adresse illisible";
		return;
	}
	memcpy(adresse, a, na);
	adresse[na] = '\0';
	char *barre = strchr(adresse, '/');
	if (barre != nullptr) {
		*barre = '\0';
	}
	unsigned int bits;
	if (inet_pton(AF_INET, adresse, r->adresse) == 1) {
		r->famille = AF_INET;
		bits = 32;
	} else if (inet_pton(AF_INET6, adresse, r->adresse) == 1) {
		r->famille = AF_INET6;
		bits = 128;
	} else {
		r->effet = REGLE_SANS_EFFET;
		r->raison = "adresse illisible";
		return;
	}
	r->longueur = bits;
	if (barre != nullptr) {
		const char *p = barre + 1;
		unsigned int l = 0;
		size_t chiffres = 0;
		while (*p >= '0' && *p <= '9' && chiffres < 4) {
			l = l * 10 + (unsigned int)(*p - '0');
			p++;
			chiffres++;
		}
		if (chiffres == 0 || *p != '\0' || l > bits) {
			r->effet = REGLE_SANS_EFFET;
			r->raison = "longueur de préfixe trop grande ou illisible";
			return;
		}
		r->longueur = l;
	}
	if (!aligne(r->adresse, bits / 8, r->longueur)) {
		r->effet = REGLE_SANS_EFFET;
		r->raison = "bits d'hôte non nuls après le préfixe";
		return;
	}
	// « ::ffff:a.b.c.d » (préfixe de 96 au moins) : la règle IPv4, comme la lit le nouveau
	// caster (auth.md § 4) ; comparée ainsi.
	if (r->famille == AF_INET6 && r->longueur >= 96 && adresse_ipv4_en_ipv6(r->adresse)) {
		unsigned char v4[4];
		memcpy(v4, r->adresse + 12, 4);
		memset(r->adresse, 0, sizeof r->adresse);
		memcpy(r->adresse, v4, 4);
		r->famille = AF_INET;
		r->longueur -= 96;
		r->ecrite_ffff = true;
	}
	// Quota : signe puis chiffres ; sans chiffre, la ligne est sans effet ; un reste (« 1x »)
	// est ignoré ; hors de -1 à 2^31-1 : « sans limite » (p8, p8b).
	size_t i = 0;
	bool negatif = false;
	if (i < nq && (q[i] == '-' || q[i] == '+')) {
		negatif = q[i] == '-';
		i++;
	}
	size_t debut = i;
	int64_t v = 0;
	bool deborde = false;
	while (i < nq && q[i] >= '0' && q[i] <= '9') {
		if (!deborde && (ckd_mul(&v, v, (int64_t)10) || ckd_add(&v, v, (int64_t)(q[i] - '0')))) {
			deborde = true;
		}
		i++;
	}
	if (i == debut) {
		r->effet = REGLE_SANS_EFFET;
		r->raison = "quota illisible";
		return;
	}
	if (negatif) {
		v = -v;
	}
	if (deborde || v < -1 || v > INT32_MAX) {
		r->quota = BLOCKLIST_SANS_LIMITE;
		r->effet = REGLE_QUOTA_RELU;
		r->raison = "quota hors de -1 à 2147483647, lu « sans limite » par l'ancien caster";
		return;
	}
	r->quota = (int32_t)v;
	if (i < nq) {
		r->effet = REGLE_QUOTA_RELU;
		r->raison = "quota suivi d'autres caractères, ignorés par l'ancien caster";
	}
}

static const struct ancienne_regle *trier_regles;

[[nodiscard]] static int comparer_cles_regles(const struct ancienne_regle *a, const struct ancienne_regle *b)
{
	if (a->famille != b->famille) {
		return a->famille < b->famille ? -1 : 1;
	}
	if (a->longueur != b->longueur) {
		return a->longueur < b->longueur ? -1 : 1;
	}
	return memcmp(a->adresse, b->adresse, sizeof a->adresse);
}

[[nodiscard]] static int comparer_rangs_regles(const void *x, const void *y)
{
	const struct ancienne_regle *a = &trier_regles[*(const size_t *)x];
	const struct ancienne_regle *b = &trier_regles[*(const size_t *)y];
	int c = comparer_cles_regles(a, b);
	if (c != 0) {
		return c;
	}
	return a->ligne < b->ligne ? -1 : (a->ligne > b->ligne ? 1 : 0);
}

[[nodiscard]] bool ancienne_blocklist_lire(const char *texte, size_t n, struct ancienne_blocklist *b)
{
	*b = (struct ancienne_blocklist){};
	size_t cap = 0;
	struct lignes l;
	const char *d;
	size_t m;
	lignes_debut(&l, texte, n);
	while (lignes_suivante(&l, &d, &m)) {
		if (m == 0 || d[0] == '#') {
			continue;
		}
		const char *champ[2] = {};
		size_t longueur[2] = {};
		size_t nb = 0;
		size_t i = 0;
		for (;;) {
			while (i < m && est_blanc(d[i])) {
				i++;
			}
			if (i >= m) {
				break;
			}
			size_t j = i;
			while (j < m && !est_blanc(d[j])) {
				j++;
			}
			if (nb < 2) {
				champ[nb] = d + i;
				longueur[nb] = j - i;
			}
			nb++;
			i = j;
		}
		if (nb == 0) {
			continue;
		}
		if (nb != 2) {
			if (b->ligne_refusee == 0) {
				b->ligne_refusee = l.numero;
			}
			continue;
		}
		if (!agrandir((void **)&b->r, b->nb, &cap, sizeof *b->r)) {
			ancienne_blocklist_liberer(b);
			return false;
		}
		struct ancienne_regle r = { .ligne = l.numero };
		lire_regle(champ[0], longueur[0], champ[1], longueur[1], &r);
		b->r[b->nb++] = r;
	}
	// Même préfixe plus loin : la dernière ligne l'emporte (auth.md § 4).
	size_t nb_utiles = 0;
	size_t *rang = b->nb > 0 ? malloc(b->nb * sizeof *rang) : nullptr;
	if (b->nb > 0 && rang == nullptr) {
		ancienne_blocklist_liberer(b);
		return false;
	}
	for (size_t k = 0; k < b->nb; k++) {
		if (b->r[k].effet != REGLE_SANS_EFFET) {
			rang[nb_utiles++] = k;
		}
	}
	trier_regles = b->r;
	if (nb_utiles > 1) {
		qsort(rang, nb_utiles, sizeof *rang, comparer_rangs_regles);
	}
	for (size_t k = 0; k + 1 < nb_utiles; k++) {
		if (comparer_cles_regles(&b->r[rang[k]], &b->r[rang[k + 1]]) == 0) {
			b->r[rang[k]].ecrasee = true;
			b->r[rang[k]].ecrasee_par = b->r[rang[k + 1]].ligne;
			b->r[rang[k]].ecrasee_sens_change = b->r[rang[k]].ecrite_ffff != b->r[rang[k + 1]].ecrite_ffff;
		}
	}
	free(rang);
	return true;
}

void ancienne_blocklist_liberer(struct ancienne_blocklist *b)
{
	free(b->r);
	*b = (struct ancienne_blocklist){};
}

// Tampon qui grandit.
struct tampon_texte {
	char *d;
	size_t n;
	size_t cap;
	bool echec;
};

static void ajouter(struct tampon_texte *t, const char *d, size_t n)
{
	if (t->echec) {
		return;
	}
	size_t besoin;
	if (ckd_add(&besoin, t->n, n) || ckd_add(&besoin, besoin, (size_t)1)) {
		t->echec = true;
		return;
	}
	if (t->d == nullptr || besoin > t->cap) {
		size_t c = t->cap == 0 ? 4096 : t->cap;
		while (c < besoin) {
			if (ckd_mul(&c, c, (size_t)2)) {
				t->echec = true;
				return;
			}
		}
		char *nv = realloc(t->d, c);
		if (nv == nullptr) {
			t->echec = true;
			return;
		}
		t->d = nv;
		t->cap = c;
	}
	memcpy(t->d + t->n, d, n);
	t->n += n;
	t->d[t->n] = '\0';
}

static void ajouter_texte(struct tampon_texte *t, const char *s)
{
	ajouter(t, s, strlen(s));
}

[[nodiscard]] char *ancienne_blocklist_convertir(const char *texte, size_t n, const struct ancienne_blocklist *b,
						 size_t *taille)
{
	struct tampon_texte t = {};
	ajouter(&t, "", 0); // texte vide : tampon alloué quand même
	const char *p = texte;
	const char *fin = texte + n;
	unsigned long numero = 0;
	size_t k = 0;
	while (p < fin) {
		const char *nl = memchr(p, '\n', (size_t)(fin - p));
		const char *fin_ligne = nl != nullptr ? nl : fin;
		const char *suite = nl != nullptr ? nl + 1 : fin;
		const char *contenu_fin = fin_ligne;
		if (contenu_fin > p && contenu_fin[-1] == '\r' && nl != nullptr) {
			contenu_fin--;
		}
		const char *terme = nl != nullptr ? (contenu_fin < fin_ligne ? "\r\n" : "\n") : "";
		const char *terme_insere = nl != nullptr ? terme : "\n";
		numero++;
		while (k < b->nb && b->r[k].ligne < numero) {
			k++;
		}
		const struct ancienne_regle *r = k < b->nb && b->r[k].ligne == numero ? &b->r[k] : nullptr;
		if (r != nullptr && r->effet == REGLE_SANS_EFFET) {
			ajouter_texte(&t, "# reprise : règle sans effet dans l'ancien caster (");
			ajouter_texte(&t, r->raison);
			ajouter_texte(&t, "), mise en commentaire pour garder le même comportement");
			ajouter_texte(&t, terme_insere);
			ajouter_texte(&t, "#");
			ajouter(&t, p, (size_t)(suite - p));
		} else if (r != nullptr && r->effet == REGLE_QUOTA_RELU) {
			ajouter_texte(&t, "# reprise : ");
			ajouter_texte(&t, r->raison);
			ajouter_texte(&t, " ; ligne d'origine :");
			ajouter_texte(&t, terme_insere);
			ajouter_texte(&t, "#");
			ajouter(&t, p, (size_t)(contenu_fin - p));
			ajouter_texte(&t, terme_insere);
			// Même adresse écrite telle quelle, puis le quota tel que l'ancien le lisait.
			size_t i = 0;
			size_t m = (size_t)(contenu_fin - p);
			while (i < m && est_blanc(p[i])) {
				i++;
			}
			size_t j = i;
			while (j < m && !est_blanc(p[j])) {
				j++;
			}
			ajouter(&t, p, j);
			char q[32];
			snprintf(q, sizeof q, "\t%" PRId32, r->quota);
			ajouter_texte(&t, q);
			ajouter_texte(&t, terme);
		} else {
			ajouter(&t, p, (size_t)(suite - p));
		}
		p = suite;
	}
	if (t.echec) {
		free(t.d);
		return nullptr;
	}
	*taille = t.n;
	return t.d;
}

// --- sourcetable.dat ----------------------------------------------------------------------------

static const struct ancienne_ligne *trier_str;

[[nodiscard]] static int comparer_rangs_str(const void *x, const void *y)
{
	const struct ancienne_ligne *a = &trier_str[*(const size_t *)x];
	const struct ancienne_ligne *b = &trier_str[*(const size_t *)y];
	int c = strcmp(a->mountpoint, b->mountpoint);
	if (c != 0) {
		return c;
	}
	return a->ligne < b->ligne ? -1 : (a->ligne > b->ligne ? 1 : 0);
}

static void refuser_table(struct ancienne_table *t, unsigned long ligne, const char *raison)
{
	if (t->ligne_refusee == 0) {
		t->ligne_refusee = ligne;
		t->raison = raison;
	}
}

[[nodiscard]] bool ancienne_table_lire(const char *texte, size_t n, struct ancienne_table *t)
{
	*t = (struct ancienne_table){};
	size_t cap_e = 0;
	size_t cap_s = 0;
	struct lignes l;
	const char *d;
	size_t m;
	lignes_debut(&l, texte, n);
	while (lignes_suivante(&l, &d, &m)) {
		if (m == 0 || d[0] == '#') {
			continue;
		}
		if (memchr(d, '\0', m) != nullptr) {
			refuser_table(t, l.numero, "octet nul");
			continue;
		}
		struct ancienne_ligne e = { .d = d, .n = m, .ligne = l.numero };
		if (m >= 4 && memcmp(d, "STR;", 4) == 0) {
			size_t champs = 1;
			const char *p2 = d + 4;
			const char *f2 = memchr(p2, ';', m - 4);
			for (size_t i = 0; i < m; i++) {
				champs += d[i] == ';';
			}
			if (champs != SOURCETABLE_CHAMPS_STR || f2 == nullptr) {
				refuser_table(t, l.numero, "ligne STR qui n'a pas 19 champs");
				continue;
			}
			e.mountpoint = copier(p2, (size_t)(f2 - p2));
			if (e.mountpoint == nullptr || !agrandir((void **)&t->str, t->nb_str, &cap_s, sizeof *t->str)) {
				free(e.mountpoint);
				ancienne_table_liberer(t);
				return false;
			}
			t->str[t->nb_str++] = e;
		} else {
			if (!agrandir((void **)&t->entete, t->nb_entete, &cap_e, sizeof *t->entete)) {
				ancienne_table_liberer(t);
				return false;
			}
			t->entete[t->nb_entete++] = e;
		}
	}
	if (t->nb_str > 1) {
		size_t *rang = malloc(t->nb_str * sizeof *rang);
		if (rang == nullptr) {
			ancienne_table_liberer(t);
			return false;
		}
		for (size_t k = 0; k < t->nb_str; k++) {
			rang[k] = k;
		}
		trier_str = t->str;
		qsort(rang, t->nb_str, sizeof *rang, comparer_rangs_str);
		for (size_t k = 1; k < t->nb_str; k++) {
			if (strcmp(t->str[rang[k - 1]].mountpoint, t->str[rang[k]].mountpoint) == 0) {
				refuser_table(t, t->str[rang[k]].ligne, "point de montage en double");
			}
		}
		free(rang);
	}
	return true;
}

void ancienne_table_liberer(struct ancienne_table *t)
{
	for (size_t k = 0; k < t->nb_str; k++) {
		free(t->str[k].mountpoint);
	}
	free(t->str);
	free(t->entete);
	*t = (struct ancienne_table){};
}

// --- comparaisons ---------------------------------------------------------------------------------

[[nodiscard]] static bool memes_octets(const char *a, size_t na, const char *b, size_t nb)
{
	return na == nb && (na == 0 || CRYPTO_memcmp(a, b, na) == 0);
}

[[nodiscard]] static int comparer_cles_texte(const void *x, const void *y)
{
	const struct ancien_compte *a = *(const struct ancien_compte *const *)x;
	const struct ancien_compte *b = *(const struct ancien_compte *const *)y;
	return strcmp(a->cle, b->cle);
}

void comparer_comptes(const struct anciens_comptes *a, const struct table_auth *nouveau, const char *rubrique,
		      struct reprise_rapport *r)
{
	for (size_t k = 0; k < a->nb_refusees; k++) {
		char objet[48];
		snprintf(objet, sizeof objet, "ligne %lu", a->lignes_refusees[k]);
		rapport_ajouter(r, REPRISE_REFUSE, rubrique, objet,
				"pas exactement trois champs « CLÉ:utilisateur:mot_de_passe » : l'ancien caster refuse "
				"aussi tout ce fichier (il ne démarrerait pas avec)");
	}
	// Premières entrées de chaque clé, triées, pour retrouver les comptes en plus du nouveau.
	const struct ancien_compte **premiers = a->nb > 0 ? malloc(a->nb * sizeof *premiers) : nullptr;
	size_t nb_premiers = 0;
	if (a->nb > 0 && premiers == nullptr) {
		r->memoire_epuisee = true;
		return;
	}
	for (size_t k = 0; k < a->nb; k++) {
		const struct ancien_compte *c = &a->c[k];
		if (c->ligne_gagnante != c->ligne) {
			rapport_ajouter(r, REPRISE_REMARQUE, rubrique, c->cle,
					"doublon ligne %lu : sans effet, la ligne %lu l'emporte (comme dans l'ancien caster)",
					c->ligne, c->ligne_gagnante);
			continue;
		}
		premiers[nb_premiers++] = c;
		char *u = reprise_echapper(c->utilisateur, strlen(c->utilisateur));
		if (u == nullptr) {
			r->memoire_epuisee = true;
			continue;
		}
		const struct auth_entree *e = nouveau != nullptr ? auth_chercher(nouveau, c->cle) : nullptr;
		if (nouveau == nullptr) {
			rapport_ajouter(r, REPRISE_REFUSE, rubrique, c->cle, "ligne %lu, utilisateur « %s » : %s", c->ligne, u,
					FICHIER_REFUSE);
		} else if (e == nullptr) {
			rapport_ajouter(r, REPRISE_ABSENT, rubrique, c->cle, "ligne %lu, utilisateur « %s » : absent du nouveau dossier",
					c->ligne, u);
		} else if (strcmp(e->utilisateur, c->utilisateur) != 0) {
			rapport_ajouter(r, REPRISE_DIFFERENT, rubrique, c->cle,
					"ligne %lu : utilisateur « %s » dans l'ancien, autre dans le nouveau", c->ligne, u);
		} else if (!memes_octets(e->mot_de_passe, e->longueur_mdp, c->mdp, c->longueur_mdp)) {
			rapport_ajouter(r, REPRISE_DIFFERENT, rubrique, c->cle,
					"ligne %lu, utilisateur « %s » : mot de passe différent (non affiché)", c->ligne, u);
		} else {
			rapport_ajouter(r, REPRISE_IDENTIQUE, rubrique, c->cle,
					"ligne %lu, utilisateur « %s », mot de passe identique (%s, non affiché)%s", c->ligne, u,
					e->forme == AUTH_EMPREINTE ? "empreinte" : "en clair",
					c->longueur_mdp == 0 ? " ; mot de passe vide, comme avant" : "");
		}
		free(u);
	}
	if (nouveau != nullptr) {
		if (nb_premiers > 1) {
			qsort(premiers, nb_premiers, sizeof *premiers, comparer_cles_texte);
		}
		for (size_t k = 0; k < nouveau->nb; k++) {
			const struct auth_entree *e = &nouveau->entrees[k];
			struct ancien_compte cle = { .cle = e->cle };
			const struct ancien_compte *pc = &cle;
			if (nb_premiers == 0 ||
			    bsearch(&pc, premiers, nb_premiers, sizeof *premiers, comparer_cles_texte) == nullptr) {
				rapport_ajouter(r, REPRISE_EN_PLUS, rubrique, e->cle,
						"ligne %lu du nouveau fichier : absent de l'ancien", e->numero);
			}
		}
	}
	free(premiers);
}

static void ecrire_prefixe(char *s, size_t n, int famille, const unsigned char *a, unsigned int longueur)
{
	char t[INET6_ADDRSTRLEN];
	if (inet_ntop(famille, a, t, sizeof t) == nullptr) {
		snprintf(t, sizeof t, "?");
	}
	snprintf(s, n, "%s/%u", t, longueur);
}

static void ecrire_quota(char *s, size_t n, int32_t q)
{
	if (q == BLOCKLIST_SANS_LIMITE) {
		snprintf(s, n, "sans limite");
	} else if (q == 0) {
		snprintf(s, n, "bloquée (0)");
	} else {
		snprintf(s, n, "%" PRId32 " connexion(s)", q);
	}
}

// Clé de comparaison commune aux deux lectures : famille, longueur, adresse.
struct cle_regle {
	int famille;
	unsigned int longueur;
	const unsigned char *adresse;
	unsigned long ligne;
	int32_t quota;
};

[[nodiscard]] static int comparer_cle_regle(const void *x, const void *y)
{
	const struct cle_regle *a = x;
	const struct cle_regle *b = y;
	if (a->famille != b->famille) {
		return a->famille < b->famille ? -1 : 1;
	}
	if (a->longueur != b->longueur) {
		return a->longueur < b->longueur ? -1 : 1;
	}
	return memcmp(a->adresse, b->adresse, 16);
}

[[nodiscard]] static int comparer_cle_regle_ligne(const void *x, const void *y)
{
	int c = comparer_cle_regle(x, y);
	if (c != 0) {
		return c;
	}
	const struct cle_regle *a = x;
	const struct cle_regle *b = y;
	return a->ligne < b->ligne ? -1 : (a->ligne > b->ligne ? 1 : 0);
}

// Règles effectives d'une lecture, triées, une par préfixe (la dernière ligne). `*nb` reçoit leur
// nombre ; nullptr si la mémoire manque (ou aucune règle : `*nb` vaut alors 0).
[[nodiscard]] static struct cle_regle *effectives(const struct cle_regle *toutes, size_t n, size_t *nb)
{
	*nb = 0;
	if (n == 0) {
		return nullptr;
	}
	struct cle_regle *t = malloc(n * sizeof *t);
	if (t == nullptr) {
		return nullptr;
	}
	memcpy(t, toutes, n * sizeof *t);
	qsort(t, n, sizeof *t, comparer_cle_regle_ligne);
	size_t j = 0;
	for (size_t k = 0; k < n; k++) {
		if (k + 1 < n && comparer_cle_regle(&t[k], &t[k + 1]) == 0) {
			continue; // une ligne plus loin a le même préfixe
		}
		t[j++] = t[k];
	}
	*nb = j;
	return t;
}

void comparer_blocklist(const struct ancienne_blocklist *a, const struct blocklist *nouveau,
			struct reprise_rapport *r)
{
	const char *rub = "règle blocklist";
	if (a->ligne_refusee != 0) {
		char objet[48];
		snprintf(objet, sizeof objet, "ligne %lu", a->ligne_refusee);
		rapport_ajouter(r, REPRISE_REFUSE, rub, objet,
				"pas exactement deux champs (adresse et quota) : l'ancien caster refuse aussi tout ce "
				"fichier (il ne démarrerait pas avec)");
	}
	// Adresses sur 16 octets dans les deux (4 utiles en IPv4, le reste à zéro).
	size_t nb_n = 0;
	struct cle_regle *n_eff = nullptr;
	struct cle_regle *n_toutes = nullptr;
	if (nouveau != nullptr && nouveau->nb > 0) {
		n_toutes = malloc(nouveau->nb * sizeof *n_toutes);
		if (n_toutes == nullptr) {
			r->memoire_epuisee = true;
			return;
		}
		for (size_t k = 0; k < nouveau->nb; k++) {
			const struct regle_blocage *x = &nouveau->regles[k];
			n_toutes[k] = (struct cle_regle){ x->famille, x->longueur, x->adresse, x->numero, x->quota };
		}
		n_eff = effectives(n_toutes, nouveau->nb, &nb_n);
		if (n_eff == nullptr) {
			free(n_toutes);
			r->memoire_epuisee = true;
			return;
		}
	}
	size_t nb_a = 0;
	size_t nb_utiles = 0;
	struct cle_regle *a_toutes = a->nb > 0 ? malloc(a->nb * sizeof *a_toutes) : nullptr;
	if (a->nb > 0 && a_toutes == nullptr) {
		free(n_toutes);
		free(n_eff);
		r->memoire_epuisee = true;
		return;
	}
	for (size_t k = 0; k < a->nb; k++) {
		const struct ancienne_regle *x = &a->r[k];
		char objet[INET6_ADDRSTRLEN + 32];
		char q[48];
		if (x->effet == REGLE_SANS_EFFET) {
			snprintf(objet, sizeof objet, "ligne %lu", x->ligne);
			rapport_ajouter(r, REPRISE_CONVERTI, rub, objet,
					"sans effet dans l'ancien caster (%s) : mise en commentaire pour garder le même "
					"comportement ; à revoir, elle voulait sans doute dire autre chose",
					x->raison);
			continue;
		}
		a_toutes[nb_utiles++] = (struct cle_regle){ x->famille, x->longueur, x->adresse, x->ligne, x->quota };
		ecrire_prefixe(objet, sizeof objet, x->famille, x->adresse, x->longueur);
		ecrire_quota(q, sizeof q, x->quota);
		if (x->ecrasee && x->ecrasee_sens_change) {
			rapport_ajouter(r, REPRISE_REMARQUE, rub, objet,
					"ligne %lu : changement de sens : l'ancien caster tenait la forme « ::ffff:a.b.c.d » "
					"et la forme IPv4 pour deux règles distinctes (la première ne visait aucun client "
					"IPv4) ; le nouveau les confond, la ligne %lu l'emporte (auth.md § 4) ; à vérifier",
					x->ligne, x->ecrasee_par);
			continue;
		}
		if (x->ecrasee) {
			rapport_ajouter(r, REPRISE_REMARQUE, rub, objet,
					"ligne %lu : même préfixe plus loin, sans effet (la dernière ligne l'emporte, comme avant)",
					x->ligne);
			continue;
		}
		if (nouveau == nullptr) {
			rapport_ajouter(r, REPRISE_REFUSE, rub, objet, "ligne %lu, quota %s : %s", x->ligne, q, FICHIER_REFUSE);
			continue;
		}
		struct cle_regle cle = { x->famille, x->longueur, x->adresse, 0, 0 };
		const struct cle_regle *n = nb_n > 0 ? bsearch(&cle, n_eff, nb_n, sizeof *n_eff, comparer_cle_regle) : nullptr;
		if (n == nullptr) {
			rapport_ajouter(r, REPRISE_ABSENT, rub, objet, "ligne %lu, quota %s : absente du nouveau dossier",
					x->ligne, q);
		} else if (n->quota != x->quota) {
			char qn[48];
			ecrire_quota(qn, sizeof qn, n->quota);
			rapport_ajouter(r, REPRISE_DIFFERENT, rub, objet, "ligne %lu : quota %s dans l'ancien, %s dans le nouveau",
					x->ligne, q, qn);
		} else if (x->ecrite_ffff) {
			rapport_ajouter(r, REPRISE_REMARQUE, rub, objet,
					"ligne %lu, quota %s : changement de sens : écrite « ::ffff:a.b.c.d », l'ancien caster ne "
					"l'appliquait à aucun client IPv4, le nouveau l'applique à ce préfixe IPv4 (auth.md § 4) ; "
					"à vérifier",
					x->ligne, q);
		} else if (x->effet == REGLE_QUOTA_RELU) {
			rapport_ajouter(r, REPRISE_CONVERTI, rub, objet, "ligne %lu : %s ; écrit %s", x->ligne, x->raison, q);
		} else {
			rapport_ajouter(r, REPRISE_IDENTIQUE, rub, objet, "ligne %lu, quota %s", x->ligne, q);
		}
	}
	struct cle_regle *a_eff = nb_utiles > 0 ? effectives(a_toutes, nb_utiles, &nb_a) : nullptr;
	if (nb_utiles > 0 && a_eff == nullptr) {
		r->memoire_epuisee = true;
	}
	// Règles du nouveau dont le préfixe n'est dans aucune règle utile de l'ancien.
	for (size_t k = 0; k < nb_n && (nb_utiles == 0 || a_eff != nullptr); k++) {
		if (nb_a == 0 || bsearch(&n_eff[k], a_eff, nb_a, sizeof *a_eff, comparer_cle_regle) == nullptr) {
			char objet[INET6_ADDRSTRLEN + 32];
			ecrire_prefixe(objet, sizeof objet, n_eff[k].famille, n_eff[k].adresse, n_eff[k].longueur);
			rapport_ajouter(r, REPRISE_EN_PLUS, rub, objet, "ligne %lu du nouveau fichier : absente de l'ancien",
					n_eff[k].ligne);
		}
	}
	free(a_eff);
	free(a_toutes);
	free(n_eff);
	free(n_toutes);
}

[[nodiscard]] static int comparer_lignes_mp(const void *x, const void *y)
{
	const struct ancienne_ligne *a = *(const struct ancienne_ligne *const *)x;
	const struct ancienne_ligne *b = *(const struct ancienne_ligne *const *)y;
	return strcmp(a->mountpoint, b->mountpoint);
}

void comparer_table(const struct ancienne_table *a, const struct sourcetable *nouveau, struct reprise_rapport *r)
{
	const char *rub = "point de montage";
	if (a->ligne_refusee != 0) {
		char objet[48];
		snprintf(objet, sizeof objet, "ligne %lu", a->ligne_refusee);
		rapport_ajouter(r, REPRISE_REFUSE, "sourcetable", objet,
				"%s : l'ancien caster refuse aussi tout ce fichier (il ne démarrerait pas avec)", a->raison);
	}
	if (nouveau == nullptr) {
		for (size_t k = 0; k < a->nb_str; k++) {
			rapport_ajouter(r, REPRISE_REFUSE, rub, a->str[k].mountpoint, "ligne %lu : %s", a->str[k].ligne,
					FICHIER_REFUSE);
		}
		return;
	}
	bool entetes_ok = a->nb_entete == nouveau->nb_entete;
	for (size_t k = 0; k < a->nb_entete && k < nouveau->nb_entete; k++) {
		const char *e = nouveau->entete[k];
		if (!memes_octets(a->entete[k].d, a->entete[k].n, e, strlen(e))) {
			char objet[48];
			snprintf(objet, sizeof objet, "ligne %lu", a->entete[k].ligne);
			rapport_ajouter(r, REPRISE_DIFFERENT, "en-tête sourcetable", objet, "ligne d'en-tête différente");
			entetes_ok = false;
		}
	}
	if (a->nb_entete != nouveau->nb_entete) {
		rapport_ajouter(r, REPRISE_DIFFERENT, "en-tête sourcetable", "nombre de lignes", "%zu dans l'ancien, %zu dans le nouveau",
				a->nb_entete, nouveau->nb_entete);
	} else if (entetes_ok) {
		rapport_ajouter(r, REPRISE_IDENTIQUE, "en-tête sourcetable", "toutes",
				"%zu ligne(s) d'en-tête (CAS, NET…) identiques, dans le même ordre", a->nb_entete);
	}
	for (size_t k = 0; k < a->nb_str; k++) {
		const struct ancienne_ligne *x = &a->str[k];
		const struct str_entree *e = sourcetable_chercher(nouveau, x->mountpoint);
		if (e == nullptr) {
			rapport_ajouter(r, REPRISE_ABSENT, rub, x->mountpoint, "ligne %lu : absent du nouveau dossier", x->ligne);
		} else if (!memes_octets(e->ligne, e->longueur, x->d, x->n)) {
			rapport_ajouter(r, REPRISE_DIFFERENT, rub, x->mountpoint, "ligne %lu : ligne STR différente", x->ligne);
		} else {
			rapport_ajouter(r, REPRISE_IDENTIQUE, rub, x->mountpoint, "ligne %lu : ligne STR identique (%s)", x->ligne,
					e->virtuel ? "point de montage virtuel" : "base");
		}
	}
	const struct ancienne_ligne **tri = a->nb_str > 0 ? malloc(a->nb_str * sizeof *tri) : nullptr;
	if (a->nb_str > 0 && tri == nullptr) {
		r->memoire_epuisee = true;
		return;
	}
	for (size_t k = 0; k < a->nb_str; k++) {
		tri[k] = &a->str[k];
	}
	if (a->nb_str > 1) {
		qsort(tri, a->nb_str, sizeof *tri, comparer_lignes_mp);
	}
	for (size_t k = 0; k < nouveau->nb_str; k++) {
		const struct str_entree *e = &nouveau->str[k];
		struct ancienne_ligne cle = { .mountpoint = e->mountpoint };
		const struct ancienne_ligne *pc = &cle;
		if (a->nb_str == 0 || bsearch(&pc, tri, a->nb_str, sizeof *tri, comparer_lignes_mp) == nullptr) {
			rapport_ajouter(r, REPRISE_EN_PLUS, rub, e->mountpoint, "ligne %lu du nouveau fichier : absent de l'ancien",
					e->numero);
		}
	}
	free(tri);
}

void lignes_refusees(const char *texte, size_t n, char genre, const char *rubrique, struct reprise_rapport *r)
{
	struct lignes l;
	const char *d;
	size_t m;
	lignes_debut(&l, texte, n);
	while (lignes_suivante(&l, &d, &m)) {
		if (m == 0 || d[0] == '#') {
			continue;
		}
		char *t = malloc(m + 2);
		if (t == nullptr) {
			r->memoire_epuisee = true;
			return;
		}
		memcpy(t, d, m);
		t[m] = '\n';
		t[m + 1] = '\0';
		struct erreur err;
		bool ok;
		if (genre == 's') {
			struct sourcetable st;
			ok = sourcetable_lire_texte(t, m + 1, &st, &err);
			if (ok) {
				sourcetable_liberer(&st);
			}
		} else if (genre == 'a') {
			struct table_auth ta;
			ok = auth_lire_texte(t, m + 1, &ta, &err);
			if (ok) {
				auth_liberer(&ta);
			}
		} else {
			struct blocklist b;
			ok = blocklist_lire_texte(t, m + 1, &b, &err);
			if (ok) {
				blocklist_liberer(&b);
			}
		}
		OPENSSL_cleanse(t, m + 2);
		free(t);
		if (!ok) {
			char objet[48];
			snprintf(objet, sizeof objet, "ligne %lu", l.numero);
			rapport_ajouter(r, REPRISE_REFUSE, rubrique, objet, "refusée par le nouveau caster : %s", err.texte);
		}
	}
}
