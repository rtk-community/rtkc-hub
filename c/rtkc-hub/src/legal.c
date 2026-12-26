/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Textes légaux : modèles, cases, remplissage et contrôles (voir legal.h).
 *
 * Les modèles aident à ne rien oublier ; ils ne remplacent pas l'avis d'un juriste (la page le
 * dit). Ils ne décrivent que ce que le hub fait par défaut : conservation plafonnée (case
 * automatique), aucun traceur, et un seul cookie, celui de la session d'un compte connecté
 * (MH_LEGAL_COOKIE, le même nom que MH_SESSION_COOKIE de comptes.h : test_legal le vérifie ;
 * HttpOnly, SameSite=Strict, un an au plus, effacé à la déconnexion ; essai_legal le confronte aux
 * en-têtes de la connexion).
 */
#include <stdint.h>
#include <string.h>

#include "legal.h"

static const mh_legal_option FORMES[] = {
    {"association", "association loi 1901", "non-profit association (French law of 1901)"},
    {"entreprise", "entreprise", "company"},
    {"collectivite", "collectivité territoriale", "local authority"},
    {"particulier", "particulier", "private individual"},
    {nullptr, nullptr, nullptr},
};

const mh_legal_case mh_legal_cases[] = {
    {"organisation", "Nom de l’organisation", "Organisation name", "Tel qu’il apparaît dans les statuts.",
     "As written in the articles of association.", MH_LEGAL_LIBRE, nullptr, nullptr, nullptr},
    {"forme_juridique", "Forme juridique", "Legal form", nullptr, nullptr, MH_LEGAL_CHOIX, FORMES, nullptr, nullptr},
    {"siege", "Adresse du siège", "Registered address", nullptr, nullptr, MH_LEGAL_LIBRE, nullptr, nullptr, nullptr},
    {"identification", "Numéro d’identification (SIREN, RNA…)", "Registration number (SIREN, RNA…)",
     "Écrire « aucun » si vous n’en avez pas.", "Write “none” if you have none.", MH_LEGAL_LIBRE, nullptr, nullptr, nullptr},
    {"responsable", "Responsable de la publication", "Publication manager", "Une personne, avec son rôle.",
     "A person, with their role.", MH_LEGAL_LIBRE, nullptr, nullptr, nullptr},
    {"contact", "Adresse de contact", "Contact address", "Une adresse de courriel lue par l’organisation.",
     "An e-mail address read by the organisation.", MH_LEGAL_LIBRE, nullptr, nullptr, nullptr},
    {"hebergeur", "Hébergeur du hub", "Hub hosting provider", "Nom et adresse de l’hébergeur.",
     "Name and address of the hosting provider.", MH_LEGAL_LIBRE, nullptr, nullptr, nullptr},
    /* Facultative : la désignation d'un délégué n'est obligatoire que pour certains organismes (RGPD,
     * art. 37) ; vide, les textes disent « non désigné ». */
    {"dpo", "Délégué à la protection des données", "Data protection officer",
     "Facultatif : son nom et son adresse ; vide, les textes disent « non désigné ».",
     "Optional: their name and address; empty, the texts say “not appointed”.", MH_LEGAL_LIBRE, nullptr,
     "non désigné", "not appointed"},
    {"juridiction", "Tribunal compétent", "Competent court", "Par exemple : tribunal judiciaire de Nantes.",
     "For example: Nantes judicial court.", MH_LEGAL_LIBRE, nullptr, nullptr, nullptr},
    {"licence", "Licence des corrections", "Licence of the corrections",
     "Licence sous laquelle les données de correction sont diffusées (par exemple : ODbL 1.0).",
     "Licence under which correction data is distributed (for example: ODbL 1.0).", MH_LEGAL_LIBRE, nullptr, nullptr, nullptr},
    {"conservation_jours", "Durée de conservation (jours)", "Retention period (days)",
     "Remplie par le hub : réglage Statistiques › Conservation.",
     "Filled in by the hub: Statistics › Retention setting.", MH_LEGAL_AUTO, nullptr, nullptr, nullptr},
    {"nom_du_hub", "Nom du hub", "Hub name", "Rempli par le hub : nom réglé dans Système › Pages publiques (titre affiché).",
     "Filled in by the hub: name set in System › Public pages (displayed title).", MH_LEGAL_AUTO, nullptr, nullptr, nullptr},
};
const size_t mh_legal_cases_n = sizeof mh_legal_cases / sizeof mh_legal_cases[0];

