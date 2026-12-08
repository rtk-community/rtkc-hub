// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Modules WebAssembly du service (docs/extensions/modules-externes.md § 4) : chargement au
// démarrage et au rechargement, règle d'accès des rovers, filtre RTCM d'une base, erreurs
// (journal, événement, métrique, alerte). Le moteur et le contrôle des modules sont dans
// src/wasm/moteur.c. Sans clé wasm_* dans caster.yaml, s->wasm reste nul et rien de ceci ne
// tourne (aucun changement de comportement).
//
// Décision 2 du propriétaire (04/12/2026) : une erreur d'un module (piège, plafond atteint,
// sortie refusée, module absent) ne coûte que l'avis du module ; le cœur garde sa décision (règle)
// ou envoie la trame d'origine (filtre), le service ne s'arrête jamais.
//
// Décision Q8 du propriétaire (05/12/2026) : un module qui fait wasm_disable_after_errors erreurs
// de suite (20 par défaut ; un appel réussi remet le compte à zéro) est mis de côté jusqu'au
// prochain rechargement : il n'est plus appelé, le cœur décide seul (événement mis_de_cote,
// alerte wasm_mis_de_cote, métrique state="mis_de_cote").

#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "commun/fichier.h"
#include "evt/evt.h"
#include "journal/journal.h"
#include "ntrip/interne.h"
#include "wasm/moteur.h"

static_assert((int)WASM_CROCHETS == (int)MX_WASM_CROCHETS, "crochets : même liste que la page des métriques");
static_assert((int)WASM_ERREURS == (int)MX_WASM_ERREURS, "erreurs : même liste que la page des métriques");

// Filtre d'une base : `m` nul si le module n'a pas pu être chargé (absent).
struct wasm_filtre_actif {
	char *apply;
	struct wasm_module *m;
	uint64_t echecs; // erreurs de suite
	bool ecarte;     // mis de côté jusqu'au prochain rechargement
};

struct wasm_service {
	struct wasm_module *regle; // nul : pas de règle, ou module absent
	bool regle_configuree;
	uint64_t regle_echecs; // erreurs de suite de la règle
	bool regle_ecartee;    // mise de côté jusqu'au prochain rechargement
	struct wasm_filtre_actif *filtres;
	size_t nb_filtres;
	// Alerte (wasm_alert_errors erreurs dans wasm_alert_window secondes) : une par fenêtre.
	time_t fenetre_debut;
	uint64_t fenetre_nb;
	// Lignes d'erreur au journal : une par seconde et par crochet au plus, les autres comptées.
	time_t journal_derniere[WASM_CROCHETS];
	uint64_t journal_tues[WASM_CROCHETS];
};

// Empreinte SHA-256 des octets comparée au texte de caster.yaml (64 chiffres hexadécimaux, toute
// casse : vérifiés à la lecture de la configuration).
[[nodiscard]] static bool meme_empreinte(const char *octets, size_t n, const char *attendue)
{
	unsigned char e[EVP_MAX_MD_SIZE];
	unsigned int l = 0;
	if (EVP_Digest(octets, n, e, &l, EVP_sha256(), nullptr) != 1 || l != 32) {
		return false;
	}
	static const char HEX[] = "0123456789abcdef";
	char hex[65];
	for (size_t k = 0; k < 32; k++) {
		hex[2 * k] = HEX[e[k] >> 4];
		hex[2 * k + 1] = HEX[e[k] & 15];
	}
	hex[64] = '\0';
	return strcasecmp(hex, attendue) == 0;
}

