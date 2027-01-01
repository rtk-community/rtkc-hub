/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Page publique /rover (application web des rovers), style Vigie. Voir publiques_rover.h.
 *
 * Partie dessinée : balisage du gabarit des pages publiques (rover()), état de départ réel. Partie
 * ajoutée (après <!-- vigie:ajouts -->) : chaque fonction de l'ancien écran (crates/hub/static/
 * rover.html) qui n'a pas de place dans le dessin, avec les seules classes des pages publiques
 * et des couleurs en var(--…). Les identifiants « rv-… » servent au script
 * (vigie/rover.js) ; ils ne changent rien au dessin.
 */
#include "publiques_rover.h"
#include "publiques_vigie.h"

#include <string.h>

#define MONO MH_PUBV_MONO

static const char *L(mh_pub_langue l, const char *fr, const char *en)
{
	return l == MH_PUB_EN ? en : fr;
}

static bool blanc(const char *s)
{
	if (s == nullptr)
		return true;
	for (; *s != 0; s++)
		if (*s != ' ' && *s != '\t')
			return false;
	return true;
}

void mh_pub_rover_nom(mh_buf *b, const char *nom_hub)
{
	if (blanc(nom_hub) || strcmp(nom_hub, "RTKC Hub") == 0)
		mh_buf_puts(b, "RTKC");
	else
		mh_pub_html(b, nom_hub, 200, false);
	mh_buf_puts(b, " Rover");
}

const char *mh_pub_rover_tete(mh_pub_langue l)
{
	(void)l;
	return "<link rel=\"manifest\" href=\"/rover-vigie.webmanifest\">\n"
	       "<link rel=\"icon\" href=\"/rover-vigie-icone.svg\" type=\"image/svg+xml\">\n"
	       "<script src=\"/vigie/rover-liaisons.js\" defer></script>\n"
	       "<script src=\"/vigie/rover.js\" defer></script>\n";
}

/* Ligne clé-valeur du gabarit (kv), valeur repérée par `id` pour le script. */
static void kv(mh_buf *b, const char *cle, const char *id, const char *valeur)
{
	mh_buf_puts(b, "<div style=\"display:flex;justify-content:space-between;gap:12px;align-items:baseline;padding:9px 0;"
		       "border-top:1px solid var(--line)\"><span style=\"font-size:13px;color:var(--mut)\">");
	mh_buf_puts(b, cle);
	mh_buf_putf(b, "</span><span id=\"%s\" style=\"font-family:" MONO ";font-size:13.500px;color:var(--ink);text-align:right\">", id);
	mh_buf_puts(b, valeur);
	mh_buf_puts(b, "</span></div>");
}

#define RANG "<div style=\"display:flex;gap:10px;flex-wrap:wrap\">"
#define NOTE "<p style=\"margin:12px 0 0;font-size:13px;color:var(--mut)\">"

