// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Adaptateur du moteur WAMR (voir moteur.h). Repris de l'adaptateur du banc de choix
// (banc/wasm/hote/moteur_wamr.c, notre code), avec les contrôles que le banc a montrés
// nécessaires (docs/extensions/wasm-moteur.md § 3) : refus de tout import au chargement, plafond
// d'instructions remis avant chaque appel, mémoire plafonnée à l'instance, sortie relue dans les
// bornes et revérifiée.

#define _POSIX_C_SOURCE 200809L

#include "wasm/moteur.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wasm_export.h>

struct wasm_module {
	enum wasm_crochet crochet;
	struct wasm_bornes bornes;
	uint8_t *octets; // copie gardée tant que le module est chargé (WAMR la lit)
	wasm_module_t mod;
	// Instance : nulle si elle n'a pas pu être refaite après une erreur (mémoire).
	wasm_module_inst_t inst;
	wasm_exec_env_t env;
	wasm_function_inst_t f_tampon;
	wasm_function_inst_t f_appel;
	uint32_t tampon; // adresse du tampon d'échange dans la mémoire du module
	char exception[128]; // texte du moteur pour la dernière erreur d'appel
};

static bool demarre;

// Réservoir du moteur : toute la mémoire que WAMR demande pour lui (lecteur, module lu, instances,
// piles) passe par ces trois fonctions, qui comptent et refusent au-delà de WASM_RESERVOIR. Un
// module qui annonce des millions d'éléments fait échouer sa propre lecture (« allocate memory
// failed »), au lieu de faire grossir le caster : borne unique, quel que soit le champ en cause
// (fuzz, relecture de la PR 78). Les mémoires des modules (mmap du moteur) n'y passent pas : elles
// sont plafonnées par pages_max à l'instance. Un seul fil appelle le moteur (la boucle du caster).
typedef struct {
	alignas(max_align_t) size_t taille; // aligné comme malloc : le bloc rendu suit l'en-tête
} entete_reservoir;

static size_t reservoir_utilise;
static size_t reservoir_pic;

[[nodiscard]] static void *reservoir_prendre(unsigned int n)
{
	size_t total = sizeof(entete_reservoir) + (size_t)n;
	if ((size_t)n > WASM_RESERVOIR || reservoir_utilise > WASM_RESERVOIR - (size_t)n) {
		return nullptr;
	}
	entete_reservoir *e = malloc(total);
	if (e == nullptr) {
		return nullptr;
	}
	e->taille = n;
	reservoir_utilise += n;
	reservoir_pic = reservoir_utilise > reservoir_pic ? reservoir_utilise : reservoir_pic;
	return e + 1;
}

static void reservoir_rendre(void *p)
{
	if (p == nullptr) {
		return;
	}
	entete_reservoir *e = (entete_reservoir *)p - 1;
	reservoir_utilise -= e->taille;
	free(e);
}

[[nodiscard]] static void *reservoir_changer(void *p, unsigned int n)
{
	if (p == nullptr) {
		return reservoir_prendre(n);
	}
	entete_reservoir *e = (entete_reservoir *)p - 1;
	size_t avant = e->taille;
	if ((size_t)n > avant && ((size_t)n > WASM_RESERVOIR || reservoir_utilise - avant > WASM_RESERVOIR - (size_t)n)) {
		return nullptr; // le bloc d'origine reste valide, comme pour realloc
	}
	entete_reservoir *f = realloc(e, sizeof(entete_reservoir) + (size_t)n);
	if (f == nullptr) {
		return nullptr;
	}
	f->taille = n;
	reservoir_utilise = reservoir_utilise - avant + n;
	reservoir_pic = reservoir_utilise > reservoir_pic ? reservoir_utilise : reservoir_pic;
	return f + 1;
}

void wasm_moteur_memoire(size_t *utilise, size_t *pic)
{
	*utilise = reservoir_utilise;
	*pic = reservoir_pic;
}