// Erreur d'un module : métrique, événement (agrégé : evenements_wasm), ligne de journal (une
// par seconde et par crochet au plus), alerte si les erreurs se répètent.
static void erreur(struct service *s, enum wasm_crochet k, enum wasm_erreur e, int64_t connexion, const char *montage)
{
	struct wasm_service *w = s->wasm;
	metriques_wasm_erreur(&s->metriques, (unsigned int)k, (unsigned int)e);
	evenements_wasm(s, k, e, connexion, montage);
	time_t t = service_secondes();
	if (w->journal_derniere[k] != 0 && w->journal_derniere[k] == t) {
		w->journal_tues[k]++;
	} else {
		char nom[EVT_MONTAGE_MAX * 4 + 5] = "";
		if (montage != nullptr) {
			(void)snprintf(nom, sizeof nom, " on ");
			journal_echapper(montage, strlen(montage), nom + 4, sizeof nom - 4);
		}
		char tus[48] = "";
		if (w->journal_tues[k] > 0) {
			(void)snprintf(tus, sizeof tus, " (%llu more not logged)", (unsigned long long)w->journal_tues[k]);
		}
		journal_ecrire(NIVEAU_WARNING, "WASM: %s error%s: %s, %s%s", wasm_nom_crochet(k), nom, wasm_nom_erreur(e),
			       k == WASM_REGLE ? "core decision kept" : "original frame sent", tus);
		w->journal_derniere[k] = t;
		w->journal_tues[k] = 0;
	}
	if (w->fenetre_debut == 0 || t - w->fenetre_debut >= (time_t)s->cfg.wasm_alert_window) {
		w->fenetre_debut = t;
		w->fenetre_nb = 0;
	}
	w->fenetre_nb++;
	if (w->fenetre_nb == (uint64_t)s->cfg.wasm_alert_errors) {
		journal_ecrire(NIVEAU_WARNING, "WASM: %llu module errors in less than %lld s",
			       (unsigned long long)w->fenetre_nb, (long long)s->cfg.wasm_alert_window);
		evenements_alerte_wasm(s, ALERTE_WASM, k, e);
	}
}

// Erreur d'appel d'un module chargé (après erreur()) : une de plus à la suite ; à
// wasm_disable_after_errors, le module est mis de côté jusqu'au prochain rechargement.
static void echec(struct service *s, enum wasm_crochet k, enum wasm_erreur e, uint64_t *echecs, bool *ecarte,
		  const char *montage)
{
	uint64_t n = s->cfg.wasm_disable_after_errors > 0 ? (uint64_t)s->cfg.wasm_disable_after_errors : 0;
	if (n == 0 || *ecarte || ++*echecs < n) {
		return;
	}
	*ecarte = true;
	char nom[EVT_MONTAGE_MAX * 4 + 5] = "";
	if (montage != nullptr) {
		(void)snprintf(nom, sizeof nom, " on ");
		journal_echapper(montage, strlen(montage), nom + 4, sizeof nom - 4);
	}
	journal_ecrire(NIVEAU_WARNING, "WASM: %s%s set aside after %llu errors in a row (last: %s) until the next reload, %s",
		       wasm_nom_crochet(k), nom, (unsigned long long)*echecs, wasm_nom_erreur(e),
		       k == WASM_REGLE ? "core decides alone" : "original frames sent");
	evenements_wasm_ecart(s, k, montage, *echecs);
	evenements_alerte_wasm(s, ALERTE_WASM_ECART, k, e);
}