void mh_pub_rover_page(mh_buf *b, mh_pub_langue l, const mh_pub_donnees *d)
{
	mh_buf_puts(b, "<div class=\"ph\"><div><h1>");
	mh_pub_rover_nom(b, d != nullptr ? d->nom_reseau : nullptr);
	mh_buf_putf(b, "</h1><p>%s</p></div><div style=\"display:flex;gap:10px;flex-wrap:wrap;align-items:center\"></div></div>",
		    L(l, "Reliez votre récepteur GNSS au téléphone, recevez les corrections de la base la plus proche et relevez "
			 "des points au centimètre.",
		      "Link your GNSS receiver to the phone, get corrections from the nearest base and survey points to the "
		      "centimetre."));
	/* Bandeau d'état (role=status du dessin) : état réel de l'application, mis à jour par le
	 * script ; hors connexion, la phrase du dessin. */
	mh_buf_putf(b,
		    "<div role=\"status\" id=\"rv-bandeau\" style=\"display:flex;gap:10px;align-items:flex-start;padding:12px 14px;"
		    "border-radius:12px;border:1px solid color-mix(in srgb,var(--warn) 45%%,transparent);background:color-mix(in "
		    "srgb,var(--warn) 10%%,transparent);font-size:14px;line-height:1.45\"><svg aria-hidden=\"true\" width=\"18\" "
		    "height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"var(--warn)\" stroke-width=\"2\" "
		    "stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M12 3.5 22 20H2z\"/><path "
		    "d=\"M12 10v4.5M12 17.2v.3\"/></svg><span id=\"rv-bandeau-texte\">%s</span></div>",
		    L(l, "Corrections arrêtées : reliez un récepteur, puis recevez les corrections d’une base. Vos points relevés "
			 "restent dans ce téléphone.",
		      "Corrections stopped: link a receiver, then get corrections from a base. The points you survey stay on "
		      "this phone."));
	mh_buf_puts(b, "<div class=\"g\">");

	/* Récepteur */
	mh_pubv_panneau(b, "chip", L(l, "Récepteur", "Receiver"), nullptr, "c6");
	mh_buf_puts(b, "<div style=\"margin-bottom:12px\" id=\"rv-rx-etat\">");
	mh_pubv_pastille(b, MH_PUBV_MUT, L(l, "non relié", "not linked"));
	mh_buf_putf(b,
		    "</div>" RANG "<button type=\"button\" class=\"rbtn go\" id=\"rv-relier\">%s</button><button type=\"button\" "
		    "class=\"rbtn\" id=\"rv-detacher\" aria-disabled=\"true\">%s</button></div>" NOTE "%s</p></section>",
		    L(l, "Relier", "Link"), L(l, "Détacher", "Unlink"),
		    L(l, "Par câble USB ou par Bluetooth. Rien n’est envoyé tant que vous n’avez pas relié un récepteur.",
		      "By USB cable or Bluetooth. Nothing is sent until you link a receiver."));

	/* Base et corrections */
	mh_pubv_panneau(b, "cast", L(l, "Base et corrections", "Base and corrections"), nullptr, "c6");
	mh_buf_puts(b, "<div style=\"margin-bottom:12px\" id=\"rv-corr-etat\">");
	mh_pubv_pastille(b, MH_PUBV_MUT, L(l, "arrêtées", "stopped"));
	mh_buf_puts(b, "</div>");
	kv(b, L(l, "Base", "Base"), "rv-base-nom", L(l, "aucune", "none"));
	kv(b, L(l, "Âge des corrections", "Correction age"), "rv-age", "—");
	mh_buf_putf(b,
		    "<div style=\"margin-top:14px\">" RANG "<button type=\"button\" class=\"rbtn\" id=\"rv-corr\">%s</button><button "
		    "type=\"button\" class=\"rbtn\" id=\"rv-changer\">%s</button></div></div></section>",
		    L(l, "Recevoir les corrections", "Get corrections"), L(l, "Changer de base", "Change base"));

	/* Position (celle du récepteur, lue par le script : jamais écrite par le serveur) */
	mh_pubv_panneau(b, "pin", L(l, "Position", "Position"), nullptr, "c6");
	mh_buf_puts(b, "<div style=\"margin-bottom:12px\" id=\"rv-fix\">");
	mh_pubv_pastille(b, MH_PUBV_MUT, L(l, "aucune position", "no position"));
	mh_buf_puts(b, "</div>");
	kv(b, L(l, "Latitude", "Latitude"), "rv-lat", L(l, "non renseigné", "not given"));
	kv(b, L(l, "Longitude", "Longitude"), "rv-lon", L(l, "non renseigné", "not given"));
	kv(b, L(l, "Satellites utilisés", "Satellites used"), "rv-sats", L(l, "non renseigné", "not given"));
	mh_buf_puts(b, "</section>");

	/* Relevé de points (les points restent dans le navigateur) */
	mh_pubv_panneau(b, "plus", L(l, "Relevé de points", "Point survey"), L(l, "0 point", "0 points"), "c6");
	mh_buf_putf(b,
		    RANG "<button type=\"button\" class=\"rbtn go\" id=\"rv-relever\">%s</button><button type=\"button\" "
		    "class=\"rbtn\" id=\"rv-csv\" aria-disabled=\"true\">%s</button></div>" NOTE "%s</p></section>",
		    L(l, "Relever", "Survey"), L(l, "Exporter en CSV", "Export as CSV"),
		    L(l, "Les points restent dans ce téléphone. Ils ne sont envoyés nulle part.",
		      "Points stay on this phone. They are not sent anywhere."));
	mh_buf_puts(b, "</div>");
}

/* ---------------------------------------------------------------- partie ajoutée */

/* Champs : dessin du champ du back-office (.fd), écrit dans style (la classe .fd n'est pas dans
 * publiques.css, donc pas permise dans la partie ajoutée). */
#define CHAMP                                                                                                          \
	"height:44px;padding:0 12px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);" \
	"font:400 14.5px 'IBM Plex Sans',sans-serif;box-sizing:border-box;min-width:0;max-width:100%%"
