// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "http/chunked.h"

#include <string.h>

void chunked_init(struct chunked *c)
{
	*c = (struct chunked){};
}

[[nodiscard]] static int chiffre_hexa(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

[[nodiscard]] bool chunked_lire_taille(const char *ligne, uint64_t *taille)
{
	const char *p = ligne;
	while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\v' || *p == '\f' || *p == '\r') {
		p++;
	}
	bool negatif = false;
	if (*p == '+' || *p == '-') {
		negatif = *p == '-';
		p++;
	}
	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && chiffre_hexa(p[2]) >= 0) {
		p += 2;
	}
	if (chiffre_hexa(*p) < 0) {
		return false;
	}
	uint64_t v = 0;
	bool deborde = false;
	for (int d; (d = chiffre_hexa(*p)) >= 0; p++) {
		if (v > (UINT64_MAX >> 4)) {
			deborde = true;
		}
		v = (v << 4) | (uint64_t)d;
	}
	if (deborde) {
		v = UINT64_MAX;
	} else if (negatif) {
		v = 0U - v;
	}
	*taille = v;
	return true;
}

[[nodiscard]] enum chunked_evenement chunked_avancer(struct chunked *c, const unsigned char *entree, size_t n,
						     size_t *consomme, struct chunked_sortie *s)
{
	*s = (struct chunked_sortie){};
	size_t k = 0;
	while (k < n) {
		switch (c->etat) {
		case CHUNKED_ETAT_TAILLE: {
			unsigned char o = entree[k++];
			c->ligne[c->nb_ligne++] = (char)o;
			if (c->nb_ligne >= 2 && c->ligne[c->nb_ligne - 2] == '\r' && o == '\n') {
				c->ligne[c->nb_ligne - 2] = '\0';
				c->nb_ligne = 0;
				uint64_t t;
				if (!chunked_lire_taille(c->ligne, &t)) {
					c->etat = CHUNKED_ETAT_ERREUR;
					s->ligne = c->ligne;
					*consomme = k;
					return CHUNKED_TAILLE_INVALIDE;
				}
				c->reste = t;
				c->dernier = t == 0;
				c->nb_fin = 0;
				c->etat = t == 0 ? CHUNKED_ETAT_FIN_MORCEAU : CHUNKED_ETAT_DONNEES;
			} else if (c->nb_ligne >= CHUNKED_LIGNE_MAX + 2) {
				c->ligne[CHUNKED_LIGNE_MAX] = '\0';
				c->etat = CHUNKED_ETAT_ERREUR;
				s->ligne = c->ligne;
				*consomme = k;
				return CHUNKED_TAILLE_INVALIDE;
			}
			break;
		}
		case CHUNKED_ETAT_DONNEES: {
			size_t dispo = n - k;
			size_t pris = c->reste < dispo ? (size_t)c->reste : dispo;
			s->donnees = entree + k;
			s->nb_donnees = pris;
			c->reste -= pris;
			k += pris;
			if (c->reste == 0) {
				c->etat = CHUNKED_ETAT_FIN_MORCEAU;
				c->nb_fin = 0;
			}
			*consomme = k;
			return CHUNKED_DONNEES;
		}
		case CHUNKED_ETAT_FIN_MORCEAU:
			c->fin[c->nb_fin++] = entree[k++];
			if (c->nb_fin == 2) {
				bool bon = c->fin[0] == '\r' && c->fin[1] == '\n';
				c->etat = c->dernier ? CHUNKED_ETAT_TERMINE : CHUNKED_ETAT_TAILLE;
				c->nb_ligne = 0;
				if (!bon) {
					memcpy(s->fin, c->fin, 2);
					*consomme = k;
					return CHUNKED_FIN_INVALIDE;
				}
				if (c->etat == CHUNKED_ETAT_TERMINE) {
					*consomme = k;
					return CHUNKED_TERMINE;
				}
			}
			break;
		case CHUNKED_ETAT_TERMINE:
			*consomme = k;
			return CHUNKED_TERMINE;
		case CHUNKED_ETAT_ERREUR:
			*consomme = k;
			return CHUNKED_TAILLE_INVALIDE;
		}
	}
	*consomme = k;
	if (c->etat == CHUNKED_ETAT_TERMINE) {
		return CHUNKED_TERMINE;
	}
	if (c->etat == CHUNKED_ETAT_ERREUR) {
		s->ligne = c->ligne;
		return CHUNKED_TAILLE_INVALIDE;
	}
	return CHUNKED_BESOIN;
}