// Lit, vérifie (empreinte) et charge un module. nullptr en cas d'échec (journal ERR).
[[nodiscard]] static struct wasm_module *charger(const struct service *s, enum wasm_crochet k, const char *fichier,
						 const char *sha256, int64_t instructions, int64_t pages,
						 const char *apply)
{
	struct erreur err;
	erreur_effacer(&err);
	char *chemin = fichier_chemin(s->chemin_config, fichier);
	char *octets = nullptr;
	size_t n = 0;
	struct wasm_module *m = nullptr;
	if (chemin == nullptr) {
		erreur_fixer(&err, 0, "mémoire épuisée");
	} else if (fichier_lire(chemin, WASM_FICHIER_MAX, &octets, &n, &err)) {
		if (!meme_empreinte(octets, n, sha256)) {
			erreur_fixer(&err, 0, "empreinte SHA-256 différente de celle de caster.yaml");
		} else {
			const struct wasm_bornes b = {.pages_max = (uint32_t)pages, .instructions = (uint32_t)instructions};
			m = wasm_charger(k, (const uint8_t *)octets, n, &b, &err);
		}
	}
	if (m == nullptr) {
		journal_ecrire(NIVEAU_ERR, "WASM: can't load %s %s%s%s: %s", wasm_nom_crochet(k), fichier,
			       apply != nullptr ? " for " : "", apply != nullptr ? apply : "", err.texte);
	} else {
		journal_ecrire(NIVEAU_INFO, "WASM: %s %s%s%s loaded (%zu bytes, %lld instructions, %lld pages)",
			       wasm_nom_crochet(k), fichier, apply != nullptr ? " for " : "", apply != nullptr ? apply : "",
			       n, (long long)instructions, (long long)pages);
	}
	fichier_liberer(octets, n);
	free(chemin);
	return m;
}

[[nodiscard]] static bool configure(const struct caster_config *cfg)
{
	return cfg->wasm_access_rule_file != nullptr || cfg->nb_wasm_rtcm_filter > 0;
}

// Contrôle préalable d'un module : fichier lisible, empreinte attendue, puis chargement réel dans
// un objet à part, libéré aussitôt (`moteur` : le moteur a démarré). Rien du service n'est
// touché : ni les modules servis, ni les compteurs, ni les événements d'erreur.
[[nodiscard]] static bool verifier(const struct service *s, enum wasm_crochet k, const char *fichier, const char *sha256,
				   int64_t instructions, int64_t pages, bool moteur)
{
	struct erreur err;
	erreur_effacer(&err);
	char *chemin = fichier_chemin(s->chemin_config, fichier);
	char *octets = nullptr;
	size_t n = 0;
	bool ok = false;
	if (chemin == nullptr) {
		erreur_fixer(&err, 0, "mémoire épuisée");
	} else if (fichier_lire(chemin, WASM_FICHIER_MAX, &octets, &n, &err)) {
		if (!meme_empreinte(octets, n, sha256)) {
			erreur_fixer(&err, 0, "empreinte SHA-256 différente de celle de caster.yaml");
		} else if (!moteur) {
			erreur_fixer(&err, 0, "moteur WebAssembly indisponible");
		} else {
			const struct wasm_bornes b = {.pages_max = (uint32_t)pages, .instructions = (uint32_t)instructions};
			struct wasm_module *m = wasm_charger(k, (const uint8_t *)octets, n, &b, &err);
			ok = m != nullptr;
			wasm_liberer(m);
		}
	}
	if (!ok) {
		journal_ecrire(NIVEAU_ERR, "Hub revision check: WASM %s %s refused: %s", wasm_nom_crochet(k), fichier,
			       err.texte);
	}
	fichier_liberer(octets, n);
	free(chemin);
	return ok;
}

void wasm_verifier(const struct service *s, const struct caster_config *cfg, bool *regle, bool *filtres)
{
	*regle = true;
	*filtres = true;
	if (!configure(cfg)) {
		return;
	}
	// Moteur démarré pour le contrôle s'il ne l'était pas (aucun module servi alors), et arrêté
	// ensuite : le service reste comme il était.
	bool etait = wasm_moteur_en_marche();
	bool moteur = wasm_moteur_demarrer();
	if (cfg->wasm_access_rule_file != nullptr) {
		*regle = verifier(s, WASM_REGLE, cfg->wasm_access_rule_file, cfg->wasm_access_rule_sha256,
				  cfg->wasm_access_rule_max_instructions, cfg->wasm_access_rule_max_memory_pages, moteur);
	}
	for (size_t k = 0; k < cfg->nb_wasm_rtcm_filter; k++) {
		const struct cfg_wasm_filtre *f = &cfg->wasm_rtcm_filter[k];
		if (!verifier(s, WASM_FILTRE, f->file, f->sha256, f->max_instructions, f->max_memory_pages, moteur)) {
			*filtres = false;
		}
	}
	if (!etait) {
		wasm_moteur_arreter();
	}
}