#define ETIQ "<label style=\"font-size:13px;font-weight:500;color:var(--ink2)\" for=\"%s\">%s</label>"
#define BLOC "<div style=\"display:flex;flex-direction:column;gap:7px;min-width:0;flex:1 1 150px\">"
#define CASE "<label style=\"display:inline-flex;align-items:center;gap:8px;min-height:44px;font-size:14px;color:var(--ink2)\">"
#define RANGB "<div style=\"display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end;margin-top:12px\">"
#define TITRE "<h2 style=\"margin:0 0 12px;font-family:" MH_PUBV_DISP ";font-size:18px;font-weight:600;letter-spacing:-.01em\">"
#define NOTEA "<p style=\"margin:10px 0 0;font-size:13px;color:var(--mut)\""
#define RESUME "<summary style=\"cursor:pointer;min-height:44px;display:flex;align-items:center;font-size:14px;color:var(--ink2)\">"

static void champ(mh_buf *b, const char *id, const char *etiquette, const char *type, const char *autre)
{
	mh_buf_puts(b, BLOC);
	mh_buf_putf(b, ETIQ, id, etiquette);
	mh_buf_putf(b, "<input id=\"%s\" type=\"%s\" autocomplete=\"off\" %s style=\"" CHAMP "\"></div>", id, type,
		    autre != nullptr ? autre : "");
}

static void liste(mh_buf *b, const char *id, const char *etiquette, const char *options)
{
	mh_buf_puts(b, BLOC);
	mh_buf_putf(b, ETIQ, id, etiquette);
	mh_buf_putf(b, "<select id=\"%s\" style=\"" CHAMP "\">%s</select></div>", id, options);
}

static void bouton(mh_buf *b, const char *id, const char *texte)
{
	mh_buf_putf(b, "<button type=\"button\" class=\"rbtn\" id=\"%s\">%s</button>", id, texte);
}

/* Bouton éteint (désactivé, la raison en titre) quand `raison` n'est pas nul. */
static void bouton_etat(mh_buf *b, const char *id, const char *texte, const char *raison)
{
	if (raison == nullptr) {
		bouton(b, id, texte);
		return;
	}
	mh_buf_putf(b, "<button type=\"button\" class=\"rbtn\" id=\"%s\" disabled title=\"%s\">%s</button>", id, raison, texte);
}