#define AVIS_FR "\n\n*Ce texte part d’un modèle ; il ne remplace pas l’avis d’un juriste.*\n"
#define AVIS_EN "\n\n*This text starts from a template; it does not replace legal advice.*\n"

const mh_legal_doc mh_legal_docs[] = {
    {"mentions", "Mentions légales", "Legal notice",
     "# Mentions légales\n\n"
     "Le site et le service de corrections {{nom_du_hub}} sont édités par {{organisation}}, "
     "{{forme_juridique}}, dont le siège est situé {{siege}}, identifiée sous le numéro {{identification}}.\n\n"
     "Responsable de la publication : {{responsable}}. Contact : {{contact}}.\n\n"
     "Le service est hébergé par {{hebergeur}}. Délégué à la protection des données : {{dpo}}." AVIS_FR,
     "# Legal notice\n\n"
     "The {{nom_du_hub}} website and correction service are published by {{organisation}}, "
     "{{forme_juridique}}, registered at {{siege}}, registration number {{identification}}.\n\n"
     "Publication manager: {{responsable}}. Contact: {{contact}}.\n\n"
     "The service is hosted by {{hebergeur}}. Data protection officer: {{dpo}}." AVIS_EN},
    {"conditions", "Conditions d’utilisation", "Terms of use",
     "# Conditions d’utilisation\n\n"
     "{{organisation}} met à disposition un service de corrections GNSS en temps réel (NTRIP). "
     "Le service est fourni sans garantie de disponibilité ni de précision : chaque utilisateur vérifie "
     "les positions qu’il obtient avant de s’en servir.\n\n"
     "Un compte est personnel. Son titulaire garde son mot de passe secret et signale sans délai tout "
     "usage qu’il n’a pas fait, à {{contact}}.\n\n"
     "Un usage qui gêne le service (connexions en rafale, revente non prévue par la licence des "
     "corrections) peut entraîner la fermeture du compte.\n\n"
     "Ces conditions relèvent du droit français ; tout litige est porté devant le {{juridiction}}." AVIS_FR,
     "# Terms of use\n\n"
     "{{organisation}} provides a real-time GNSS correction service (NTRIP). The service is provided "
     "without any guarantee of availability or accuracy: every user checks the positions they obtain "
     "before relying on them.\n\n"
     "An account is personal. Its holder keeps their password secret and reports without delay any use "
     "they did not make, to {{contact}}.\n\n"
     "Use that disrupts the service (bursts of connections, resale not allowed by the correction "
     "licence) may lead to the account being closed.\n\n"
     "These terms are governed by French law; any dispute is brought before the {{juridiction}}." AVIS_EN},
    {"confidentialite", "Politique de confidentialité", "Privacy policy",
     "# Politique de confidentialité\n\n"
     "Responsable du traitement : {{organisation}}, {{siege}}. Contact : {{contact}}. "
     "Délégué à la protection des données : {{dpo}}.\n\n"
     "## Ce qui est traité\n\n"
     "- les comptes : nom, adresse de courriel, rôle ;\n"
     "- les connexions au service : adresse IP, point de montage, heure, durée et volume ;\n"
     "- la position envoyée par un rover pendant sa session, utilisée pour lui choisir ses corrections.\n\n"
     "## Combien de temps\n\n"
     "Ces données sont gardées au plus {{conservation_jours}} jours, puis effacées automatiquement. "
     "Par défaut, la position d’un rover n’est utilisée qu’en direct ; une conservation plus longue est "
     "un réglage de l’administrateur, désactivé par défaut, qui doit alors être indiqué ici.\n\n"
     "## Vos droits\n\n"
     "Vous pouvez demander l’accès, la rectification ou l’effacement de vos données à {{contact}}, et "
     "saisir la CNIL. Les données sont hébergées par {{hebergeur}}." AVIS_FR,
     "# Privacy policy\n\n"
     "Data controller: {{organisation}}, {{siege}}. Contact: {{contact}}. "
     "Data protection officer: {{dpo}}.\n\n"
     "## What is processed\n\n"
     "- accounts: name, e-mail address, role;\n"
     "- connections to the service: IP address, mountpoint, time, duration and volume;\n"
     "- the position sent by a rover during its session, used to choose its corrections.\n\n"
     "## How long\n\n"
     "This data is kept for at most {{conservation_jours}} days, then erased automatically. "
     "By default, a rover position is only used live; longer retention is an administrator setting, "
     "off by default, which must then be stated here.\n\n"
     "## Your rights\n\n"
     "You may ask {{contact}} for access to, correction or erasure of your data, and complain to the "
     "French data protection authority (CNIL). The data is hosted by {{hebergeur}}." AVIS_EN},
    {"licence", "Licence des corrections", "Licence of the corrections",
     "# Licence des corrections\n\n"
     "Les données de correction diffusées par {{organisation}} sont mises à disposition sous la licence "
     "{{licence}}. Toute réutilisation respecte cette licence et cite la source : {{organisation}}." AVIS_FR,
     "# Licence of the corrections\n\n"
     "Correction data distributed by {{organisation}} is made available under the {{licence}} licence. "
     "Any reuse follows this licence and credits the source: {{organisation}}." AVIS_EN},
    {"cookies", "Cookies et traceurs", "Cookies and trackers",
     "# Cookies et traceurs\n\n"
     "{{nom_du_hub}} n’utilise aucun traceur ni aucune mesure d’audience, et ne pose aucun cookie aux "
     "visiteurs sans compte.\n\n"
     "À la connexion d’un compte (et au changement de son mot de passe), le hub pose un seul cookie, "
     "strictement nécessaire au service et donc dispensé de consentement :\n\n"
     "- nom : `" MH_LEGAL_COOKIE "` ;\n"
     "- but : garder la session du compte ouverte ; il ne contient qu’un identifiant de session tiré "
     "au hasard ;\n"
     "- durée : un an au plus ; il est effacé à la déconnexion et quand le compte ferme toutes ses "
     "sessions ;\n"
     "- il n’est lisible que par le serveur (HttpOnly) et n’est jamais envoyé à un autre site "
     "(SameSite=Strict).\n\n"
     "L’application garde aussi une clé de session dans l’onglet du navigateur (stockage de session), "
     "effacée à la déconnexion ou à la fermeture de l’onglet. Vos choix d’affichage (langue, thème, "
     "taille du texte) restent dans votre navigateur et ne sont pas envoyés au serveur." AVIS_FR,
     "# Cookies and trackers\n\n"
     "{{nom_du_hub}} uses no tracker and no audience measurement, and sets no cookie for visitors "
     "without an account.\n\n"
     "When an account signs in (and when its password is changed), the hub sets a single cookie, "
     "strictly necessary for the service and therefore exempt from consent:\n\n"
     "- name: `" MH_LEGAL_COOKIE "`;\n"
     "- purpose: keep the account's session open; it only holds a random session identifier;\n"
     "- lifetime: one year at most; it is erased on sign out and when the account closes all its "
     "sessions;\n"
     "- it can only be read by the server (HttpOnly) and is never sent to another site "
     "(SameSite=Strict).\n\n"
     "The application also keeps a session key in the browser tab (session storage), removed on sign "
     "out or when the tab is closed. Your display choices (language, theme, text size) stay in your "
     "browser and are not sent to the server." AVIS_EN},
};
const size_t mh_legal_docs_n = sizeof mh_legal_docs / sizeof mh_legal_docs[0];