static void tout_liberer(struct wasm_service *w)
{
	wasm_liberer(w->regle);
	for (size_t k = 0; k < w->nb_filtres; k++) {
		wasm_liberer(w->filtres[k].m);
		free(w->filtres[k].apply);
	}
	free(w->filtres);
	free(w);
}

void wasm_service_liberer(struct service *s)
{
	if (s->wasm != nullptr) {
		tout_liberer(s->wasm);
		s->wasm = nullptr;
	}
	wasm_moteur_arreter();
}

void wasm_regler(struct service *s, struct bilan_rechargement *b)
{
	const struct caster_config *cfg = &s->cfg;
	s->wasm_generation++; // les bases relisent leur filtre (diffusion.c)
	if (!configure(cfg)) {
		if (s->wasm != nullptr) {
			journal_ecrire(NIVEAU_INFO, "WASM: no module configured any more");
		}
		wasm_service_liberer(s);
		return;
	}
	if (s->wasm == nullptr) {
		s->wasm = calloc(1, sizeof *s->wasm);
		if (s->wasm == nullptr) {
			journal_ecrire(NIVEAU_ERR, "WASM: can't load modules: out of memory");
			evenements_alerte(s, ALERTE_MEMOIRE, 1);
			if (b != nullptr) {
				b->wasm_regle_absente = cfg->wasm_access_rule_file != nullptr;
				b->wasm_filtre_absent = cfg->nb_wasm_rtcm_filter > 0;
			}
			return;
		}
	}
	struct wasm_service *w = s->wasm;
	w->regle_echecs = 0; // un rechargement rend sa chance à chaque module
	w->regle_ecartee = false;
	bool moteur = wasm_moteur_demarrer();
	if (!moteur) {
		journal_ecrire(NIVEAU_ERR, "WASM: can't start the WebAssembly engine");
	}
	// Règle d'accès.
	w->regle_configuree = cfg->wasm_access_rule_file != nullptr;
	if (w->regle_configuree) {
		struct wasm_module *m =
			moteur ? charger(s, WASM_REGLE, cfg->wasm_access_rule_file, cfg->wasm_access_rule_sha256,
					 cfg->wasm_access_rule_max_instructions, cfg->wasm_access_rule_max_memory_pages,
					 nullptr)
			       : nullptr;
		if (m != nullptr) {
			wasm_liberer(w->regle);
			w->regle = m;
		} else {
			if (b != nullptr) {
				b->wasm_regle_absente = true; // configurée, non chargée (précédente gardée ou non)
			}
			if (b != nullptr && w->regle != nullptr) {
				// Rechargement : le module précédent est gardé tel quel, comme un fichier gardé.
				journal_ecrire(NIVEAU_WARNING, "WASM: previous %s kept", wasm_nom_crochet(WASM_REGLE));
				bilan_garder(b, "wasm_regle");
			}
			erreur(s, WASM_REGLE, WASM_ERR_ABSENT, EVT_ABSENT, nullptr);
		}
	} else if (w->regle != nullptr) {
		wasm_liberer(w->regle);
		w->regle = nullptr;
	}
	// Filtres RTCM : un par élément ; un module qui ne se charge pas au rechargement est remplacé
	// par celui que la même base (`apply`) avait, s'il y en avait un.
	size_t nb = cfg->nb_wasm_rtcm_filter;
	struct wasm_filtre_actif *nouveaux = nullptr;
	if (nb > 0) {
		nouveaux = calloc(nb, sizeof *nouveaux);
		if (nouveaux == nullptr) {
			journal_ecrire(NIVEAU_ERR, "WASM: can't load rtcm filters: out of memory (previous ones kept)");
			evenements_alerte(s, ALERTE_MEMOIRE, 1);
			if (b != nullptr) {
				bilan_garder(b, "wasm_filtre");
				b->wasm_filtre_absent = true;
			}
			return;
		}
	}
	for (size_t k = 0; nouveaux != nullptr && k < nb; k++) {
		const struct cfg_wasm_filtre *f = &cfg->wasm_rtcm_filter[k];
		nouveaux[k].apply = strdup(f->apply);
		nouveaux[k].m = moteur && nouveaux[k].apply != nullptr
					? charger(s, WASM_FILTRE, f->file, f->sha256, f->max_instructions,
						  f->max_memory_pages, f->apply)
					: nullptr;
		if (nouveaux[k].m != nullptr) {
			continue;
		}
		if (b != nullptr) {
			b->wasm_filtre_absent = true; // configuré, non chargé (précédent gardé ou non)
		}
		for (size_t j = 0; j < w->nb_filtres; j++) {
			if (b != nullptr && w->filtres[j].m != nullptr && w->filtres[j].apply != nullptr &&
			    nouveaux[k].apply != nullptr && strcmp(w->filtres[j].apply, f->apply) == 0) {
				journal_ecrire(NIVEAU_WARNING, "WASM: previous %s for %s kept", wasm_nom_crochet(WASM_FILTRE),
					       f->apply);
				nouveaux[k].m = w->filtres[j].m;
				w->filtres[j].m = nullptr;
				bilan_garder(b, "wasm_filtre");
				break;
			}
		}
		erreur(s, WASM_FILTRE, WASM_ERR_ABSENT, EVT_ABSENT, f->apply);
	}
	for (size_t j = 0; j < w->nb_filtres; j++) {
		wasm_liberer(w->filtres[j].m);
		free(w->filtres[j].apply);
	}
	free(w->filtres);
	w->filtres = nouveaux;
	w->nb_filtres = nb;
}