void mh_pub_rover_ajouts(mh_buf *b, mh_pub_langue l, const mh_pub_donnees *d)
{
	mh_buf_puts(b, "<div class=\"g\">");

	/* Liaison avec le récepteur (choix de l'ancien écran, comme GNSS Master) et commandes générales */
	mh_buf_putf(b, "<section class=\"p c6\" aria-labelledby=\"rv-h-liaison\">" TITRE "<span id=\"rv-h-liaison\">%s</span></h2>",
		    L(l, "Liaison avec le récepteur", "Link with the receiver"));
	mh_buf_puts(b, "<div style=\"display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end\">");
	liste(b, "rv-type", L(l, "Liaison", "Link"), "");
	liste(b, "rv-debit", L(l, "Débit (bauds)", "Baud rate"),
	      "<option>9600</option><option>38400</option><option>57600</option><option selected>115200</option>"
	      "<option>230400</option><option>460800</option><option>921600</option>");
	mh_buf_puts(b, "</div>");
	mh_buf_putf(b, "<div id=\"rv-ble-opts\" hidden>" CASE "<input type=\"checkbox\" id=\"rv-ble-tous\"> %s</label>",
		    L(l, "Montrer tous les appareils Bluetooth LE", "Show all Bluetooth LE devices"));
	liste(b, "rv-ble-paquet", L(l, "Paquets Bluetooth LE", "Bluetooth LE packets"),
	      l == MH_PUB_EN ? "<option value=\"20\">20 bytes (safe)</option><option value=\"60\">60 bytes</option>"
			       "<option value=\"120\">120 bytes</option><option value=\"244\">244 bytes</option>"
			       "<option value=\"509\">509 bytes</option>"
			     : "<option value=\"20\">20 octets (sûr)</option><option value=\"60\">60 octets</option>"
			       "<option value=\"120\">120 octets</option><option value=\"244\">244 octets</option>"
			       "<option value=\"509\">509 octets</option>");
	mh_buf_putf(b, NOTEA ">%s</p></div>",
		    L(l, "Au-delà de 20 octets, le récepteur et le téléphone doivent s’être entendus sur un MTU plus grand ; à "
			 "augmenter seulement si les corrections arrivent en retard.",
		      "Above 20 bytes, the receiver and the phone must have agreed on a larger MTU; raise it only if "
		      "corrections arrive late."));
	mh_buf_puts(b, NOTEA " id=\"rv-rx-nom\"></p>" NOTEA " id=\"rv-rx-octets\"></p>" NOTEA " id=\"rv-liaison-note\"></p>");
	mh_buf_putf(b, NOTEA " id=\"rv-non-sur\" hidden>%s <code id=\"rv-origine\"></code>%s</p>",
		    L(l, "Relier un récepteur demande une page sécurisée (HTTPS) : ouvrez le rover par l’adresse publique du hub "
			 "en HTTPS. Pour un essai sur le réseau local, dans Chrome : chrome://flags, « Insecure origins treated as "
			 "secure », ajouter",
		      "Linking a receiver needs a secure page (HTTPS): open the rover at the hub’s public HTTPS address. For a "
		      "test on the local network, in Chrome: chrome://flags, “Insecure origins treated as secure”, add"),
		    L(l, ", puis relancer Chrome. La consultation des bases reste possible.",
		      ", then restart Chrome. Browsing the bases still works."));
	mh_buf_puts(b, RANGB);
	bouton(b, "rv-tout-relier", L(l, "Tout reconnecter", "Reconnect all"));
	bouton(b, "rv-tout-arreter", L(l, "Tout arrêter", "Stop all"));
	mh_buf_putf(b, CASE "<input type=\"checkbox\" id=\"rv-eveil\" checked> %s</label></div></section>",
		    L(l, "Écran allumé", "Keep screen on"));

	/* Choix de la base */
	mh_buf_putf(b, "<section class=\"p c6\" aria-labelledby=\"rv-h-base\">" TITRE "<span id=\"rv-h-base\">%s</span></h2>",
		    L(l, "Choix de la base", "Choice of base"));
	mh_buf_puts(b, "<div style=\"display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end\">");
	liste(b, "rv-base", L(l, "Base", "Base"), "");
	mh_buf_puts(b, "</div>" RANGB);
	bouton(b, "rv-bases-relire", L(l, "Relire la liste", "Reload the list"));
	bouton(b, "rv-ma-position", L(l, "Ma position (navigateur)", "My position (browser)"));
	mh_buf_puts(b, "</div>" NOTEA " id=\"rv-conseil\"></p>" NOTEA " id=\"rv-octets\"></p>" NOTEA " id=\"rv-trace\">");
	/* Ce que deviennent les positions envoyées (RGPD) : la GGA part vers le caster du hub, qui garde la
	 * trace d'une session le temps réglé par l'administrateur, aucune par défaut (conservation.h ; même
	 * durée que la page Vie privée). */
	mh_buf_puts(b, L(l, "Pendant les corrections, la position du récepteur (phrase GGA) est envoyée au caster du hub pour "
			    "choisir ou calculer la base. ",
			 "While corrections run, the receiver position (GGA sentence) is sent to the hub’s caster to choose or "
			 "compute the base. "));
	unsigned h = d != nullptr ? d->rover_trace_h : 0;
	if (d != nullptr && d->rover_trace_aucune)
		mh_buf_puts(b, L(l, "Le hub ne garde aucune trace des positions : elles servent en direct, puis la session n’en garde "
				    "qu’un arrondi à 0,1°.",
				 "The hub keeps no position trace: positions are used live, then the session keeps only a value "
				 "rounded to 0.1°."));
	else if (h != 0 && l == MH_PUB_EN)
		mh_buf_putf(b, "The position trace of a session is kept for %u h, then erased.", h);
	else if (h != 0)
		mh_buf_putf(b, "La trace des positions d’une session est gardée %u h, puis effacée.", h);
	else
		mh_buf_puts(b, L(l, "Durée de conservation de la trace : non disponible (non lue).",
				 "Retention of the trace: not available (not read)."));
	if (d != nullptr && d->rover_detail != nullptr && !strcmp(d->rover_detail, "always")) {
		mh_buf_puts(b, L(l, " Le journal du caster, lui, garde les positions exactes 30 jours au plus, puis les efface.",
				 " The caster log, however, keeps exact positions for 30 days at most, then erases them."));
	} else if (d != nullptr && d->rover_detail != nullptr && strlen(d->rover_detail) > 16) {
		mh_buf_puts(b, L(l, " Dépannage en cours : le caster garde les positions exactes jusqu’au ",
				 " Troubleshooting under way: the caster keeps exact positions until "));
		mh_buf_putf(b, "%.10s %.5s UTC", d->rover_detail, d->rover_detail + 11);
		mh_buf_puts(b, L(l, ", puis les efface.", ", then erases them."));
	}
	mh_buf_puts(b, "</p></section>");

	/* Position détaillée */
	mh_buf_putf(b, "<section class=\"p c6\" aria-labelledby=\"rv-h-detail\">" TITRE "<span id=\"rv-h-detail\">%s</span></h2>",
		    L(l, "Position détaillée", "Detailed position"));
	kv(b, L(l, "Antenne", "Antenna"), "rv-alt", "—");
	champ(b, "rv-hi", L(l, "Hauteur d’instrument (m)", "Instrument height (m)"), "text", "inputmode=\"decimal\" placeholder=\"0,000\"");
	kv(b, L(l, "Point au sol", "Ground point"), "rv-sol", "—");
	kv(b, L(l, "Précision (1σ)", "Precision (1σ)"), "rv-sigma", "—");
	kv(b, L(l, "Distance à la base", "Distance to base"), "rv-dist", "—");
	mh_buf_putf(b, NOTEA ">%s</p></section>",
		    L(l, "Hauteur d’instrument : du point au sol au centre de phase de l’antenne, canne verticale. Altitude : "
			 "celle que donne le récepteur (son propre modèle de géoïde).",
		      "Instrument height: from the ground point to the antenna phase centre, pole vertical. Altitude: the one "
		      "given by the receiver (its own geoid model)."));

	/* Relevé : options, points, exports, calculs */
	mh_buf_putf(b, "<section class=\"p c6\" aria-labelledby=\"rv-h-releve\">" TITRE "<span id=\"rv-h-releve\">%s</span></h2>",
		    L(l, "Relevé : options et points", "Survey: options and points"));
	mh_buf_puts(b, "<div style=\"display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end\">");
	champ(b, "rv-pt-nom", L(l, "Nom du point", "Point name"), "text", "placeholder=\"P1\"");
	champ(b, "rv-pt-code", L(l, "Code du point", "Point code"), "text", nullptr);
	liste(b, "rv-duree", L(l, "Durée du relevé", "Survey duration"),
	      l == MH_PUB_EN ? "<option value=\"0\">1 epoch</option><option value=\"5\">5 s</option><option value=\"10\" "
			       "selected>10 s</option><option value=\"30\">30 s</option><option value=\"60\">60 s</option>"
			       "<option value=\"180\">3 min</option>"
			     : "<option value=\"0\">1 époque</option><option value=\"5\">5 s</option><option value=\"10\" "
			       "selected>10 s</option><option value=\"30\">30 s</option><option value=\"60\">60 s</option>"
			       "<option value=\"180\">3 min</option>");
	mh_buf_puts(b, "</div>");
	mh_buf_putf(b, CASE "<input type=\"checkbox\" id=\"rv-fixe-seul\" checked> %s</label>", L(l, "Fixe seulement", "Fixed only"));
	mh_buf_puts(b, RANGB);
	bouton(b, "rv-annuler", L(l, "Annuler le relevé", "Cancel the survey"));
	mh_buf_putf(b, "</div>" NOTEA " id=\"rv-releve-etat\" role=\"status\"></p>");
	const char *tetes[6] = {L(l, "Nom", "Name"), L(l, "Code", "Code"), L(l, "Qualité", "Quality"), L(l, "Époques", "Epochs"),
				L(l, "Dispersion (m)", "Spread (m)"), L(l, "σ plan (m)", "Horizontal σ (m)")};
	mh_buf_putf(b, "<div class=\"tbl\" tabindex=\"0\" role=\"region\" aria-label=\"%s\" style=\"margin-top:12px\"><table "
		       "style=\"min-width:520px\"><thead><tr>",
		    L(l, "Derniers points relevés", "Last surveyed points"));
	for (size_t i = 0; i < 6; i++)
		mh_buf_putf(b, "<th scope=\"col\">%s</th>", tetes[i]);
	mh_buf_puts(b, "</tr></thead><tbody id=\"rv-points\"></tbody></table></div>");
	mh_buf_puts(b, NOTEA " id=\"rv-points-compte\"></p>" RANGB);
	bouton(b, "rv-geojson", L(l, "Exporter en GeoJSON", "Export as GeoJSON"));
	bouton(b, "rv-kml", L(l, "Exporter en KML", "Export as KML"));
	bouton(b, "rv-dxf", L(l, "Exporter en DXF (plan local, pas Lambert-93)", "Export as DXF (local plane, not Lambert-93)"));
	bouton(b, "rv-effacer", L(l, "Tout effacer", "Erase all"));
	mh_buf_puts(b, "</div>");
	mh_buf_putf(b, "<details style=\"margin-top:12px\">" RESUME "%s</summary>" NOTEA ">%s</p>",
		    L(l, "Calculs (grille saisie, sans fond de carte)", "Calculations (typed grid, no base map)"),
		    L(l, "Le navigateur ne fait pas le Lambert-93 de l’IGN : entrez des coordonnées déjà en mètres. Le fichier "
			 "plan-local-….dxf est un plan en mètres autour du premier point relevé (latitude et longitude), pas le "
			 "DXF Lambert-93 de l’application Android. Le KML utilise la latitude et la longitude du relevé. Le gisement "
			 "ci-dessous part de deux points saisis, pas de la position du récepteur.",
		      "The browser does not do IGN’s Lambert-93: enter coordinates already in metres. The plan-local-….dxf file "
		      "is a plane in metres around the first surveyed point (latitude and longitude), not the Android app’s "
		      "Lambert-93 DXF. The KML uses the surveyed latitude and longitude. The bearing below starts from two "
		      "typed points, not from the receiver position."));
	mh_buf_puts(b, "<div style=\"display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end;margin-top:12px\">");
	static const char *const CALC[8][2] = {{"rv-e1", "E1"}, {"rv-n1", "N1"}, {"rv-e2", "E2"}, {"rv-n2", "N2"},
					       {"rv-e3", "E3"}, {"rv-n3", "N3"}, {"rv-e4", "E4"}, {"rv-n4", "N4"}};
	for (size_t i = 0; i < 4; i++)
		champ(b, CALC[i][0], CALC[i][1], "text", "inputmode=\"decimal\"");
	mh_buf_puts(b, "</div>" RANGB);
	bouton(b, "rv-gisement", L(l, "Gisement", "Bearing"));
	mh_buf_puts(b, "</div><div style=\"display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end;margin-top:12px\">");
	for (size_t i = 4; i < 8; i++)
		champ(b, CALC[i][0], CALC[i][1], "text", "inputmode=\"decimal\"");
	mh_buf_puts(b, "</div>" RANGB);
	bouton(b, "rv-intersection", L(l, "Intersection", "Intersection"));
	mh_buf_putf(b, "</div>" BLOC "<label style=\"font-size:13px;font-weight:500;color:var(--ink2);margin-top:12px\" "
		       "for=\"rv-calc-csv\">%s</label><textarea id=\"rv-calc-csv\" rows=\"3\" placeholder=\"nom;e;n;alt\" "
		       "style=\"padding:10px 12px;border-radius:10px;border:1px solid var(--line);background:var(--p2);"
		       "color:var(--ink);font:400 14.5px 'IBM Plex Mono',monospace;box-sizing:border-box;width:100%%;"
		       "min-width:0\"></textarea></div>" RANGB,
		    L(l, "CSV de points déjà projetés, première ligne nom;e;n;alt", "CSV of already projected points, first line nom;e;n;alt"));
	bouton(b, "rv-calc-lire", L(l, "Lire le CSV", "Read the CSV"));
	bouton(b, "rv-pieces", L(l, "Télécharger les photos (JSON)", "Download the photos (JSON)"));
	mh_buf_puts(b, "</div>" NOTEA " id=\"rv-calc-sortie\" role=\"status\"></p></details></section>");

	/* Mon compte NTRIP (espace libre-service du hub) */
	mh_buf_putf(b, "<section class=\"p c6\" aria-labelledby=\"rv-h-compte\">" TITRE "<span id=\"rv-h-compte\">%s</span></h2>",
		    L(l, "Mon compte NTRIP", "My NTRIP account"));
	mh_buf_putf(b, "<details>" RESUME "%s</summary>" NOTEA ">%s</p>",
		    L(l, "Voir mon compte, changer mon mot de passe", "See my account, change my password"),
		    L(l, "Si le service vous a donné un identifiant NTRIP : vos bases, la fin de validité, vos dernières "
			 "connexions. Rien n’est enregistré dans ce navigateur.",
		      "If the service gave you an NTRIP username: your bases, the expiry date, your last connections. Nothing "
		      "is stored in this browser."));
	/* Espace libre-service éteint par l'administrateur : champs et boutons désactivés, raison dite
	 * (les routes /api/v1/rover-self/… répondent 404 tant qu'il est éteint). */
	const bool eteint = d != nullptr && d->rover_libre_eteint;
	const char *raison = L(l, "Fonction éteinte : l’administrateur de ce hub n’a pas ouvert l’espace des comptes NTRIP.",
			       "Feature off: the administrator of this hub has not opened the NTRIP account space.");
	if (eteint)
		mh_buf_putf(b, NOTEA " id=\"rv-moi-eteint\">%s</p>", raison);
	mh_buf_puts(b, "<div style=\"display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end;margin-top:12px\">");
	champ(b, "rv-moi-nom", L(l, "Identifiant NTRIP", "NTRIP username"), "text", eteint ? "disabled" : nullptr);
	champ(b, "rv-moi-mdp", L(l, "Mot de passe", "Password"), "password", eteint ? "disabled" : nullptr);
	mh_buf_puts(b, "</div>" RANGB);
	bouton_etat(b, "rv-moi-voir", L(l, "Voir mon compte", "See my account"), eteint ? raison : nullptr);
	mh_buf_puts(b, "</div><div style=\"display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end;margin-top:12px\">");
	champ(b, "rv-moi-neuf", L(l, "Nouveau mot de passe (8 caractères ou plus)", "New password (8 characters or more)"), "password",
	      eteint ? "minlength=\"8\" maxlength=\"128\" disabled" : "minlength=\"8\" maxlength=\"128\"");
	mh_buf_puts(b, "</div>" RANGB);
	bouton_etat(b, "rv-moi-changer", L(l, "Changer le mot de passe", "Change the password"), eteint ? raison : nullptr);
	mh_buf_puts(b, "</div>" NOTEA " id=\"rv-moi-etat\" role=\"status\"></p><ul id=\"rv-moi-cx\" style=\"margin:10px 0 0;"
		       "padding-left:18px;font-size:13px;color:var(--ink2)\"></ul></details></section>");

	if (d && d->rover_demandes) {
		mh_buf_putf(b, "<section class=\"p c6\" id=\"rv-demande\" aria-labelledby=\"rv-h-demande\">" TITRE
			    "<span id=\"rv-h-demande\">%s</span></h2>" NOTEA ">%s</p>",
			    L(l, "Demander un compte", "Request an account"),
			    L(l, "L’administration vérifie votre demande avant de créer un accès. Aucun mot de passe à fournir.",
			      "An administrator reviews your request before creating access. No password is needed."));
		champ(b, "rv-demande-nom", L(l, "Identifiant souhaité", "Preferred username"), "text",
		      "maxlength=\"64\" autocomplete=\"off\" required");
		champ(b, "rv-demande-contact", L(l, "Votre courriel", "Your email"), "email",
		      "maxlength=\"319\" autocomplete=\"off\" required");
		mh_buf_putf(b, "<label><input id=\"rv-demande-accord\" type=\"checkbox\"> %s</label>" RANGB,
			    L(l, "J’accepte que le réseau utilise cette adresse pour traiter ma demande. Elle est retirée de la liste à la décision ou sous 30 jours.",
			      "I agree to the network using this address to process my request. It is removed from the list on review or within 30 days."));
		bouton_etat(b, "rv-demande-envoyer", L(l, "Envoyer la demande", "Send request"), nullptr);
		mh_buf_puts(b, "</div>" NOTEA " id=\"rv-demande-etat\" role=\"status\"></p></section>");
	}

	/* Journal et jeton d'appareil */
	mh_buf_putf(b, "<section class=\"p c12\" aria-labelledby=\"rv-h-journal\">" TITRE "<span id=\"rv-h-journal\">%s</span></h2>",
		    L(l, "Journal", "Log"));
	mh_buf_puts(b, "<ul id=\"rv-journal\" style=\"list-style:none;padding:0;margin:0;font-size:13px;color:var(--mut);"
		       "max-height:220px;overflow:auto\"></ul>");
	mh_buf_putf(b, "<details style=\"margin-top:12px\">" RESUME "%s</summary>" NOTEA ">%s</p>", L(l, "Réglages", "Settings"),
		    L(l, "Un jeton d’appareil rv1.… délivré par le hub rattache la session à votre appareil (historique, "
			 "alertes). Il reste dans ce navigateur.",
		      "A device token rv1.… issued by the hub ties the session to your device (history, alerts). It stays "
		      "in this browser."));
	mh_buf_puts(b, "<div style=\"display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end;margin-top:12px\">");
	champ(b, "rv-jeton", L(l, "Jeton d’appareil", "Device token"), "password", "placeholder=\"rv1.…\"");
	mh_buf_puts(b, "</div></details></section></div>");
}