static bool egal(const char *a, const char *s, size_t n)
{
	return strlen(a) == n && !memcmp(a, s, n);
}

const mh_legal_case *mh_legal_case_trouver(const char *cle, size_t n)
{
	for (size_t i = 0; i < mh_legal_cases_n; i++)
		if (egal(mh_legal_cases[i].cle, cle, n))
			return &mh_legal_cases[i];
	return nullptr;
}

const mh_legal_doc *mh_legal_doc_trouver(const char *genre, size_t n)
{
	for (size_t i = 0; i < mh_legal_docs_n; i++)
		if (egal(mh_legal_docs[i].genre, genre, n))
			return &mh_legal_docs[i];
	return nullptr;
}

const char *mh_legal_modele(const mh_legal_doc *d, const char *langue)
{
	if (!d || !langue)
		return nullptr;
	return !strcmp(langue, "fr") ? d->modele_fr : !strcmp(langue, "en") ? d->modele_en : nullptr;
}

static bool cle_car(char ch)
{
	return (ch >= 'a' && ch <= 'z') || ch == '_';
}

/* Longueur de la case qui commence en s[i] (« {{cle}} »), clé dans [*k, *k + *kl) ; 0 si aucune. */
static size_t case_a(const char *s, size_t n, size_t i, size_t *k, size_t *kl)
{
	if (i + 4 > n || s[i] != '{' || s[i + 1] != '{')
		return 0;
	size_t j = i + 2;
	while (j < n && j - (i + 2) <= MH_LEGAL_CLE_MAX && cle_car(s[j]))
		j++;
	size_t l = j - (i + 2);
	if (l == 0 || l > MH_LEGAL_CLE_MAX || j + 2 > n || s[j] != '}' || s[j + 1] != '}')
		return 0;
	*k = i + 2;
	*kl = l;
	return j + 2 - i;
}