[[nodiscard]] bool wasm_regle_refuse(struct connexion *c, const char *montage)
{
	struct service *s = c->service;
	struct wasm_service *w = s->wasm;
	if (w == nullptr || w->regle == nullptr || w->regle_ecartee) {
		return false; // pas de règle, module absent (erreur comptée au chargement) ou mis de côté : le cœur décide
	}
	char ip[INET6_ADDRSTRLEN] = "";
	evt_adresse_texte(&c->client, ip, sizeof ip);
	const char *compte = c->compte != nullptr ? c->compte : "";
	bool refus = false;
	enum wasm_erreur e = WASM_ERR_PIEGE;
	metriques_wasm_appel(&s->metriques, WASM_REGLE);
	if (!wasm_regle_appeler(w->regle, compte, strlen(compte), montage, strlen(montage), ip, strlen(ip), &refus, &e)) {
		erreur(s, WASM_REGLE, e, (int64_t)c->id, montage);
		echec(s, WASM_REGLE, e, &w->regle_echecs, &w->regle_ecartee, nullptr);
		return false;
	}
	w->regle_echecs = 0;
	if (refus) {
		char nom[EVT_MONTAGE_MAX * 4 + 1];
		journal_echapper(montage, strlen(montage), nom, sizeof nom);
		journal_ecrire(NIVEAU_INFO, "%s rover refused by the access rule module for %s", c->prefixe, nom);
		evenements_refus(s, c->id, &c->client, "rover", montage, c->compte,
				 c->compte != nullptr ? strlen(c->compte) : 0, "regle_wasm");
	}
	return refus;
}