[[nodiscard]] bool wasm_moteur_demarrer(void)
{
	if (demarre) {
		return true;
	}
	RuntimeInitArgs a;
	memset(&a, 0, sizeof a);
	a.mem_alloc_type = Alloc_With_Allocator;
	// Le moteur prend ses fonctions en `void *` (POSIX garantit la conversion, que ISO C ne
	// permet pas d'écrire en conversion directe : copie des octets du pointeur).
	void *(*prendre)(unsigned int) = reservoir_prendre;
	void *(*changer)(void *, unsigned int) = reservoir_changer;
	void (*rendre)(void *) = reservoir_rendre;
	static_assert(sizeof prendre == sizeof(void *), "pointeur de fonction de la taille d'un pointeur");
	memcpy(&a.mem_alloc_option.allocator.malloc_func, &prendre, sizeof(void *));
	memcpy(&a.mem_alloc_option.allocator.realloc_func, &changer, sizeof(void *));
	memcpy(&a.mem_alloc_option.allocator.free_func, &rendre, sizeof(void *));
	if (!wasm_runtime_full_init(&a)) {
		return false;
	}
	// Le moteur écrit ses messages sur la sortie standard : seuls les messages fatals passent ;
	// les erreurs arrivent au caster par les tampons d'erreur et les exceptions.
	wasm_runtime_set_log_level(WASM_LOG_LEVEL_FATAL);
	demarre = true;
	return true;
}

[[nodiscard]] bool wasm_moteur_en_marche(void)
{
	return demarre;
}

void wasm_moteur_arreter(void)
{
	if (demarre) {
		wasm_runtime_destroy();
		demarre = false;
	}
}

[[nodiscard]] const char *wasm_nom_erreur(enum wasm_erreur e)
{
	switch (e) {
	case WASM_ERR_PIEGE:
		return "piege";
	case WASM_ERR_PLAFOND:
		return "plafond_instructions";
	case WASM_ERR_SORTIE:
		return "sortie_refusee";
	case WASM_ERR_ENTREE:
		return "entree_trop_longue";
	case WASM_ERR_ABSENT:
		return "module_absent";
	case WASM_ERR_MEMOIRE:
		return "memoire";
	case WASM_ERREURS:
		break;
	}
	return "piege";
}

[[nodiscard]] const char *wasm_nom_crochet(enum wasm_crochet c)
{
	return c == WASM_REGLE ? "regle_acces" : "filtre_rtcm";
}

// ---------------------------------------------------------------------------------------------
// Examen du binaire (avant le moteur)

// Entier LEB128 non signé de 32 bits au plus (5 octets).
[[nodiscard]] static bool leb_u32(const uint8_t *o, size_t n, size_t *pos, uint32_t *v)
{
	uint32_t r = 0;
	for (unsigned int k = 0; k < 5; k++) {
		if (*pos >= n) {
			return false;
		}
		uint8_t b = o[(*pos)++];
		if (k == 4 && (b & 0xF0) != 0) {
			return false;
		}
		r |= (uint32_t)(b & 0x7F) << (7 * k);
		if ((b & 0x80) == 0) {
			*v = r;
			return true;
		}
	}
	return false;
}

// Limites d'une mémoire ou d'une table : seules les formes 0 (minimum) et 1 (minimum, maximum)
// sont admises (pas de mémoire partagée ni de mémoire 64 bits).
[[nodiscard]] static bool limites(const uint8_t *o, size_t fin, size_t *pos, uint32_t *min)
{
	uint32_t drapeaux;
	uint32_t max;
	if (!leb_u32(o, fin, pos, &drapeaux) || drapeaux > 1 || !leb_u32(o, fin, pos, min)) {
		return false;
	}
	return drapeaux == 0 || leb_u32(o, fin, pos, &max);
}