static void noter(char tab[][MH_LEGAL_CLE_MAX + 1], size_t *nb, size_t *trop, const char *k, size_t kl)
{
	for (size_t i = 0; i < *nb; i++)
		if (egal(tab[i], k, kl))
			return;
	if (*nb >= MH_LEGAL_CASES_MAX) {
		(*trop)++;
		return;
	}
	memcpy(tab[*nb], k, kl);
	tab[*nb][kl] = '\0';
	(*nb)++;
}

/* Valeur protégée : toute ponctuation ASCII précédée de « \ » (CommonMark : texte littéral). */
static void proteger(mh_buf *out, const char *v)
{
	for (const char *p = v; *p; p++) {
		if (strchr("!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~", *p))
			mh_buf_putc(out, '\\');
		mh_buf_putc(out, *p);
	}
}

int mh_legal_remplir(const char *md, size_t n, const char *langue, mh_legal_valeur_fn valeur, void *ctx,
		     mh_buf *out, mh_legal_bilan *bilan)
{
	memset(bilan, 0, sizeof *bilan);
	bool en = langue && !strcmp(langue, "en");
	size_t i = 0;
	while (i < n) {
		size_t k = 0, kl = 0, l = case_a(md, n, i, &k, &kl);
		if (!l) {
			mh_buf_putc(out, md[i++]);
			continue;
		}
		const mh_legal_case *c = mh_legal_case_trouver(md + k, kl);
		if (!c) {
			noter(bilan->inconnues, &bilan->n_inconnues, &bilan->en_trop, md + k, kl);
			mh_buf_put(out, md + i, l);
			i += l;
			continue;
		}
		const char *v = valeur ? valeur(ctx, c) : nullptr;
		const char *ecrit = nullptr;
		if (v && *v && c->type == MH_LEGAL_CHOIX) {
			for (const mh_legal_option *o = c->options; o && o->code; o++)
				if (!strcmp(o->code, v))
					ecrit = en ? o->en : o->fr;
		} else if (v && *v) {
			ecrit = v;
		}
		if (!ecrit && (en ? c->vide_en : c->vide_fr))
			ecrit = en ? c->vide_en : c->vide_fr; /* case facultative vide */
		if (ecrit) {
			proteger(out, ecrit);
		} else {
			noter(bilan->manquantes, &bilan->n_manquantes, &bilan->en_trop, md + k, kl);
			mh_buf_puts(out, "\\[");
			proteger(out, en ? c->label : c->libelle);
			mh_buf_puts(out, "\\]");
		}
		i += l;
	}
	return mh_buf_failed(out) ? -1 : 0;
}