[[nodiscard]] static struct wasm_filtre_actif *filtre_de(struct service *s, struct base_vivante *b)
{
	if (b->wasm_generation != s->wasm_generation) {
		b->wasm_generation = s->wasm_generation;
		b->wasm_filtre = nullptr;
		struct wasm_service *w = s->wasm;
		for (size_t k = 0; w != nullptr && !b->vbs && b->mountpoint != nullptr && k < w->nb_filtres; k++) {
			if (w->filtres[k].apply != nullptr && strcmp(w->filtres[k].apply, b->mountpoint) == 0) {
				b->wasm_filtre = &w->filtres[k];
				break;
			}
		}
	}
	return b->wasm_filtre;
}

[[nodiscard]] bool wasm_base_filtree(struct service *s, struct base_vivante *b)
{
	if (s->wasm == nullptr) {
		return false;
	}
	const struct wasm_filtre_actif *f = filtre_de(s, b);
	return f != nullptr && f->m != nullptr && !f->ecarte;
}

[[nodiscard]] bool wasm_filtrer(struct service *s, struct base_vivante *b, const struct rtcm_paquet *p,
				struct rtcm_paquet *q, unsigned char tampon[RTCM_TRAME_MAX])
{
	*q = *p;
	if (s->wasm == nullptr || p->genre != RTCM_TRAME) {
		return true; // hors trame, CRC faux : le paquet part tel quel, sans le module
	}
	struct wasm_filtre_actif *f = filtre_de(s, b);
	if (f == nullptr || f->m == nullptr || f->ecarte) {
		return true; // pas de filtre, module absent ou mis de côté : la trame d'origine part
	}
	metriques_wasm_appel(&s->metriques, WASM_FILTRE);
	size_t n = 0;
	enum wasm_erreur e = WASM_ERR_PIEGE;
	if (!wasm_filtre_appeler(f->m, p->octets, p->longueur, tampon, &n, &e)) {
		erreur(s, WASM_FILTRE, e, b->source != nullptr ? (int64_t)b->source->id : EVT_ABSENT, b->mountpoint);
		echec(s, WASM_FILTRE, e, &f->echecs, &f->ecarte, f->apply);
		metriques_wasm_trame(&s->metriques, MX_WASM_INCHANGEE);
		return true;
	}
	f->echecs = 0;
	if (n == 0) {
		metriques_wasm_trame(&s->metriques, MX_WASM_RETIREE);
		return false;
	}
	if (n == p->longueur && memcmp(tampon, p->octets, n) == 0) {
		metriques_wasm_trame(&s->metriques, MX_WASM_INCHANGEE);
		return true;
	}
	metriques_wasm_trame(&s->metriques, MX_WASM_CHANGEE);
	q->octets = tampon;
	q->longueur = n;
	q->type = n >= 8 ? ((unsigned int)tampon[3] << 4) | ((unsigned int)tampon[4] >> 4) : 0;
	return true;
}

void wasm_compteurs(const struct service *s, struct metriques_etat *e)
{
	const struct wasm_service *w = s->wasm;
	for (size_t k = 0; k < MX_WASM_CROCHETS; k++) {
		e->wasm_actifs[k] = 0;
		e->wasm_absents[k] = 0;
		e->wasm_ecartes[k] = 0;
	}
	if (w == nullptr) {
		return;
	}
	if (w->regle_configuree) {
		e->wasm_actifs[WASM_REGLE] = w->regle != nullptr && !w->regle_ecartee ? 1 : 0;
		e->wasm_absents[WASM_REGLE] = w->regle != nullptr ? 0 : 1;
		e->wasm_ecartes[WASM_REGLE] = w->regle != nullptr && w->regle_ecartee ? 1 : 0;
	}
	for (size_t k = 0; k < w->nb_filtres; k++) {
		if (w->filtres[k].m != nullptr && w->filtres[k].ecarte) {
			e->wasm_ecartes[WASM_FILTRE]++;
		} else if (w->filtres[k].m != nullptr) {
			e->wasm_actifs[WASM_FILTRE]++;
		} else {
			e->wasm_absents[WASM_FILTRE]++;
		}
	}
}