// Section du code (à partir de `pos`, fin `fin`) : nombre de fonctions au plus la taille de la
// section, et WASM_LOCALES_MAX variables locales au plus par fonction (le lecteur du moteur
// réserve un octet par variable déclarée avant de lire le corps : fuzz_wasm_charger, 2 Gio
// demandés par une fonction de quelques octets).
[[nodiscard]] static bool locales(const uint8_t *o, size_t fin, size_t pos, uint32_t taille, struct erreur *err)
{
	uint32_t nb;
	if (!leb_u32(o, fin, &pos, &nb) || nb > taille) {
		erreur_fixer(err, 0, "section du code : nombre de fonctions illisible ou plus grand que la section");
		return false;
	}
	for (uint32_t k = 0; k < nb; k++) {
		uint32_t corps;
		uint32_t groupes;
		if (!leb_u32(o, fin, &pos, &corps) || corps > fin - pos) {
			erreur_fixer(err, 0, "section du code illisible");
			return false;
		}
		size_t fin_corps = pos + corps;
		if (!leb_u32(o, fin_corps, &pos, &groupes)) {
			erreur_fixer(err, 0, "section du code illisible");
			return false;
		}
		uint64_t total = 0;
		for (uint32_t g = 0; g < groupes; g++) {
			uint32_t c;
			if (!leb_u32(o, fin_corps, &pos, &c) || pos >= fin_corps) {
				erreur_fixer(err, 0, "section du code illisible");
				return false;
			}
			pos++; // type, vérifié par le moteur
			total += c;
			if (total > WASM_LOCALES_MAX) {
				erreur_fixer(err, 0, "fonction refusée : plus de %d variables locales", WASM_LOCALES_MAX);
				return false;
			}
		}
		pos = fin_corps;
	}
	return true;
}