/* Longueur de la suite UTF-8 valide qui commence en s[i] (1 à 4), ou 0. */
static size_t utf8_suite(const unsigned char *s, size_t n, size_t i)
{
	unsigned char c = s[i];
	if (c < 0x80)
		return 1;
	size_t l;
	uint32_t cp;
	if (c >= 0xC2 && c <= 0xDF) {
		l = 2;
		cp = c & 0x1Fu;
	} else if (c >= 0xE0 && c <= 0xEF) {
		l = 3;
		cp = c & 0x0Fu;
	} else if (c >= 0xF0 && c <= 0xF4) {
		l = 4;
		cp = c & 0x07u;
	} else {
		return 0;
	}
	if (i + l > n)
		return 0;
	for (size_t j = 1; j < l; j++) {
		if ((s[i + j] & 0xC0) != 0x80)
			return 0;
		cp = (cp << 6) | (s[i + j] & 0x3Fu);
	}
	if ((l == 3 && cp < 0x800) || (l == 4 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp <= 0xDFFF))
		return 0;
	return l;
}

/* nullptr si s[0..n) est de l'UTF-8 valide sans « < » ni octet de contrôle (hors \n et \t quand
 * `lignes`) ; sinon le motif. */
static const char *texte_ok(const char *s, size_t n, bool lignes)
{
	const unsigned char *u = (const unsigned char *)s;
	for (size_t i = 0; i < n;) {
		size_t l = utf8_suite(u, n, i);
		if (!l)
			return "texte qui n’est pas en UTF-8 valide";
		if (l == 1) {
			if (u[i] == '<')
				return "le caractère « < » n’est pas permis (pas de HTML dans les textes légaux)";
			if (u[i] < 0x20 || u[i] == 0x7F) {
				if (!lignes || (u[i] != '\n' && u[i] != '\t'))
					return lignes ? "caractère de contrôle (seuls la tabulation et le retour à la ligne sont permis)"
						      : "une seule ligne, sans caractère de contrôle";
			}
		}
		i += l;
	}
	return nullptr;
}

const char *mh_legal_texte_refus(const char *s, size_t n)
{
	if (n > MH_LEGAL_TEXTE_MAX)
		return "texte trop long (64 Kio au plus)";
	return texte_ok(s, n, true);
}

const char *mh_legal_valeur_refus(const mh_legal_case *c, const char *s, size_t n)
{
	if (!c)
		return "case inconnue";
	if (c->type == MH_LEGAL_AUTO)
		return "case remplie par le hub : elle ne se saisit pas";
	if (n > MH_LEGAL_VALEUR_MAX)
		return "valeur trop longue (300 octets au plus)";
	const char *r = texte_ok(s, n, false);
	if (r)
		return r;
	for (size_t i = 0; i + 1 < n; i++)
		if (s[i] == '{' && s[i + 1] == '{')
			return "« {{ » n’est pas permis dans une valeur";
	if (c->type == MH_LEGAL_CHOIX && n > 0) {
		for (const mh_legal_option *o = c->options; o && o->code; o++)
			if (egal(o->code, s, n))
				return nullptr;
		return "choix inconnu pour cette case";
	}
	return nullptr;
}

static bool commence(const char *s, size_t n, const char *p)
{
	size_t l = strlen(p);
	return n >= l && !memcmp(s, p, l);
}

const char *mh_legal_html_refus(const char *html, size_t n)
{
	static const char HREF[] = "href=\"";
	for (size_t i = 0; i < n; i++) {
		if (commence(html + i, n - i, "<img"))
			return "les images ne sont pas permises dans les textes légaux";
		if (commence(html + i, n - i, HREF)) {
			const char *v = html + i + sizeof HREF - 1;
			size_t r = n - i - (sizeof HREF - 1);
			if (!commence(v, r, "https://") && !commence(v, r, "http://") && !commence(v, r, "mailto:") &&
			    !commence(v, r, "#"))
				return "lien non permis : seulement https://, http://, mailto: ou une ancre « # »";
		}
	}
	return nullptr;
}
