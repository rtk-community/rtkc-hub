/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Encodeur GRIB2 d'essai : voir tests/grib2_encodeur.h. Écrit d'après la spécification publique
 * (manuel des codes de l'OMM, CCSDS 121.0-B) ; aucun code d'une autre bibliothèque.
 */
#include <stdlib.h>
#include <string.h>

#include "grib2_encodeur.h"

/* ---- Tampon -------------------------------------------------------------------------------- */

void g2e_liberer(g2e_tampon *t)
{
	free(t->d);
	memset(t, 0, sizeof *t);
}

static void g2e_place(g2e_tampon *t, size_t n)
{
	if (t->cap - t->n >= n)
		return;
	size_t cap = t->cap ? t->cap : 256;
	while (cap - t->n < n)
		cap *= 2;
	uint8_t *p = realloc(t->d, cap);
	if (!p)
		abort();
	t->d = p;
	t->cap = cap;
}

void g2e_octets(g2e_tampon *t, const void *p, size_t n)
{
	if (t->libres)
		abort(); /* écriture d'octets au milieu d'un octet */
	if (n == 0)
		return;
	g2e_place(t, n);
	memcpy(t->d + t->n, p, n);
	t->n += n;
}

void g2e_u8(g2e_tampon *t, unsigned v)
{
	uint8_t o = (uint8_t)v;
	g2e_octets(t, &o, 1);
}

void g2e_u16(g2e_tampon *t, unsigned v)
{
	g2e_u8(t, v >> 8);
	g2e_u8(t, v);
}

void g2e_u32(g2e_tampon *t, uint32_t v)
{
	g2e_u16(t, v >> 16);
	g2e_u16(t, v & 0xFFFFu);
}

void g2e_signe(g2e_tampon *t, int64_t v, unsigned n)
{
	uint64_t a = v < 0 ? (uint64_t)(-v) : (uint64_t)v;
	if (n == 0) {
		if (a)
			abort();
		return;
	}
	if (n < 8 && (a >> (8u * n - 1u)))
		abort(); /* ne tient pas */
	if (v < 0)
		a |= (uint64_t)1 << (8u * n - 1u);
	for (unsigned i = n; i-- > 0;)
		g2e_u8(t, (unsigned)(a >> (8u * i)) & 0xFFu);
}

void g2e_bits(g2e_tampon *t, uint32_t v, unsigned nb)
{
	if (nb > 32 || (nb < 32 && (v >> nb)))
		abort();
	while (nb) {
		if (t->libres == 0) {
			g2e_place(t, 1);
			t->d[t->n++] = 0;
			t->libres = 8;
		}
		unsigned k = nb < t->libres ? nb : t->libres;
		uint32_t morceau = (v >> (nb - k)) & (0xFFu >> (8u - k));
		t->d[t->n - 1] |= (uint8_t)(morceau << (t->libres - k));
		t->libres -= k;
		nb -= k;
	}
}

void g2e_aligner(g2e_tampon *t)
{
	t->libres = 0;
}

static void g2e_poser32(g2e_tampon *t, size_t pos, uint32_t v)
{
	t->d[pos] = (uint8_t)(v >> 24);
	t->d[pos + 1] = (uint8_t)(v >> 16);
	t->d[pos + 2] = (uint8_t)(v >> 8);
	t->d[pos + 3] = (uint8_t)v;
}

/* ---- Sections ------------------------------------------------------------------------------ */

size_t g2e_debut(g2e_tampon *t, unsigned discipline, unsigned centre, int annee, int mois, int jour, int heure,
		 int minute, int seconde)
{
	g2e_aligner(t);
	const size_t debut = t->n;
	g2e_octets(t, "GRIB", 4);
	g2e_u16(t, 0);
	g2e_u8(t, discipline);
	g2e_u8(t, 2);
	g2e_u32(t, 0);
	g2e_u32(t, 0); /* longueur : posée par g2e_fin */
	g2e_u32(t, 21);
	g2e_u8(t, 1);
	g2e_u16(t, centre);
	g2e_u16(t, 0);
	g2e_u8(t, 30); /* version des tables */
	g2e_u8(t, 0);
	g2e_u8(t, 1); /* début de la prévision */
	g2e_u16(t, (unsigned)annee);
	g2e_u8(t, (unsigned)mois);
	g2e_u8(t, (unsigned)jour);
	g2e_u8(t, (unsigned)heure);
	g2e_u8(t, (unsigned)minute);
	g2e_u8(t, (unsigned)seconde);
	g2e_u8(t, 0);
	g2e_u8(t, 1);
	return debut;
}

void g2e_fin(g2e_tampon *t, size_t debut)
{
	g2e_aligner(t);
	g2e_octets(t, "7777", 4);
	g2e_poser32(t, debut + 12, (uint32_t)(t->n - debut));
}

void g2e_section(g2e_tampon *t, unsigned numero, const uint8_t *corps, size_t n)
{
	g2e_aligner(t);
	g2e_u32(t, (uint32_t)(n + 5));
	g2e_u8(t, numero);
	g2e_octets(t, corps, n);
}

void g2e_grille_ecrire(g2e_tampon *t, const g2e_grille *g)
{
	g2e_tampon c = {0};
	g2e_u8(&c, g->source);
	g2e_u32(&c, g->ni * g->nj);
	g2e_u8(&c, g->liste);
	g2e_u8(&c, g->liste ? 1 : 0);
	g2e_u16(&c, g->modele);
	if (g->modele != 0) {
		for (int i = 0; i < 21; i++)
			g2e_u8(&c, 0);
	} else {
		g2e_u8(&c, 6); /* Terre sphérique de 6 371 229 m */
		for (int i = 0; i < 15; i++)
			g2e_u8(&c, 0);
		g2e_u32(&c, g->ni);
		g2e_u32(&c, g->nj);
		g2e_u32(&c, g->base);
		g2e_u32(&c, g->sub);
		g2e_signe(&c, g->la1, 4);
		g2e_signe(&c, g->lo1, 4);
		g2e_u8(&c, g->drapeaux);
		g2e_signe(&c, g->la2, 4);
		g2e_signe(&c, g->lo2, 4);
		g2e_u32(&c, g->di);
		g2e_u32(&c, g->dj);
		g2e_u8(&c, g->balayage);
		for (uint32_t i = 0; g->liste && i < g->nj * g->liste; i++)
			g2e_u8(&c, 1);
	}
	g2e_section(t, 3, c.d, c.n);
	g2e_liberer(&c);
}

static void g2e_niveau(g2e_tampon *c, unsigned type, int echelle, int32_t valeur, int sans)
{
	g2e_u8(c, type);
	if (type == 255 || sans) {
		g2e_u8(c, 255);
		g2e_u32(c, 0xFFFFFFFFu);
	} else {
		g2e_signe(c, echelle, 1);
		g2e_signe(c, valeur, 4);
	}
}

void g2e_produit_ecrire(g2e_tampon *t, const g2e_produit *p)
{
	g2e_tampon c = {0};
	g2e_u16(&c, p->coordonnees);
	g2e_u16(&c, p->modele);
	g2e_u8(&c, p->categorie);
	g2e_u8(&c, p->numero);
	if (p->modele == 0 || p->modele == 8) {
		g2e_u8(&c, 2);	/* prévision */
		g2e_u8(&c, 0);
		g2e_u8(&c, 11);
		g2e_u16(&c, 0);
		g2e_u8(&c, 0);
		g2e_u8(&c, p->unite);
		g2e_signe(&c, p->echeance, 4);
		g2e_niveau(&c, p->type1, p->echelle1, p->valeur1, p->sans_valeur1);
		g2e_niveau(&c, p->type2, p->echelle2, p->valeur2, p->sans_valeur2);
	}
	if (p->modele == 8) {
		g2e_u16(&c, (unsigned)p->fin[0]);
		for (int i = 1; i < 6; i++)
			g2e_u8(&c, (unsigned)p->fin[i]);
		g2e_u8(&c, 1);
		g2e_u32(&c, 0);
		g2e_u8(&c, p->statistique);
		g2e_u8(&c, 2);
		g2e_u8(&c, p->duree_unite);
		g2e_u32(&c, p->duree);
		g2e_u8(&c, 255);
		g2e_u32(&c, 0);
	}
	for (unsigned i = 0; i < p->coordonnees; i++)
		g2e_u32(&c, 0x3F800000u + i);
	g2e_section(t, 4, c.d, c.n);
	g2e_liberer(&c);
}

/* ---- CCSDS 121.0 --------------------------------------------------------------------------- */

static void g2e_unaire(g2e_tampon *t, uint64_t zeros)
{
	for (; zeros >= 32; zeros -= 32)
		g2e_bits(t, 0, 32);
	g2e_bits(t, 1, (unsigned)zeros + 1u);
}

void g2e_ccsds(g2e_tampon *t, const uint32_t *x, size_t n, unsigned bits, unsigned bloc, unsigned rsi, unsigned options,
	       int forcer)
{
	const int pre = (options & 0x08u) != 0;
	const uint64_t xmax = 0xFFFFFFFFu >> (32u - bits);
	unsigned idl = bits > 16 ? 5 : bits > 8 ? 4 : 3;
	if ((options & 0x10u) && bits <= 4)
		idl = bits <= 2 ? 1 : 2;
	const unsigned idmax = (1u << idl) - 1u;
	const size_t nblocs = (n + bloc - 1) / bloc;
	uint32_t *d = calloc(nblocs * bloc + 1, sizeof *d);
	uint32_t *brut = calloc(nblocs * bloc + 1, sizeof *brut);
	if (!d || !brut)
		abort();
	/* Échantillons, le dernier répété jusqu'à la fin du bloc, puis écarts repliés. */
	for (size_t i = 0; i < nblocs * bloc; i++)
		brut[i] = i < n ? x[i] : (n ? x[n - 1] : 0);
	for (size_t i = 0; i < nblocs * bloc; i++) {
		if (!pre) {
			d[i] = brut[i];
		} else if (i % ((size_t)bloc * rsi) == 0) {
			d[i] = 0; /* référence */
		} else {
			const int64_t prec = brut[i - 1], delta = (int64_t)brut[i] - prec;
			const int64_t haut = (int64_t)xmax - prec, th = prec < haut ? prec : haut;
			if (delta >= 0 && delta <= th)
				d[i] = (uint32_t)(2 * delta);
			else if (delta < 0 && -delta <= th)
				d[i] = (uint32_t)(-2 * delta - 1);
			else
				d[i] = (uint32_t)(th + (delta < 0 ? -delta : delta));
		}
	}
	size_t b = 0;
	while (b < nblocs) {
		const unsigned dans_rsi = (unsigned)(b % rsi);
		const int ref = pre && dans_rsi == 0;
		const uint32_t *db = d + b * bloc;
		const uint32_t refval = brut[b * bloc];
		const unsigned debut = ref ? 1u : 0u;
		/* blocs nuls consécutifs, bornés par le segment de 64 blocs, le RSI et la fin des données */
		unsigned seg = 64u - dans_rsi % 64u;
		if (seg > rsi - dans_rsi)
			seg = rsi - dans_rsi;
		unsigned nuls = 0;
		while (nuls < seg && b + nuls < nblocs) {
			int tous = 1;
			for (unsigned i = 0; i < bloc; i++)
				tous = tous && d[(b + nuls) * bloc + i] == 0;
			if (!tous)
				break;
			nuls++;
		}
		if (forcer == G2E_AUTO && nuls > 0) {
			g2e_bits(t, 0, idl);
			g2e_bits(t, 0, 1);
			if (ref)
				g2e_bits(t, refval, bits);
			if (nuls == seg && nuls >= 5)
				g2e_unaire(t, 4);
			else
				g2e_unaire(t, nuls >= 5 ? nuls : nuls - 1u);
			b += nuls;
			continue;
		}
		/* coûts en bits */
		uint64_t cout_se = 1;
		for (unsigned i = 0; i < bloc; i += 2) {
			const uint64_t a = (ref && i == 0) ? 0 : db[i], s = a + db[i + 1];
			/* au-delà, la seconde extension ne peut pas gagner (et le calcul déborderait) */
			cout_se = (s > 65535 || cout_se > UINT32_MAX) ? UINT64_MAX / 2 : cout_se + s * (s + 1) / 2 + db[i + 1] + 1;
		}
		int choix = G2E_BRUT;
		uint64_t meilleur = (uint64_t)bloc * bits;
		for (unsigned k = 0; k + 2 <= idmax && k < 30; k++) {
			uint64_t cout = 0;
			for (unsigned i = debut; i < bloc; i++)
				cout += (uint64_t)(db[i] >> k) + 1 + k;
			if (cout < meilleur) {
				meilleur = cout;
				choix = (int)k;
			}
		}
		if (cout_se < meilleur)
			choix = G2E_SECONDE;
		if (forcer != G2E_AUTO) {
			choix = forcer;
			if (choix >= 0 && (unsigned)choix + 2 > idmax)
				choix = G2E_BRUT;
		}
		if (choix == G2E_BRUT) {
			g2e_bits(t, idmax, idl);
			for (unsigned i = 0; i < bloc; i++)
				g2e_bits(t, (ref && i == 0) ? refval : db[i], bits);
		} else if (choix == G2E_SECONDE) {
			g2e_bits(t, 0, idl);
			g2e_bits(t, 1, 1);
			if (ref)
				g2e_bits(t, refval, bits);
			for (unsigned i = 0; i < bloc; i += 2) {
				const uint64_t a = (ref && i == 0) ? 0 : db[i], s = a + db[i + 1];
				g2e_unaire(t, s * (s + 1) / 2 + db[i + 1]);
			}
		} else {
			const unsigned k = (unsigned)choix;
			g2e_bits(t, k + 1, idl);
			if (ref)
				g2e_bits(t, refval, bits);
			for (unsigned i = debut; i < bloc; i++)
				g2e_unaire(t, db[i] >> k);
			if (k)
				for (unsigned i = debut; i < bloc; i++)
					g2e_bits(t, db[i] & (0xFFFFFFFFu >> (32u - k)), k);
		}
		b++;
	}
	g2e_aligner(t);
	free(d);
	free(brut);
}

/* ---- Sections 5, 6, 7 ---------------------------------------------------------------------- */

static unsigned g2e_largeur(uint64_t v)
{
	unsigned n = 0;
	while (v) {
		n++;
		v >>= 1;
	}
	return n;
}

static void g2e_commun(g2e_tampon *c, const g2e_donnees *p)
{
	uint32_t brut;
	memcpy(&brut, &p->r, 4);
	g2e_u32(c, brut);
	g2e_signe(c, p->e, 2);
	g2e_signe(c, p->d, 2);
	g2e_u8(c, p->bits);
}

/* Codage complexe : s5 reçoit la suite du template (à partir de l'octet 21), s7 les données. */
static void g2e_complexe(g2e_tampon *s5, g2e_tampon *s7, const g2e_donnees *p, const uint32_t *v, const uint8_t *et,
			 size_t n)
{
	const unsigned ordre = p->modele == 3 ? p->ordre : 0;
	const uint64_t ref_max = p->bits ? 0xFFFFFFFFu >> (32u - p->bits) : 0;
	int64_t *q = calloc(n + 1, sizeof *q);
	uint64_t *g_ref = calloc(n + 1, sizeof *g_ref), *g_lg = calloc(n + 1, sizeof *g_lg);
	unsigned *g_larg = calloc(n + 1, sizeof *g_larg);
	if (!q || !g_ref || !g_lg || !g_larg)
		abort();
	int64_t initial[2] = {0, 0}, mini = 0;
	if (ordre) {
		int64_t p1 = 0, p2 = 0;
		size_t vus = 0;
		int a_mini = 0;
		for (size_t i = 0; i < n; i++) {
			if (et[i] != G2E_PRESENT)
				continue;
			const int64_t x = v[i];
			if (vus < ordre) {
				initial[vus] = x;
				q[i] = 0;
			} else {
				q[i] = ordre == 1 ? x - p1 : x - 2 * p1 + p2;
				if (!a_mini || q[i] < mini)
					mini = q[i];
				a_mini = 1;
			}
			p2 = p1;
			p1 = x;
			vus++;
		}
		vus = 0;
		for (size_t i = 0; i < n; i++)
			if (et[i] == G2E_PRESENT && vus++ >= ordre)
				q[i] -= mini;
	} else {
		for (size_t i = 0; i < n; i++)
			q[i] = v[i];
	}
	/* découpage en groupes de longueur pseudo-aléatoire */
	const unsigned inc = p->increment ? p->increment : 1;
	uint32_t etat = p->graine * 2654435761u + 12345u;
	size_t ng = 0, pos = 0;
	const uint64_t base_lg = 1 + p->graine % 3;
	while (pos < n) {
		etat = etat * 1664525u + 1013904223u;
		uint64_t lg = base_lg + (uint64_t)((etat >> 24) % (p->graine % 5 == 0 ? 2u : 12u)) * inc;
		if (lg > n - pos)
			lg = n - pos;
		int a_val = 0, m1 = 0, m2 = 0;
		int64_t lo = 0, hi = 0;
		for (size_t i = pos; i < pos + lg; i++) {
			if (et[i] == G2E_MANQUANT_1) {
				m1 = 1;
			} else if (et[i] == G2E_MANQUANT_2) {
				m2 = 1;
			} else {
				if (!a_val || q[i] < lo)
					lo = q[i];
				if (!a_val || q[i] > hi)
					hi = q[i];
				a_val = 1;
			}
		}
		const uint64_t etendue = (uint64_t)(hi - lo);
		if (p->manquants == 0) {
			g_ref[ng] = (uint64_t)lo;
			g_larg[ng] = g2e_largeur(etendue);
		} else if (!a_val && !(m1 && m2)) {
			g_ref[ng] = m1 ? ref_max : ref_max - 1;
			g_larg[ng] = 0;
		} else if (!a_val) {
			g_ref[ng] = 0;
			g_larg[ng] = 1;
		} else {
			g_ref[ng] = (uint64_t)lo;
			g_larg[ng] = (m1 || m2 || etendue) ? g2e_largeur(etendue + p->manquants) : 0;
			if (g_larg[ng] == 0 && g_ref[ng] + p->manquants > ref_max)
				abort(); /* référence confondue avec le code « manquant » : augmenter p->bits */
		}
		if (lo < 0 || g_ref[ng] > ref_max || g_larg[ng] > 32)
			abort();
		g_lg[ng++] = lg;
		pos += lg;
	}
	unsigned larg_min = 32, larg_max = 0;
	uint64_t lg_min = UINT64_MAX, lg_max = 0;
	for (size_t g = 0; g < ng; g++) {
		if (g_larg[g] < larg_min)
			larg_min = g_larg[g];
		if (g_larg[g] > larg_max)
			larg_max = g_larg[g];
		if (g + 1 < ng) {
			if (g_lg[g] < lg_min)
				lg_min = g_lg[g];
			if (g_lg[g] > lg_max)
				lg_max = g_lg[g];
		}
	}
	if (ng == 0)
		larg_min = 0;
	if (ng < 2)
		lg_min = lg_max = base_lg;
	const unsigned bits_larg = g2e_largeur(larg_max - larg_min);
	const unsigned bits_long = g2e_largeur((lg_max - lg_min) / inc);
	unsigned oct = 0;
	if (ordre) {
		int64_t m = mini < 0 ? -mini : mini;
		if (initial[0] > m)
			m = initial[0];
		if (initial[1] > m)
			m = initial[1];
		oct = (g2e_largeur((uint64_t)m) + 1 + 7) / 8;
	}

	g2e_u8(s5, 0);		   /* 21 : valeurs réelles */
	g2e_u8(s5, 1);		   /* 22 : découpage général */
	g2e_u8(s5, p->manquants);  /* 23 */
	g2e_u32(s5, 0x7F7FFFFFu); /* 24-27 : substitut primaire (non employé par le décodeur) */
	g2e_u32(s5, 0x7F7FFFFEu); /* 28-31 */
	g2e_u32(s5, (uint32_t)ng);
	g2e_u8(s5, larg_min);
	g2e_u8(s5, bits_larg);
	g2e_u32(s5, (uint32_t)lg_min);
	g2e_u8(s5, inc);
	g2e_u32(s5, ng ? (uint32_t)g_lg[ng - 1] : 0);
	g2e_u8(s5, bits_long);
	if (p->modele == 3) {
		g2e_u8(s5, ordre);
		g2e_u8(s5, oct);
	}

	if (ordre) {
		g2e_signe(s7, initial[0], oct);
		if (ordre == 2)
			g2e_signe(s7, initial[1], oct);
		g2e_signe(s7, mini, oct);
	}
	for (size_t g = 0; g < ng; g++)
		g2e_bits(s7, (uint32_t)g_ref[g], p->bits);
	g2e_aligner(s7);
	for (size_t g = 0; g < ng; g++)
		g2e_bits(s7, g_larg[g] - larg_min, bits_larg);
	g2e_aligner(s7);
	for (size_t g = 0; g < ng; g++)
		g2e_bits(s7, g + 1 < ng ? (uint32_t)((g_lg[g] - lg_min) / inc) : 0, bits_long);
	g2e_aligner(s7);
	pos = 0;
	for (size_t g = 0; g < ng; g++) {
		const unsigned w = g_larg[g];
		const uint32_t tout = w ? 0xFFFFFFFFu >> (32u - w) : 0;
		for (size_t i = pos; i < pos + g_lg[g] && w; i++) {
			if (et[i] == G2E_MANQUANT_1)
				g2e_bits(s7, tout, w);
			else if (et[i] == G2E_MANQUANT_2)
				g2e_bits(s7, tout - 1, w);
			else
				g2e_bits(s7, (uint32_t)((uint64_t)q[i] - g_ref[g]), w);
		}
		pos += g_lg[g];
	}
	g2e_aligner(s7);
	free(q);
	free(g_ref);
	free(g_lg);
	free(g_larg);
}

void g2e_donnees_ecrire(g2e_tampon *t, const g2e_donnees *p, const uint32_t *x, const uint8_t *etat, size_t n)
{
	/* valeurs codées : celles des points présents dans le bitmap */
	uint32_t *v = calloc(n + 1, sizeof *v);
	uint8_t *et = calloc(n + 1, 1);
	if (!v || !et)
		abort();
	size_t nval = 0;
	for (size_t i = 0; i < n; i++) {
		if (p->indicateur != 255 && etat && etat[i] == G2E_HORS_BITMAP)
			continue;
		v[nval] = x[i];
		et[nval] = etat ? etat[i] : G2E_PRESENT;
		if (et[nval] == G2E_HORS_BITMAP)
			abort(); /* point absent sans bitmap */
		nval++;
	}
	g2e_tampon s5 = {0}, s7 = {0};
	g2e_u32(&s5, (uint32_t)nval);
	g2e_u16(&s5, p->modele);
	g2e_commun(&s5, p);
	switch (p->modele) {
	case 0:
		g2e_u8(&s5, 0);
		for (size_t i = 0; i < nval; i++)
			g2e_bits(&s7, v[i], p->bits);
		break;
	case 2:
	case 3:
		g2e_complexe(&s5, &s7, p, v, et, nval);
		break;
	case 42:
		g2e_u8(&s5, 0);
		g2e_u8(&s5, p->options);
		g2e_u8(&s5, p->bloc);
		g2e_u16(&s5, p->rsi);
		if (p->bits)
			g2e_ccsds(&s7, v, nval, p->bits, p->bloc, p->rsi, p->options, p->forcer);
		break;
	default:
		abort();
	}
	g2e_section(t, 5, s5.d, s5.n);
	if (p->indicateur == 0) {
		g2e_tampon s6 = {0};
		g2e_u8(&s6, 0);
		for (size_t i = 0; i < n; i++)
			g2e_bits(&s6, !(etat && etat[i] == G2E_HORS_BITMAP), 1);
		g2e_section(t, 6, s6.d, s6.n);
		g2e_liberer(&s6);
	} else {
		uint8_t ind = (uint8_t)p->indicateur;
		g2e_section(t, 6, &ind, 1);
	}
	g2e_section(t, 7, s7.d, s7.n);
	g2e_liberer(&s5);
	g2e_liberer(&s7);
	free(v);
	free(et);
}