// Exports : liste fermée. Seules les fonctions attendues des deux points d'accroche et la mémoire
// (« memory ») sont admises. Le moteur appelle de lui-même, à l'instance et sans plafond
// d'instructions, certaines fonctions exportées sous des noms connus (__wasm_call_ctors,
// __post_instantiate, _initialize) : une boucle y bloquerait le caster au chargement. Tout autre
// export est refusé, plutôt qu'une liste de noms interdits qui suivrait les versions du moteur.
[[nodiscard]] static bool exports(const uint8_t *o, size_t fin, size_t pos, uint32_t taille, struct erreur *err)
{
	static const char *const FONCTIONS[] = {"regle_tampon", "acces", "filtre_tampon", "filtre"};
	uint32_t nb;
	if (!leb_u32(o, fin, &pos, &nb) || nb > taille) {
		erreur_fixer(err, 0, "section 7 : nombre d'éléments illisible ou plus grand que la section");
		return false;
	}
	for (uint32_t k = 0; k < nb; k++) {
		uint32_t l;
		uint32_t indice;
		if (!leb_u32(o, fin, &pos, &l) || l > fin - pos || fin - pos - l < 1) {
			erreur_fixer(err, 0, "section des exports illisible");
			return false;
		}
		const uint8_t *nom = o + pos;
		pos += l;
		uint8_t sorte = o[pos++];
		if (!leb_u32(o, fin, &pos, &indice)) {
			erreur_fixer(err, 0, "section des exports illisible");
			return false;
		}
		bool admis = false;
		if (sorte == 0) {
			for (size_t f = 0; f < sizeof FONCTIONS / sizeof FONCTIONS[0]; f++) {
				admis = admis || (strlen(FONCTIONS[f]) == l && memcmp(FONCTIONS[f], nom, l) == 0);
			}
		} else if (sorte == 2) {
			admis = l == 6 && memcmp("memory", nom, 6) == 0;
		}
		if (!admis) {
			char texte[48];
			size_t m = 0;
			for (uint32_t c = 0; c < l && m + 1 < sizeof texte; c++) {
				char lettre = '?';
				if (nom[c] >= 0x20 && nom[c] < 0x7F) {
					lettre = (char)nom[c];
				}
				texte[m++] = lettre;
			}
			texte[m] = '\0';
			erreur_fixer(err, 0, "module refusé : export « %s » hors de la liste (fonctions %s, mémoire memory)",
				     texte, "regle_tampon, acces, filtre_tampon, filtre");
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool wasm_examiner(const uint8_t *o, size_t n, uint32_t pages_max, struct erreur *err)
{
	static const uint8_t ENTETE[8] = {0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00};
	erreur_effacer(err);
	if (n > WASM_FICHIER_MAX) {
		erreur_fixer(err, 0, "module trop gros (%d octets au plus)", WASM_FICHIER_MAX);
		return false;
	}
	if (n < sizeof ENTETE || memcmp(o, ENTETE, sizeof ENTETE) != 0) {
		erreur_fixer(err, 0, "pas un module WebAssembly (version 1)");
		return false;
	}
	size_t pos = sizeof ENTETE;
	while (pos < n) {
		uint8_t id = o[pos++];
		uint32_t taille;
		if (!leb_u32(o, n, &pos, &taille) || taille > n - pos) {
			erreur_fixer(err, 0, "section coupée");
			return false;
		}
		size_t fin = pos + taille;
		uint32_t nb = 0;
		switch (id) {
		case 2: // imports
			if (!leb_u32(o, fin, &pos, &nb) || nb != 0) {
				erreur_fixer(err, 0, "module refusé : il demande des imports (le caster n'en donne aucun)");
				return false;
			}
			break;
		case 4: // tables
			if (!leb_u32(o, fin, &pos, &nb)) {
				erreur_fixer(err, 0, "section des tables illisible");
				return false;
			}
			for (uint32_t k = 0; k < nb; k++) {
				uint32_t min;
				if (pos >= fin) {
					erreur_fixer(err, 0, "section des tables illisible");
					return false;
				}
				pos++; // type des éléments, vérifié par le moteur
				if (!limites(o, fin, &pos, &min) || min > WASM_TABLE_MAX) {
					erreur_fixer(err, 0, "table refusée (%d éléments au départ au plus)", WASM_TABLE_MAX);
					return false;
				}
			}
			break;
		case 5: // mémoires
			if (!leb_u32(o, fin, &pos, &nb) || nb > 1) {
				erreur_fixer(err, 0, "module refusé : une mémoire au plus");
				return false;
			}
			if (nb == 1) {
				uint32_t min;
				if (!limites(o, fin, &pos, &min)) {
					erreur_fixer(err, 0, "mémoire refusée (partagée, 64 bits ou illisible)");
					return false;
				}
				if (min == 0) {
					// Le tampon d'échange doit exister dès l'instance (et le moteur calcule alors des
					// adresses à partir d'un pointeur nul : fuzz_wasm_charger).
					erreur_fixer(err, 0, "mémoire de départ vide (une page au moins)");
					return false;
				}
				if (min > pages_max) {
					erreur_fixer(err, 0, "mémoire de départ de %u pages, plafond de %u", (unsigned int)min,
						     (unsigned int)pages_max);
					return false;
				}
			}
			break;
		case 8: // fonction de démarrage : elle tournerait au chargement, hors du plafond d'un appel
			erreur_fixer(err, 0, "module refusé : fonction de démarrage");
			return false;
		case 10: // code : variables locales de chaque fonction, bornées
			if (!locales(o, fin, pos, taille, err)) {
				return false;
			}
			break;
		case 7: // exports : liste fermée
			if (!exports(o, fin, pos, taille, err)) {
				return false;
			}
			break;
		case 1:  // types
		case 3:  // fonctions
		case 6:  // globales
		case 9:  // éléments
		case 11: // données
			// Nombre d'éléments annoncé : un octet chacun au moins. Le lecteur du moteur réserve la
			// place de tous avant de les lire (fuzz_wasm_charger : 2 Gio demandés pour une section
			// des données de quelques octets).
			if (!leb_u32(o, fin, &pos, &nb) || nb > taille) {
				erreur_fixer(err, 0, "section %u : nombre d'éléments illisible ou plus grand que la section",
					     (unsigned int)id);
				return false;
			}
			break;
		case 12: // nombre de segments de données (comparé ensuite par le moteur à la section 11)
			if (!leb_u32(o, fin, &pos, &nb) || nb > n) {
				erreur_fixer(err, 0, "nombre de segments de données illisible ou trop grand");
				return false;
			}
			break;
		default:
			break; // le reste est validé par le lecteur du moteur
		}
		pos = fin;
	}
	return true;
}

// ---------------------------------------------------------------------------------------------
// Instance

// Fonction exportée `nom` de signature (i32 × nb_args) -> i32, ou nullptr.
[[nodiscard]] static wasm_function_inst_t fonction(wasm_module_inst_t inst, const char *nom, uint32_t nb_args)
{
	wasm_function_inst_t f = wasm_runtime_lookup_function(inst, nom);
	if (f == nullptr || wasm_func_get_param_count(f, inst) != nb_args || wasm_func_get_result_count(f, inst) != 1) {
		return nullptr;
	}
	wasm_valkind_t types[3] = {};
	wasm_valkind_t resultat = 0;
	wasm_func_get_param_types(f, inst, types);
	wasm_func_get_result_types(f, inst, &resultat);
	for (uint32_t k = 0; k < nb_args; k++) {
		if (types[k] != WASM_I32) {
			return nullptr;
		}
	}
	return resultat == WASM_I32 ? f : nullptr;
}

static void detruire_instance(struct wasm_module *m)
{
	if (m->env != nullptr) {
		wasm_runtime_destroy_exec_env(m->env);
	}
	if (m->inst != nullptr) {
		wasm_runtime_deinstantiate(m->inst);
	}
	m->env = nullptr;
	m->inst = nullptr;
	m->f_tampon = nullptr;
	m->f_appel = nullptr;
}

// Appel borné : plafond remis avant l'appel. Après un piège ou un plafond atteint, l'instance
// est défaite ; elle est refaite (état neuf) avant l'appel suivant, par prete().
[[nodiscard]] static bool appeler(struct wasm_module *m, wasm_function_inst_t f, uint32_t nb_args,
				  const int32_t *args, int32_t *resultat, enum wasm_erreur *e)
{
	wasm_val_t a[3];
	wasm_val_t r[1];
	for (uint32_t k = 0; k < nb_args && k < 3; k++) {
		a[k].kind = WASM_I32;
		a[k].of.i32 = args[k];
	}
	r[0].kind = WASM_I32;
	r[0].of.i32 = 0;
	wasm_runtime_set_instruction_count_limit(m->env, (int)m->bornes.instructions);
	if (!wasm_runtime_call_wasm_a(m->env, f, 1, r, nb_args, a)) {
		const char *x = wasm_runtime_get_exception(m->inst);
		*e = x != nullptr && strstr(x, "instruction limit exceeded") != nullptr ? WASM_ERR_PLAFOND : WASM_ERR_PIEGE;
		(void)snprintf(m->exception, sizeof m->exception, "%s", x != nullptr ? x : "");
		wasm_runtime_clear_exception(m->inst);
		detruire_instance(m);
		return false;
	}
	*resultat = r[0].of.i32;
	return true;
}

// Adresse dans le caster de [tampon, tampon + n) dans la mémoire du module, ou nullptr. Relue à
// chaque fois : la mémoire du module peut avoir grandi (et changé de place) depuis.
[[nodiscard]] static uint8_t *adresse(struct wasm_module *m, uint32_t n)
{
	if (!wasm_runtime_validate_app_addr(m->inst, m->tampon, n)) {
		wasm_runtime_clear_exception(m->inst);
		return nullptr;
	}
	return wasm_runtime_addr_app_to_native(m->inst, m->tampon);
}

// Instance neuve. En cas d'échec, `err` dit pourquoi et *cause donne la raison de la liste
// fermée : piège ou plafond de `*_tampon`, mémoire sinon (instance, environnement d'exécution).
[[nodiscard]] static bool instancier(struct wasm_module *m, struct erreur *err, enum wasm_erreur *cause)
{
	*cause = WASM_ERR_MEMOIRE;
	InstantiationArgs a;
	memset(&a, 0, sizeof a);
	a.default_stack_size = WASM_PILE;
	a.host_managed_heap_size = 0;
	a.max_memory_pages = m->bornes.pages_max;
	char e[128] = "";
	m->inst = wasm_runtime_instantiate_ex(m->mod, &a, e, sizeof e);
	if (m->inst == nullptr) {
		erreur_fixer(err, 0, "instance impossible : %s", e);
		return false;
	}
	// Le moteur prend la mémoire de départ du module si elle dépasse le plafond (wasm_examiner l'a
	// déjà refusée) : vérifié encore ici.
	wasm_memory_inst_t mem = wasm_runtime_get_default_memory(m->inst);
	if (mem == nullptr || wasm_memory_get_cur_page_count(mem) > m->bornes.pages_max) {
		erreur_fixer(err, 0, mem == nullptr ? "module sans mémoire" : "mémoire au-delà du plafond");
		detruire_instance(m);
		return false;
	}
	bool regle = m->crochet == WASM_REGLE;
	m->f_tampon = fonction(m->inst, regle ? "regle_tampon" : "filtre_tampon", 0);
	m->f_appel = fonction(m->inst, regle ? "acces" : "filtre", regle ? 3 : 1);
	if (m->f_tampon == nullptr || m->f_appel == nullptr) {
		erreur_fixer(err, 0, "exportations attendues absentes ou de mauvaise forme : %s",
			     regle ? "regle_tampon () -> i32, acces (i32, i32, i32) -> i32"
				   : "filtre_tampon () -> i32, filtre (i32) -> i32");
		detruire_instance(m);
		return false;
	}
	m->env = wasm_runtime_create_exec_env(m->inst, WASM_PILE);
	if (m->env == nullptr) {
		erreur_fixer(err, 0, "environnement d'exécution impossible (mémoire)");
		detruire_instance(m);
		return false;
	}
	int32_t t;
	wasm_function_inst_t ft = m->f_tampon;
	// Sans refaire l'instance en cas d'erreur (pas de récursion) : une erreur ici est un refus.
	if (!appeler(m, ft, 0, nullptr, &t, cause)) {
		erreur_fixer(err, 0, "« %s » arrêtée (%s)", regle ? "regle_tampon" : "filtre_tampon", m->exception);
		return false;
	}
	m->tampon = (uint32_t)t;
	if (adresse(m, WASM_TAMPON) == nullptr) {
		erreur_fixer(err, 0, "tampon d'échange hors de la mémoire du module (%d octets attendus)", WASM_TAMPON);
		*cause = WASM_ERR_SORTIE;
		detruire_instance(m);
		return false;
	}
	return true;
}

[[nodiscard]] struct wasm_module *wasm_charger(enum wasm_crochet crochet, const uint8_t *octets, size_t n,
					       const struct wasm_bornes *bornes, struct erreur *err)
{
	if (!wasm_examiner(octets, n, bornes->pages_max, err)) {
		return nullptr;
	}
	if (!demarre) {
		erreur_fixer(err, 0, "moteur WebAssembly non démarré");
		return nullptr;
	}
	struct wasm_module *m = calloc(1, sizeof *m);
	if (m != nullptr) {
		m->octets = malloc(n);
	}
	if (m == nullptr || m->octets == nullptr) {
		free(m);
		erreur_fixer(err, 0, "mémoire épuisée");
		return nullptr;
	}
	memcpy(m->octets, octets, n);
	m->crochet = crochet;
	m->bornes = *bornes;
	char e[128] = "";
	m->mod = wasm_runtime_load(m->octets, (uint32_t)n, e, sizeof e);
	if (m->mod == nullptr) {
		erreur_fixer(err, 0, "module refusé par le lecteur : %s", e);
		free(m->octets);
		free(m);
		return nullptr;
	}
	// Déjà vu par wasm_examiner ; redemandé au moteur, qui a lu tout le module.
	if (wasm_runtime_get_import_count(m->mod) != 0) {
		erreur_fixer(err, 0, "module refusé : il demande des imports (le caster n'en donne aucun)");
		wasm_liberer(m);
		return nullptr;
	}
	enum wasm_erreur cause;
	if (!instancier(m, err, &cause)) {
		wasm_liberer(m);
		return nullptr;
	}
	return m;
}

void wasm_liberer(struct wasm_module *m)
{
	if (m == nullptr) {
		return;
	}
	detruire_instance(m);
	wasm_runtime_unload(m->mod);
	free(m->octets);
	free(m);
}

// Instance prête : refaite si un piège ou un plafond l'a défaite à l'appel précédent.
[[nodiscard]] static bool prete(struct wasm_module *m, enum wasm_erreur *e)
{
	struct erreur ignoree;
	if (m->inst == nullptr && !instancier(m, &ignoree, e)) {
		return false; // *e : piège ou plafond de *_tampon, mémoire sinon
	}
	return true;
}

[[nodiscard]] bool wasm_regle_appeler(struct wasm_module *m, const char *compte, size_t lc, const char *montage,
				      size_t lm, const char *adr, size_t li, bool *refus, enum wasm_erreur *e)
{
	*refus = false;
	if (m->crochet != WASM_REGLE) {
		*e = WASM_ERR_ABSENT;
		return false;
	}
	if (lc > WASM_TAMPON || lm > WASM_TAMPON - lc || li > WASM_TAMPON - lc - lm) {
		*e = WASM_ERR_ENTREE;
		return false;
	}
	if (!prete(m, e)) {
		return false;
	}
	uint8_t *p = adresse(m, WASM_TAMPON);
	if (p == nullptr) {
		*e = WASM_ERR_PIEGE; // ne peut pas arriver : une mémoire ne rétrécit pas
		return false;
	}
	if (lc > 0) {
		memcpy(p, compte, lc);
	}
	if (lm > 0) {
		memcpy(p + lc, montage, lm);
	}
	if (li > 0) {
		memcpy(p + lc + lm, adr, li);
	}
	const int32_t args[3] = {(int32_t)lc, (int32_t)lm, (int32_t)li};
	int32_t r;
	if (!appeler(m, m->f_appel, 3, args, &r, e)) {
		return false;
	}
	if (r != 0 && r != 1) {
		*e = WASM_ERR_SORTIE;
		return false;
	}
	*refus = r == 0;
	return true;
}

[[nodiscard]] bool wasm_trame_valide(const uint8_t *t, size_t n)
{
	if (n < 6 || n > RTCM_TRAME_MAX || t[0] != RTCM_PREAMBULE || (t[1] & 0xFC) != 0) {
		return false;
	}
	size_t longueur = ((size_t)(t[1] & 0x03) << 8) | t[2];
	if (longueur + 6 != n) {
		return false;
	}
	uint32_t lu = ((uint32_t)t[n - 3] << 16) | ((uint32_t)t[n - 2] << 8) | t[n - 1];
	return rtcm_crc24q(t, n - 3) == lu;
}

[[nodiscard]] bool wasm_filtre_appeler(struct wasm_module *m, const uint8_t *trame, size_t n,
				       uint8_t sortie[RTCM_TRAME_MAX], size_t *ns, enum wasm_erreur *e)
{
	*ns = 0;
	if (m->crochet != WASM_FILTRE) {
		*e = WASM_ERR_ABSENT;
		return false;
	}
	if (n == 0 || n > RTCM_TRAME_MAX) {
		*e = WASM_ERR_ENTREE;
		return false;
	}
	if (!prete(m, e)) {
		return false;
	}
	uint8_t *p = adresse(m, WASM_TAMPON);
	if (p == nullptr) {
		*e = WASM_ERR_PIEGE;
		return false;
	}
	memcpy(p, trame, n);
	const int32_t args[1] = {(int32_t)n};
	int32_t r;
	if (!appeler(m, m->f_appel, 1, args, &r, e)) {
		return false;
	}
	if (r == 0) {
		return true; // trame retirée
	}
	if (r < 6 || r > RTCM_TRAME_MAX) {
		*e = WASM_ERR_SORTIE;
		return false;
	}
	// Relue dans les bornes (adresse revalidée : la mémoire a pu grandir pendant l'appel).
	p = adresse(m, (uint32_t)r);
	if (p == nullptr) {
		*e = WASM_ERR_SORTIE;
		return false;
	}
	memcpy(sortie, p, (size_t)r);
	if (!wasm_trame_valide(sortie, (size_t)r)) {
		*e = WASM_ERR_SORTIE;
		return false;
	}
	*ns = (size_t)r;
	return true;
}