/* ---------------------------------------------------------------- page éteinte */

void mh_pub_rover_eteinte(mh_buf *b, mh_pub_langue l)
{
	mh_pubv_entete(b, L(l, "Application Rover", "Rover app"),
		       L(l, "Relier un récepteur GNSS au téléphone et recevoir les corrections du réseau.",
			 "Link a GNSS receiver to the phone and get the network’s corrections."),
		       "");
	mh_buf_puts(b, "<div class=\"g\">");
	mh_pubv_panneau(b, "clock", L(l, "Cette fonction est éteinte sur ce hub.", "This feature is off on this hub."), nullptr, "c12");
	mh_buf_puts(b, "<div style=\"margin-bottom:12px\">");
	mh_pubv_pastille(b, MH_PUBV_MUT, L(l, "éteinte par l’administrateur", "turned off by the administrator"));
	mh_buf_putf(b, "</div><p style=\"margin:0;font-size:15px;line-height:1.55;color:var(--ink2);max-width:62ch\">%s</p></section></div>",
		    L(l, "L’administrateur du hub n’a pas ouvert l’application web des rovers. Rien n’est en panne : vos "
			 "logiciels de terrain reçoivent toujours les corrections par le caster NTRIP.",
		      "The hub administrator has not opened the rovers’ web app. Nothing is broken: your field software still "
		      "gets corrections from the NTRIP caster."));
}

/* ---------------------------------------------------------------- manifeste et icône */

static void json_texte(mh_buf *b, const char *s)
{
	mh_buf_putc(b, '"');
	for (const unsigned char *p = (const unsigned char *)s; *p != 0; p++) {
		if (*p == '"' || *p == '\\')
			mh_buf_putf(b, "\\%c", *p);
		else if (*p < 0x20)
			mh_buf_putf(b, "\\u%04x", *p);
		else
			mh_buf_putc(b, (char)*p);
	}
	mh_buf_putc(b, '"');
}

void mh_pub_rover_manifeste(mh_buf *b, mh_pub_langue l, const char *nom_hub)
{
	mh_buf n;
	mh_buf_init(&n, 1024);
	if (blanc(nom_hub) || strcmp(nom_hub, "RTKC Hub") == 0)
		mh_buf_puts(&n, "RTKC");
	else
		mh_buf_puts(&n, nom_hub);
	mh_buf_puts(&n, " Rover");
	mh_buf_puts(b, "{\"name\":");
	json_texte(b, mh_buf_failed(&n) || n.data == nullptr ? "RTKC Rover" : n.data);
	mh_buf_free(&n);
	mh_buf_putf(b,
		    ",\"short_name\":\"Rover\",\"description\":\"%s\",\"lang\":\"%s\",\"start_url\":\"/rover%s\","
		    "\"scope\":\"/rover\",\"display\":\"standalone\",\"background_color\":\"#f6f7f5\",\"theme_color\":\"#1d2320\","
		    "\"icons\":[{\"src\":\"/rover-vigie-icone.svg\",\"sizes\":\"any\",\"type\":\"image/svg+xml\","
		    "\"purpose\":\"any\"}]}\n",
		    L(l, "Corrections RTK du réseau pour un récepteur GNSS relié par USB, Bluetooth ou Bluetooth LE ; relevé de "
			 "points.",
		      "The network’s RTK corrections for a GNSS receiver linked by USB, Bluetooth or Bluetooth LE; point "
		      "survey."),
		    mh_pubv_code(l), l == MH_PUB_EN ? "?lang=en" : "");
}

/* Le repère des pages publiques (en-tête du gabarit), en couleurs fixes. */
const char MH_PUB_ROVER_ICONE[] =
	"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 36 36\"><rect width=\"36\" height=\"36\" rx=\"10\" "
	"fill=\"#1d2320\"/><circle cx=\"18\" cy=\"21\" r=\"3\" fill=\"#f6f7f5\"/><path d=\"M11 21a7 7 0 0 1 14 0M6.5 21a11.5 "
	"11.5 0 0 1 23 0\" fill=\"none\" stroke=\"#f6f7f5\" stroke-width=\"2.4\" stroke-linecap=\"round\"/></svg>\n";
