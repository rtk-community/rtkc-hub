// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Structures partagées par le service NTRIP (service.c : écoutes, signaux, rechargement ;
// connexion.c : sessions ; diffusion.c : bases vivantes et relais). Usage interne à src/ntrip/.

#ifndef CASTER_NTRIP_INTERNE_H
#define CASTER_NTRIP_INTERNE_H

#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/event.h>
#include <event2/listener.h>
#include <openssl/ssl.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>
#include <time.h>

#include "acces/bannissement.h"
#include "amont/amont.h"
#include "admin/metriques.h"
#include "acces/gardes.h"
#include "acces/sessions.h"
#include "config/config.h"
#include "config/fichiers.h"
#include "http/chunked.h"
#include "http/requete.h"
#include "near/near.h"
#include "near/vbs.h"
#include "admin/api.h"
#include "admin/virtuels.h"
#include "api/etat.h"
#include "journal/refus.h"
#include "net/adresse.h"
#include "net/quota.h"
#include "ntrip/reponse.h"
#include "rtcm/decoupe.h"
#include "rtcm/filtre.h"
#include "wasm/moteur.h"

enum {
	NEAR_TRAME_POSITION_MAX = 64, // trame 1005 (25 octets) ou 1006 (27 octets)
	GGA_LIGNE_MAX = 512,        // ligne montante d'un rover (l'actuel : « client line exceeds 512 bytes »)
	PREFIXE_MAX = ADRESSE_TEXTE_MAX + 24,
	DEFAUT_DELAI_S = 60,        // délais : 0 vaut la clé absente (defauts.md)
};


struct service;
struct near_liste;               // near.c
struct base_vivante;
struct relais;

enum etat_connexion {
	CNX_PROXY,     // ligne PROXY v1 attendue
	CNX_REQUETE,   // ligne de requête attendue
	CNX_ENTETES,   // en-têtes
	CNX_SOURCE,    // flux d'une source
	CNX_ROVER,     // flux vers un rover
	CNX_FERMETURE, // réponse en cours d'envoi, puis fermeture
	CNX_VBS,       // connexion sortante vers un caster VBS (vbs.c)
	CNX_AMONT,     // connexion sortante d'un relais amont (amont.c)
	CNX_API_CORPS, // API d'administration : corps d'un POST attendu (api.c)
	CNX_API_APRES, // API : réponse à reload ou drop envoyée, connexion laissée ouverte (api.c)
	CNX_API_PB,    // corps d'une requête de l'API Protobuf attendu (api_pb.c)
};

enum {
	VBS_ADRESSES_MAX = 8,         // adresses gardées par hôte VBS (les suivantes sont ignorées)
};

// Adresses d'un élément `vbs` de la configuration, dans l'ordre rendu par getaddrinfo.
struct vbs_adresses {
	struct sockaddr_storage a[VBS_ADRESSES_MAX];
	socklen_t longueur[VBS_ADRESSES_MAX];
	size_t nb;                    // 0 : pas (encore) résolu
};

// Connexion sortante vers un caster VBS (vbs.c) : un par rover servi par le VBS.
struct vbs_sortie {
	struct connexion *rover;     // nullptr quand le rover est parti (vidage)
	char hote[ADRESSE_TEXTE_MAX + 270]; // « hôte:port » de la configuration, pour le journal
	char chemin[VBS_CHEMIN_MAX];
	struct vbs_reponse reponse;
	bool connectee;
	bool flux;                   // statut 200 et en-têtes lus
	bool vidage;                 // rover parti : écriture fermée, on attend la fin du serveur
	int64_t debut_ms;
	uint64_t recus;              // octets lus et traités (en-têtes, flux)
	uint64_t envoyes;            // octets confiés à l'envoi (requête de chaque essai, GGA relayées) ;
	                             // ne recule jamais (caster_sent_bytes_total, metrics.md § 3.3)
	uint64_t perdus;             // partie d'`envoyes` jetée avec un essai qui n'a pas abouti
	bool essai_compte;           // la requête de l'essai en cours (f->bev) est comptée dans `envoyes`
	// Adresses de l'hôte à l'ouverture, essayées dans l'ordre jusqu'à la première connectée.
	struct vbs_adresses adresses;
	size_t essai_adresse;        // prochaine adresse à essayer
	char requete[VBS_REQUETE_MAX];
	size_t longueur_requete;
};

// État propre à une source : décodage chunked et découpage RTCM.
struct etat_source {
	bool chunked;
	struct chunked dechunk;
	struct rtcm_decoupe decoupe;
	// Flux brut (raw_mountpoints, ntrip.md § 7.1) : mode suivi à chaque lecture, pour écrire au
	// journal le mode de départ puis chaque changement fait par un rechargement.
	bool mode_annonce;
	bool brut;
};

// Session notée pour l'historique des connexions (historique.c).
struct historique_session {
	bool rover;                  // rover servi ; sinon source
	bool relais;                 // source servie par un relais amont (rôle « relais »)
	bool ecrite;                 // ligne déjà écrite (source : à la fin de sa base)
	char *montage;               // point de montage demandé (rover) ou alimenté (source)
	char *base;                  // rover : dernière base servie ; relais : point de montage de l'amont
	char *compte;                // rover : compte accepté (rover_auth_file) ; source NTRIP 2 : nom
	int64_t debut_unix_ms;       // heure Unix du début
	int64_t debut_ms;            // horloge monotone
	uint64_t recus;              // rover : octets reçus de lui après sa requête (GGA)
};

struct connexion {
	struct service *service;
	struct connexion *precedente, *suivante; // toutes les connexions
	struct bufferevent *bev;
	bool proxy_protocol;     // venue d'une écoute « proxy_protocol » (X-Forwarded-For ignoré)
	bool no_adm;             // venue d'une écoute « no_adm » (administration : 404) ; suit le rechargement
	bool tls;                // venue d'une écoute TLS (bufferevent OpenSSL)
	bool tls_etablie;        // poignée de main TLS finie
	uint64_t ecoute;         // numéro de l'écoute d'arrivée (struct ecoute.numero)
	bool adm;                // a reçu une page de l'administration (métriques : type « adm »)
	uint64_t id;
	bool pair_local;         // le pair (avant PROXY / X-Forwarded-For) est 127.0.0.0/8 ou ::1
	struct adresse client;   // adresse du client (pair, ou annoncée par PROXY / X-Forwarded-For)
	bool quota_compte;       // comptée dans service->quotas sous `client`
	bool proxy_vu;           // une ligne PROXY a été lue (X-Forwarded-For ignoré ensuite)
	bool xff_vu;             // un X-Forwarded-For d'un mandataire de confiance a été lu
	char xff_texte[ADRESSE_TEXTE_MAX]; // adresse du dernier lu, appliquée à la fin des en-têtes
	char prefixe[PREFIXE_MAX]; // « adresse:port id », tête des lignes du journal
	enum etat_connexion etat;
	int64_t limite_requete_ms; // la requête entière doit être lue avant (horloge monotone)
	struct http_requete requete;
	// Source
	struct base_vivante *base;   // base alimentée par cette source
	struct etat_source *src;     // alloué pour une source seulement (mémoire des rovers)
	// Rover
	struct base_vivante *abonnement;
	struct connexion *abo_precedente, *abo_suivante;
	struct event *minuterie;     // rover : contrôle d'inactivité (idle_max_delay), chaque seconde ;
	                             // fermeture : délai total du vidage de la réponse
	time_t dernier_envoi;        // horloge monotone (service_secondes)
	char *ligne_montante;        // GGA_LIGNE_MAX octets, alloué au premier octet montant
	size_t nb_montante;
	char *gga;                   // dernière GGA reçue (en-tête Ntrip-GGA ou flux montant)
	// Filtre RTCM du point de montage demandé (`rtcm_filter`), pris à l'ouverture et gardé
	// jusqu'à la fin (une référence) ; nullptr : flux relayé tel quel.
	struct rtcm_filtre *filtre;
	// « @ » (ou « %40 ») dans l'adresse demandée (3ᵉ mot pour SOURCE) : identifiants collés dans le
	// chemin. Le point de montage tiré de cette adresse n'est alors jamais écrit en clair ni
	// publié, connu ou non (journaux.md § 2 ; relecture de la PR 48).
	enum { CHEMIN_SANS_AROBASE, CHEMIN_AROBASE_AVANT_PARAMETRES, CHEMIN_AROBASE_APRES_PARAMETRES } arobase_chemin;
	// Contrôle des rovers (extension) : compte accepté, point de montage demandé, empreinte du
	// compte à l'acceptation (un rechargement qui la change ferme la session).
	char *compte;
	char *montage_compte;
	char *empreinte_compte;
	bool session_comptee;        // comptée dans service->sessions sous `compte`
	// Rover servi sans contrôle des rovers : nom annoncé par son en-tête `Authorization: Basic`,
	// non vérifié, gardé pour `user` de `/net` seulement (admin-api.md § 2.1). Jamais compté,
	// jamais journalisé ; le mot de passe n'est pas gardé.
	char *nom_annonce;
	bool flux_rover;             // a été un rover servi (reste vrai pendant le vidage final)
	bool a_couper;               // blocklist_drop_on_reload : marquée pour la coupure en cours
	// Événements (evenements.c ; rien n'est rempli quand le module est éteint, sauf raison_fin
	// et octets, sans effet).
	const char *raison_fin;      // première raison de fin connue (reason_code, contrat § 4)
	uint64_t octets;             // source : octets reçus ; rover : octets confiés à l'envoi
	int64_t debut_ms;            // début de la session (horloge monotone)
	bool evt_rover;              // rover.connect publié : rover.disconnect à publier
	char *montage_evt;           // point de montage du rover publié
	char evt_compte[65];         // source NTRIP 2 : empreinte du compte (vide sinon)
	// Point de montage virtuel (NEAR, ntrip/near.c) : rien de rempli pour un autre rover.
	bool virtuel;                // rover d'un point de montage virtuel
	bool ntrip2;                 // requête NTRIP 2 (événements)
	char *montage_virtuel;       // point de montage demandé (« NEAR »)
	struct near_position near_pos; // position du dernier calcul (jamais écrite ailleurs que dans
	                             // la ligne « dist_table » du journal, comme l'actuel)
	int64_t near_calcul_ms;      // heure du dernier calcul (horloge monotone)
	bool near_calcule;           // un calcul a été fait (le premier l'est à la première GGA)
	uint64_t near_empreinte;     // bases nommées par la dernière ligne « dist_table » (empreinte)
	uint64_t near_generation;    // candidates vues au dernier calcul (service->near_generation)
	bool near_arret;             // aucune base admise pour lui (servie avant ou non) : il attend
	struct connexion *near_attente; // liste des rovers dont la base vient de partir (diffusion.c)
	const char *near_ppp;           // near_regler_ppp : nom de la base PPP-RTK quittée, le temps du choix
	struct gga near_gga;         // GGA du dernier calcul (altitude pour le VBS)
	// Choix de base (virtuels.c : état des virtuels et bascules des métriques) : noté à chaque
	// abonnement d'un rover virtuel à une base ou au VBS, jamais dans le chemin des données.
	bool near_choisi;            // une base (ou le VBS) lui a déjà été choisie
	uint64_t near_bascules;      // changements de base après le premier choix
	const char *near_raison;     // raison de la dernière bascule (texte constant), ou nullptr
	int64_t near_choix_unix_ms;  // heure du dernier choix (horloge du système, ms Unix)
	// Rover d'un point de montage VBS (vbs.c).
	struct connexion *vbs_sortante; // connexion vers le caster VBS qui le sert, ou nullptr
	unsigned int vbs_essais;     // « ?c=<id>.<essai> »
	int64_t vbs_repli_ms;        // pas de VBS avant (horloge monotone) : repli après un échec ; 0 : aucun
	// Connexion sortante VBS (etat CNX_VBS).
	struct vbs_sortie *vbs;
	// Historique des connexions (historique.c) : alloué au début d'une session (rover servi,
	// source acceptée) seulement quand `history_csv` est posée ; nullptr sinon.
	struct historique_session *histo;
	// Connexion sortante d'un relais amont (état CNX_AMONT, amont.c) : le relais qui l'a ouverte.
	// Source comme une autre (`src`, `base`) une fois le flux commencé.
	struct relais *amont;
	// API d'administration JSON (api.c, admin-api.md § 2.1) : ce que `/net` montre.
	uint64_t recus;              // octets reçus, requête comprise
	uint64_t tete_envoyee;       // rover : octets des en-têtes de la réponse (en plus de `octets`)
	int64_t debut_unix_ms;       // ouverture (horloge du système)
	char *user_agent;            // User-Agent de la requête (rover, source), ou nullptr
	bool joker;                  // source acceptée par l'entrée « * » de source.auth
	uint64_t gga_nb;             // GGA valides reçues (flux montant, Ntrip-GGA) ; `gga` : la dernière
	uint64_t gga_faux;           // phrases « $..GGA » illisibles
	int64_t gga_ms;              // réception de la dernière GGA valide (ms Unix)
	struct api_post *api;        // POST de l'API en attente de son corps, ou nullptr
	// Requête de l'API Protobuf (etat CNX_API_PB) : corps lu, borné (API_REQUETE_MAX).
	unsigned char *apipb_corps;
	size_t apipb_attendu;
	size_t apipb_lu;
};

// Première raison de fin d'une connexion (les suivantes ne la changent pas).
static inline void fin_raison(struct connexion *c, const char *raison)
{
	if (c->raison_fin == nullptr) {
		c->raison_fin = raison;
	}
}

struct base_vivante {
	struct base_vivante *suivante_hachage;
	char *mountpoint;
	char *nom;              // mountpoint échappé pour le journal (joker : choisi par le client)
	struct connexion *source;
	struct connexion *abonnes;
	size_t nb_abonnes;
	uint64_t paquets;
	uint64_t octets;        // octets de ces paquets (métriques)
	time_t dernier_paquet;  // horloge monotone (service_secondes) du dernier paquet
	// Dernière trame 1005 ou 1006 (position de la base, CRC juste) : envoyée d'abord à un rover
	// NEAR qui s'abonne à cette base, comme l'actuel (banc 03, 11).
	unsigned char trame_position[NEAR_TRAME_POSITION_MAX];
	size_t longueur_position;
	// La même trame telle que les rovers la reçoivent : passée par le filtre WebAssembly de la
	// base s'il y en a un (longueur 0 si le module l'a retirée), sinon copie de l'origine. Le
	// cœur (`/rtcm`, api.c) lit l'origine ci-dessus ; un rover NEAR reçoit celle-ci.
	unsigned char trame_rovers[NEAR_TRAME_POSITION_MAX];
	size_t longueur_rovers;
	// État des modules quand `trame_rovers` a été gardée : passée ou non par un filtre actif, et
	// génération des modules (service->wasm_generation). Si l'un des deux a changé depuis
	// (rechargement, filtre mis de côté), la trame gardée est périmée : near.c ne l'envoie pas.
	bool rovers_filtree;
	uint64_t rovers_generation;
	int64_t position_unix_ms;  // réception de cette trame (horloge du système ; `/rtcm`)
	// Paquets par type RTCM (trames au CRC juste), dans l'ordre où chaque type est vu la première
	// fois (`/rtcm`, admin-api.md § 2.2) ; au plus API_TYPES_MAX types, les suivants ignorés.
	struct api_compte_type *types;
	size_t nb_types;
	// Flux d'un caster VBS (« vbs:3.1 », hors de la table de hachage) : nom des lignes
	// « RTCM: … packets sent » (le chemin sans « / », comme l'actuel).
	bool vbs;
	char *nom_rtcm;
	// Arrêt d'urgence (API Protobuf, api_pb.c) : la source reste branchée, mais le flux n'est servi à
	// aucun rover, la base n'est plus candidate NEAR ni listée dans la sourcetable servie.
	bool arret_urgence;
	// Filtre WebAssembly de cette base (wasm.c) : relu quand service->wasm_generation change.
	struct wasm_filtre_actif *wasm_filtre;
	uint64_t wasm_generation;
};

// Corps de la sourcetable servie, partagé entre toutes les réponses en cours (compte de
// références : le cache du service en tient une, chaque réponse non encore partie une autre).
// Sans ce partage, chaque client qui demandait la sourcetable sans la lire en gardait sa propre
// copie dans le caster (relecture du 02/12/2026 : 165 Kio par client pour 18 octets envoyés).
struct table_servie {
	size_t refs;
	size_t longueur;
	char *octets;
};

struct ecoute {
	struct service *service;
	struct evconnlistener *auditeur;
	char ip[ADRESSE_TEXTE_MAX];
	uint16_t port;
	bool proxy_protocol;
	bool no_adm;
	SSL_CTX *tls;                    // écoute TLS : contexte des connexions nouvelles (refait au
	                                 // rechargement ; les connexions ouvertes gardent le leur)
	uint64_t numero;                 // unique pour la vie du caster ; gardé par une écoute reprise
	char nom[ADRESSE_TEXTE_MAX + 8]; // « ip:port »
	struct event *reprise;           // réouverture après un manque de descripteurs (EMFILE)
};

struct service {
	struct event_base *base;
	char *chemin_config;
	struct caster_config cfg;
	struct caster_fichiers fichiers;
	struct ecoute **ecoutes;
	size_t nb_ecoutes;
	uint64_t ecoutes_numero;       // dernier numéro donné à une écoute
	bool arret;                    // arrêt en cours : libérer sans journaliser
	struct limite_refus refus;     // lignes « bad request » : une par adresse et par minute
	struct prefixe *mandataires;   // trusted_http_proxy
	size_t nb_mandataires;
	struct prefixe *hub;           // hub_addresses (auth.md § 4.3)
	size_t nb_hub;
	struct adresse *exemptees;     // hôtes VBS exemptés du quota
	size_t nb_exemptees;
	struct quotas quotas;
	struct base_vivante **bases;   // table de hachage par point de montage
	size_t nb_cases_bases;
	size_t nb_bases;
	struct table_servie *table_servie; // nul : à refaire (base arrivée ou partie, rechargement)
	struct connexion *connexions;
	size_t nb_connexions;
	uint64_t dernier_id;
	struct event *signaux[4];
	struct event *journaux_minute; // rotation et effacement des journaux (journaux.md § 6)
	char journal_jour[11];         // jour local des journaux ouverts, « AAAA-MM-JJ »
	int code_sortie;
	// Réglages dérivés de cfg (0 vaut absent).
	long delai_lecture;
	long delai_source;
	long delai_inactif;
	long delai_ecriture;           // vidage d'une réponse avant fermeture
	// Extensions (acces.c, docs/extensions/acces.md).
	struct bannissement bans;
	struct sessions sessions;      // sessions de rover par compte
	struct gardes gardes;          // connexions d'adresses bannies gardées (budget à part)
	struct event *minuterie_acces; // chaque seconde : fin des gardes, purge des bannissements
	struct event *coupe_bloquees;  // blocklist_drop_on_reload : coupure au tour suivant de la boucle
	unsigned int tours_minuterie;
	size_t max_clients;            // plafond effectif (0 : aucun)
	time_t dernier_trop;           // dernière ligne « too many connections » (une par seconde)
	unsigned long nb_trop;         // connexions refusées depuis cette ligne
	time_t dernier_plein;          // dernière ligne « failure not tracked »
	time_t dernier_evince;         // dernière ligne « an address with recent failures was forgotten »
	// Base la plus proche (near.c) : candidats et index, refaits à la demande après un
	// changement des bases vivantes ou de la sourcetable.
	struct near_candidat *near_candidats;
	size_t near_nb;
	struct near_table near_table;
	bool near_a_refaire;
	// Clé near_respect_rights : index des bases ouvertes à tous (inutile quand toutes les
	// candidates le sont), et de celles nommées par chaque groupe puis chaque compte, faits à la
	// demande et rendus avec l'index général.
	struct near_table near_publiques;
	bool near_toutes_publiques;
	struct near_liste *near_listes;
	size_t near_nb_listes;
	struct event *near_minuterie; // après un rechargement : fin du délai de near_regler
	// VBS (vbs.c) : adresses de chaque élément `vbs` de la configuration (au démarrage avant la
	// boucle ; au rechargement par un fil à part, jamais dans la boucle), connexions sortantes
	// ouvertes.
	struct vbs_hote *vbs_hotes;   // un par élément `vbs` (vbs.c)
	size_t nb_vbs_hotes;
	struct vbs_resolution *vbs_resolution; // résolution en cours (fil à part), ou nullptr
	bool vbs_a_resoudre;          // un rechargement est venu pendant elle : une autre ensuite
	size_t nb_vbs_sortantes;
	time_t dernier_vbs_plein;     // dernière ligne « too many upstream connections »
	uint64_t near_generation; // + 1 à chaque changement des candidates (near_invalider)
	// Événements (evenements.c) : nul quand le module est éteint.
	struct evenements *evt;
	uint64_t revision;             // rechargements acceptés depuis le démarrage
	// Métriques (admin.c, docs/contrats/metrics.md) : compteurs tenus même page éteinte (une
	// addition par événement, aucune par octet ni par rover).
	struct metriques_compteurs metriques;
	int64_t debut_ms;              // démarrage (horloge monotone, service_millisecondes)
	time_t debut_unix;
	// Historique des connexions (historique.c) : nul quand `history_csv` est absente.
	struct historique_service *histo;
	uint64_t serie_sources;        // + 1 à chaque base vivante ajoutée ou retirée (`/livesources`)
	int64_t debut_unix_ms;         // démarrage (horloge du système)
	// Filtres RTCM (`rtcm_filter`, diffusion.c) : un par élément, refaits au rechargement.
	struct rtcm_filtre **filtres;
	size_t nb_filtres;
	// Relais amont (amont.c, docs/extensions/relais-amont.md) : un par élément `relay` ; jeton tiré
	// au hasard au démarrage, envoyé à chaque amont (une requête qui le porte vient d'ici : boucle).
	struct relais **relais;
	size_t nb_relais;
	char jeton_relais[AMONT_JETON_TEXTE];
	// API d'administration en Protobuf (api_pb.c) : nul quand elle est éteinte.
	struct apipb_service *api_pb;
	// Modules WebAssembly (wasm.c) : nul sans clé wasm_* ; génération + 1 à chaque réglage.
	struct wasm_service *wasm;
	uint64_t wasm_generation;
};

// connexion.c
// Octets reçus d'une connexion (`recus`), comptés par le tampon d'entrée.
void connexion_compter_entree(struct evbuffer *e, const struct evbuffer_cb_info *info, void *arg);
void connexion_accepter(struct ecoute *e, evutil_socket_t fd, struct sockaddr *sa, int longueur);
void connexion_fermer(struct connexion *c);
// Envoie ce qui reste puis ferme (sans autre lecture).
void connexion_terminer(struct connexion *c);
// La sourcetable servie a changé (base arrivée ou partie, fichier rechargé) : le corps en cache
// est rendu ; les réponses en cours gardent le leur jusqu'à leur fin.
void table_servie_oublier(struct service *s);

// diffusion.c
[[nodiscard]] struct base_vivante *base_chercher(struct service *s, const char *mountpoint);
[[nodiscard]] struct base_vivante *base_creer(struct service *s, const char *mountpoint, struct connexion *source);
// Base d'un flux VBS : hors de la table (jamais candidate, jamais listée), sans journal.
[[nodiscard]] struct base_vivante *base_creer_vbs(const char *nom, const char *nom_rtcm, struct connexion *source);
// Retire la base : journal, abonnés fermés (« dropping due to closed source »).
void base_retirer(struct service *s, struct base_vivante *b);
void base_abonner(struct base_vivante *b, struct connexion *rover);
void base_desabonner(struct connexion *rover);
// Filtres RTCM tirés de s->cfg (démarrage, rechargement) ; les rovers déjà servis gardent le
// leur. Faux si la mémoire manque (les filtres précédents restent alors en place).
[[nodiscard]] bool filtres_regler(struct service *s);
void filtres_liberer(struct service *s);
// Filtre du point de montage demandé `montage` (une référence de plus), ou nullptr.
[[nodiscard]] struct rtcm_filtre *filtre_pour(struct service *s, const char *montage);
// Relais des octets lus d'une source (déjà sans « chunked »).
void base_relayer(struct service *s, struct connexion *source, const unsigned char *octets, size_t n);
void bases_regler_brut(struct service *s); // après un rechargement (raw_mountpoints)

// near.c : point de montage virtuel (docs/contrats/ntrip.md § 2.3).
// Les bases vivantes ou la sourcetable ont changé : l'index sera refait à la prochaine recherche.
void near_invalider(struct service *s);
void near_liberer(struct service *s);
// Une GGA (ligne sans fin de ligne) d'un rover d'un point de montage virtuel : choix de la base
// quand il est dû.
void near_gga(struct connexion *c, const char *ligne, size_t n);
// La base `ancienne` du rover vient de partir (il en est déjà désabonné, elle n'est plus dans
// l'index) : une autre est choisie depuis sa dernière position, s'il y en a une.
void near_base_partie(struct connexion *c, const char *ancienne);
// Vrai si la base est dans ppp_rtk_mountpoints : jamais candidate (ntrip.md § 2.3).
[[nodiscard]] bool near_ppp_rtk(const struct service *s, const struct base_vivante *b);
// Après un rechargement : les rovers NEAR et VBS abonnés à une base de ppp_rtk_mountpoints en sont
// détachés tout de suite, et un nouveau choix est fait pour chacun (ntrip.md § 2.3).
void near_regler_ppp(struct service *s);
// Après un rechargement : un rover dont la base n'est plus admise (« no-near », ligne STR retirée,
// droit retiré) passe à une autre base admise, ou n'est plus servi. Aussitôt avec
// near_respect_rights ; sinon à sa GGA suivante comme avant, et au plus tard NEAR_RETRAIT_S après.
void near_regler(struct service *s);
// La base est-elle candidate NEAR, et sinon pourquoi ? `*ligne` : sa ligne STR, ou nullptr.
[[nodiscard]] enum virtuels_exclusion near_exclusion(const struct service *s, const struct base_vivante *b,
						     const struct str_entree **ligne);

// vbs.c : aiguillage VBS (docs/contrats/ntrip.md § 6).
// Adresses des éléments `vbs`, et hôtes VBS exemptés du quota par adresse (s->exemptees).
// `demarrage` : résolues tout de suite (avant la boucle) ; sinon (rechargement) une adresse
// numérique tout de suite, un nom par un fil à part, l'ancienne résolution du même hôte et du
// même port gardée en attendant. Les connexions ouvertes gardent leurs adresses.
void vbs_regler(struct service *s, bool demarrage);
void vbs_liberer(struct service *s);
// Élément `vbs` du point de montage demandé par ce rover, ou nullptr.
[[nodiscard]] const struct cfg_vbs *vbs_config(const struct service *s, const struct connexion *c);
// Le rover (dont la position et la GGA du calcul sont notées) doit-il être servi par le VBS ?
// Vrai si c'est fait (connexion ouverte, rover abonné à son flux) ou s'il y reste ; faux : la
// règle NEAR s'applique (et quitte le VBS s'il y était).
[[nodiscard]] bool vbs_choisir(struct connexion *c, const struct cfg_vbs *v, const struct near_resultat *r);
// Le rover quitte son VBS (il part, ou passe à une base) : la connexion sortante se termine.
void vbs_lacher(struct connexion *rover);
// GGA valide d'un rover servi par le VBS : relayée (bornée).
void vbs_relayer_gga(struct connexion *rover, const char *ligne, size_t n);
// La base qui vient de partir était le VBS du rover : repli sur la base la plus proche « pour un
// moment » (journal de l'actuel), sans VBS pendant `vbs.retry_delay` (60 s par défaut).
void vbs_repli(struct connexion *rover);

// amont.c : relais amont (docs/extensions/relais-amont.md).
// Jeton du caster (démarrage) ; faux si le hasard manque.
[[nodiscard]] bool amont_jeton(struct service *s);
// Relais tirés de s->cfg (démarrage, une fois la boucle créée ; rechargement) : un relais inchangé
// (mêmes clés, mêmes identifiants) garde sa connexion ; un relais retiré ou changé est coupé
// (raison « relais_retire »), un nouveau essaie tout de suite. Identifiants relus ici : fichier
// illisible au rechargement, l'ancien relais du même nom est gardé tel quel.
void amont_regler(struct service *s);
void amont_liberer(struct service *s);
// La connexion d'un relais se ferme (connexion_fermer) : l'essai suivant est prévu.
void amont_connexion_finie(struct connexion *c);
// La requête porte-t-elle le jeton de ce caster (relais vers lui-même) ?
[[nodiscard]] bool amont_boucle(const struct service *s, const struct http_requete *r);

// virtuels.c : état des points de montage virtuels pour le hub (admin-api.md § 6), servi par
// admin.c. Corps JSON (alloué, à libérer par free) ; faux si la mémoire manque. Essais : coût.
[[nodiscard]] bool virtuels_page(struct service *s, char **corps, size_t *n);
// Un rover virtuel vient d'être abonné à une base ou au VBS (near.c, vbs.c ; seul point d'appel) :
// heure du choix, et, si ce n'est pas le premier, une bascule de plus pour `raison` (texte
// constant) : dans l'état des virtuels et dans les métriques (même module des événements éteint).
void virtuels_noter_choix(struct connexion *c, const char *raison);

// acces.c : contrôle des rovers, bannissement, plafond global (extensions).
[[nodiscard]] bool acces_init(struct service *s);
void acces_liberer(struct service *s);
// Réglages tirés de s->cfg (démarrage, une fois écoutes et signaux en place ; rechargement).
void acces_regler(struct service *s);
// Reste-t-il de quoi ouvrir une écoute de plus sans entamer la marge de descripteurs (dont la
// place de l'accept() qui refuse) ? Une écoute ajoutée au rechargement d'un caster à son
// plafond prendrait sinon cette place : EMFILE. Compté sur les descripteurs vraiment ouverts :
// une écoute retirée ne libère sa place qu'une fois fermée (ouvrir_ecoutes). `dans_la_marge` :
// un descripteur libre suffit (rechargement, première écoute nouvelle, un instant).
[[nodiscard]] bool acces_place_pour_une_ecoute(const struct service *s, bool dans_la_marge);
[[nodiscard]] bool acces_banni(struct service *s, const struct adresse *a);
// Compte accepté de ce rover s'il est encore valable dans le fichier en service (même empreinte,
// pas désactivé), sinon nullptr.
[[nodiscard]] const struct compte *acces_compte(const struct service *s, const struct connexion *c);
// Connexion d'une adresse bannie, à l'ouverture : gardée sans réponse GARDES_DUREE_MS (une
// seule par clé de bannissement — adresse IPv4, /64 IPv6 —, la plus récente : la précédente est
// fermée et sa place rendue ; budget à part hors max_clients (acces_regler) ; au-delà,
// fermée aussitôt).
void acces_retenir(struct service *s, evutil_socket_t fd, const struct adresse *a);
// Plafond global atteint ? (journal : une ligne par seconde au plus)
[[nodiscard]] bool acces_plafond(struct service *s);
// Une authentification fausse (source ou rover) de c->client.
void acces_echec(struct connexion *c);
// Contrôle d'un rover qui demande `montage` : 0 s'il est admis (compte noté dans `c`), sinon le
// code de la réponse (401, 403).
[[nodiscard]] int acces_rover(struct connexion *c, const char *montage);
// Session de rover ouverte (flux) : faux si elle n'a pas pu être comptée (mémoire), la session
// est alors refusée. Rendue (place du plafond libérée) dès le début de la fermeture ; fermée.
[[nodiscard]] bool acces_session_ouvrir(struct connexion *c);
void acces_session_rendre(struct connexion *c);
void acces_session_fermer(struct connexion *c);
// Après un rechargement : ferme les sessions de rover que le fichier des comptes refuserait.
void acces_revalider(struct service *s);
// Après un rechargement, avec blocklist_drop_on_reload : prévoit, au tour suivant de la boucle,
// la fermeture des connexions entrantes d'une adresse que la blocklist bloque (quota 0).
void acces_couper_bloquees(struct service *s);

// evenements.c : événements du cœur (docs/contrats/evenements.md). Sans `events_socket` ni
// `clickhouse_url`, chaque fonction ne fait rien.
enum alerte {
	ALERTE_MAX_CLIENTS,
	ALERTE_TABLE_BANS,
	ALERTE_DESCRIPTEURS,
	ALERTE_MEMOIRE,
	ALERTE_CLE,
	ALERTE_TLS,            // poignée de main TLS ratée (étape 9)
	ALERTE_WASM,           // erreurs de modules WebAssembly répétées (wasm_alert_errors)
	ALERTE_WASM_ECART,     // module WebAssembly mis de côté (wasm_disable_after_errors)
	EVENEMENTS_ALERTES,
};
// Bilan d'un rechargement accepté (config.revision).
struct bilan_rechargement {
	const char *gardes[8]; // fichiers relus en erreur, gardés tels qu'avant (EVT_GARDES_MAX)
	size_t nb_gardes;
	size_t ajoutes;        // points de montage ajoutés à sourcetable.dat
	size_t retires;
	// Module WebAssembly configuré mais non chargé par ce rechargement, qu'un précédent ait été
	// gardé (alors aussi dans `gardes`) ou non. Ni publié ni journalisé : sert à ne pas adopter
	// une révision du hub appliquée en partie (api_pb.c).
	bool wasm_regle_absente;
	bool wasm_filtre_absent;
};
// Démarrage (après l'ouverture du journal et la création de la boucle) : une erreur éteint le
// module (journal ERR) sans arrêter le service.
void evenements_demarrer(struct service *s);
void evenements_arreter(struct service *s);
// Descripteur que la prise prendra en se connectant (compté dans la marge de descripteurs).
[[nodiscard]] size_t evenements_reserve(const struct service *s);
void evenements_source_up(struct connexion *c, bool ntrip2, bool chunked);
// Relais amont refusé par l'amont (`raison` : statut_refuse, montage_inconnu, reponse_illisible ;
// `statut` : code HTTP, 0 sans) ; `echecs` : échecs de suite, celui-ci compris. Compté aussi dans
// les métriques.
void evenements_relais_refus(struct connexion *c, const char *montage, const char *raison, int statut,
			     unsigned int echecs);
void evenements_source_down(struct connexion *c, const char *montage, size_t rovers_coupes);
void evenements_rover_connect(struct connexion *c, const char *montage, bool ntrip2);
void evenements_rover_disconnect(struct connexion *c);
// Rover d'un point de montage virtuel passé d'une base à une autre (ni la base, ni la position,
// ni une distance : contrat § 4.3).
void evenements_rover_bascule(struct connexion *c, const char *raison);
// Une GGA d'un rover (ligne sans fin de ligne) : comptée dans les totaux par case.
void evenements_gga(struct connexion *c, const char *ligne, size_t n);
// Refus d'accès ; `compte` (facultatif, `lcompte` octets) : nom lu, jamais un nom qui pourrait
// être un mot de passe (mot_de_passe_faux).
void evenements_refus(struct service *s, uint64_t id, const struct adresse *client, const char *role,
		      const char *montage, const char *compte, size_t lcompte, const char *raison);
// Empreinte du compte d'une source NTRIP 2 acceptée, tant que son nom est en mémoire.
void evenements_noter_compte_source(struct connexion *c, const char *nom, size_t n);
void evenements_ban(struct connexion *c, int64_t duree_s, int64_t echecs);
// Après les réglages d'un rechargement (bannissement désactivé : fins publiées).
void evenements_reglage(struct service *s);
void evenements_rechargement(struct service *s, const char *raison, const struct bilan_rechargement *b);
// Une alerte de plus (une publiée par seconde et par raison au plus, `nombre` cumulé).
void evenements_alerte(struct service *s, enum alerte quoi, uint64_t nombre);
// Alerte d'un module WebAssembly (wasm_erreurs, wasm_mis_de_cote) : comme evenements_alerte, avec
// le crochet et la raison de l'erreur qui la lève (champs `crochet`, `cause`).
void evenements_alerte_wasm(struct service *s, enum alerte quoi, enum wasm_crochet k, enum wasm_erreur r);
// Une erreur d'un module WebAssembly (wasm.regle, wasm.filtre) : une publiée par seconde au plus
// par crochet et par raison, `nombre` cumulé ; `connexion` (EVT_ABSENT : absente) et `montage`
// (ou nullptr) de l'erreur qui la publie.
void evenements_wasm(struct service *s, enum wasm_crochet k, enum wasm_erreur r, int64_t connexion,
		     const char *montage);
// Module mis de côté après `nombre` erreurs de suite (raison mis_de_cote, jamais regroupé : une
// fois par module et par rechargement au plus) ; `montage` : base du filtre, ou nullptr.
void evenements_wasm_ecart(struct service *s, enum wasm_crochet k, const char *montage, uint64_t nombre);
// Action de l'API Protobuf (admin.action, admin-protobuf.md § 7) : `raison` dans la liste du
// contrat ; `montage` (ou nullptr), `rovers_coupes` et `revision` (EVT_ABSENT : absents).
void evenements_admin(struct connexion *c, const char *raison, const char *montage, int64_t rovers_coupes,
		      int64_t revision);

// Compteurs du module des événements pour les métriques (champs evt_* de `e`, laissés à 0 et faux
// s'il est éteint).
void evenements_compteurs(const struct service *s, struct metriques_etat *e);

// Compteurs GELF pour les métriques (0 sans `events_gelf`).
void evenements_gelf_compteurs(const struct service *s, uint64_t *envoyes, uint64_t *jetes);

// Compteurs de l'écriture ClickHouse (docs/extensions/clickhouse.md) ; tout à 0 et faux si elle
// est éteinte.
struct clickhouse_compteurs;
void evenements_clickhouse(const struct service *s, bool *actif, struct clickhouse_compteurs *k);
// Vrai si une clé clickhouse_* lue au démarrage seulement (toutes sauf clickhouse_ttl_days et
// clickhouse_max_mb) diffère entre `cfg` et la configuration en cours.
[[nodiscard]] bool evenements_clickhouse_change(const struct service *s, const struct caster_config *cfg);
// Rechargement : clickhouse_ttl_days et clickhouse_max_mb de la configuration en cours appliqués
// au client ClickHouse (s'il tourne), avec une ligne INFO.
void evenements_clickhouse_regler(struct service *s);

// historique.c : historique des connexions en CSV (docs/extensions/historique-gelf.md § 1). Sans
// `history_csv`, chaque fonction ne fait rien. Rien n'arrête le service : un fichier qui ne
// s'ouvre pas ou ne s'écrit pas fait perdre la ligne (comptée, WARNING une fois par minute).
// Démarrage et rechargement (avant acces_regler : le fichier ouvert est compté dans la part du
// caster) : ouvre, change ou éteint l'historique d'après s->cfg.
void historique_regler(struct service *s);
// Arrêt, après la fermeture des connexions (leurs lignes sont écrites, raison « arret »).
void historique_arreter(struct service *s);
// Début d'une session : rover servi (`montage` demandé), source acceptée (`montage` alimenté).
void historique_rover_debut(struct connexion *c, const char *montage);
void historique_source_debut(struct connexion *c, const char *montage);
// Base servie par un relais amont dont le flux commence : `montage` local, `amont` le point de
// montage demandé à l'amont. Sa ligne est écrite au départ de la base, comme une source.
void historique_relais_debut(struct connexion *c, const char *montage, const char *amont);
// Nom de compte d'une source NTRIP 2 acceptée (avant historique_source_debut).
void historique_compte_source(struct connexion *c, const char *nom, size_t n);
// Le rover est abonné à la base `b` (base servie, gardée jusqu'à la fin).
void historique_base(struct connexion *c, const struct base_vivante *b);
// Fin d'une session (rover : connexion_fermer ; source : base_retirer) : une ligne.
void historique_rover_fin(struct connexion *c);
void historique_source_fin(struct connexion *c);
// La connexion est libérée (connexion_fermer).
void historique_liberer(struct connexion *c);

// admin.c : pages de l'administration `adm/api/v1/*` (métriques, metrics.md ; état des
// virtuels, admin-api.md § 6) : un seul aiguillage ; contrôle d'accès admin_controler (api.c).
// GET d'un chemin (sans « / » ni paramètres) : vrai si une page l'a servi ou refusé (réponse
// partie, connexion en fermeture) ; faux sinon (page éteinte, autre chemin : rien n'est fait).
[[nodiscard]] bool admin_get(struct connexion *c, const char *chemin);
// Texte de la page des métriques (alloué, à libérer par free) ; faux si la mémoire manque.
// Essais : coût.
[[nodiscard]] bool admin_metriques(struct service *s, char **corps, size_t *n);
// Confie `corps` (`n` octets, alloué par malloc) à `sortie` sans le copier : libéré par free
// quand le dernier octet est parti ou la sortie libérée ; si l'ajout échoue (faux, mémoire
// épuisée), libéré aussitôt. Dans tous les cas, `corps` n'est plus à l'appelant.
[[nodiscard]] bool admin_confier(struct evbuffer *sortie, char *corps, size_t n);
// La connexion se ferme : comptée (type, raison, octets).
void admin_noter_fin(struct connexion *c);
// Communs à l'API Protobuf (api_pb.c) : réponse d'erreur courte puis fermeture (comptée) ;
// réponse 200 avec ce corps (alloué, confié) puis fermeture.
void admin_repondre(struct connexion *c, int code, bool defi);
void admin_envoyer(struct connexion *c, const char *type, char *corps, size_t n);

// api_pb.c : API d'administration en Protobuf (docs/contrats/admin-protobuf.md). Sans
// `protobuf_api`, s->api_pb est nul et rien ne change.
// Démarrage (avant les écoutes) : lit le fichier d'état. Faux si l'API est allumée et que ce
// fichier est illisible : le caster refuse alors de démarrer (contrat § 5.3).
[[nodiscard]] bool apipb_demarrer(struct service *s);
void apipb_arreter(struct service *s);
// Le point de montage est-il en quarantaine (source refusée) ? en arrêt d'urgence ?
[[nodiscard]] bool apipb_quarantaine(const struct service *s, const char *montage);
[[nodiscard]] bool apipb_arret_urgence(const struct service *s, const char *montage);
// Requête complète (en-têtes lus) sur le chemin `chemin` (sans « / » ni paramètres) : vrai si
// c'est celui de l'API allumée. `*flux` : vrai si le corps est attendu (état CNX_API_PB) ; faux si
// une réponse est partie (connexion en fermeture).
[[nodiscard]] bool apipb_requete(struct connexion *c, const char *chemin, bool *flux);
// Octets du corps arrivés (état CNX_API_PB). Vrai si le corps n'est pas encore complet (connexion
// vivante, toujours CNX_API_PB) ; faux sinon (réponse partie, ou connexion libérée).
[[nodiscard]] bool apipb_lire(struct connexion *c);
// Un rechargement vient d'être fait ou refusé : noté au journal des révisions.
void apipb_noter_revision(struct service *s, enum api_origine origine, enum api_resultat resultat,
			const struct bilan_rechargement *b);
// Révision donnée par le hub (appliquer_revision avec revision_hub, admin-protobuf.md § 6.1).
// Demande du hub portée par un rechargement : `revision` (jamais 0) ; le reste est rempli par
// apipb_suite_rechargement.
struct demande_hub {
	uint64_t revision;
	bool adoptee;        // révision du hub en vigueur, écrite dans le fichier d'état
	bool etat_non_ecrit; // rechargement complet, mais fichier d'état impossible à écrire
	struct api_refus refus; // rechargement incomplet : ce qui a manqué (api/etat.h)
};
// Un rechargement vient d'être accepté. `h` non nul et `complet` : la révision du hub est adoptée
// (fichier d'état écrit d'abord). Sinon, si une révision du hub était en vigueur, elle est notée
// « modifiée localement » (fichier d'état, ligne WARNING, une fois ; le texte dit si le
// rechargement venait d'ailleurs, ou du hub sans avoir pu être adopté). Sans API Protobuf ni
// révision du hub : rien.
void apipb_suite_rechargement(struct service *s, struct demande_hub *h, bool complet);
// Révision du hub en vigueur (0 : aucune, ou API éteinte) et son drapeau « modifiée localement ».
[[nodiscard]] uint64_t apipb_revision_hub(const struct service *s, bool *modifie_localement);

// diffusion.c : arrêt d'urgence d'une base (api_pb.c). Ses rovers sont coupés (« dropping due to
// emergency stop »), ceux d'un point de montage virtuel envoyés vers une autre base ; rend le
// nombre de rovers coupés. La base reste, sa source aussi.
[[nodiscard]] size_t base_arreter(struct service *s, struct base_vivante *b);

// api.c : API d'administration JSON du caster actuel (admin-api.md § 1 à § 3) : `/adm/api/v1/*`
// (hors `metrics` et `virtual` en GET, servis par admin.c) et l'ancienne `/adm/net`.
// Requête complète (en-têtes lus) pour le chemin `chemin` (sans « / » ni paramètres) : vrai si
// l'API la prend (réponse partie, corps attendu, ou connexion libérée : ne plus y toucher) ;
// faux si ce n'est pas un chemin de l'API (rien n'est fait).
[[nodiscard]] bool api_requete(struct connexion *c, const char *chemin, bool post);
// État CNX_API_CORPS : octets arrivés. Vrai si le corps attend encore sa suite.
[[nodiscard]] bool api_lire_corps(struct connexion *c);
// La connexion se ferme : son POST en attente est effacé et libéré.
void api_liberer(struct connexion *c);
// Une phrase « $..GGA » d'un rover (`n` octets, sans fin de ligne) : comptée, gardée si valide.
void api_noter_gga(struct connexion *c, const char *ligne, size_t n);
// Contrôle du compte d'administration par l'en-tête Authorization seul (celui de `/adm/net`),
// commun à toutes les pages d'administration hors de l'API JSON : métriques, virtuels (admin.c),
// API Protobuf (api_pb.c). Basic ; Bearer avec `admin_header_auth`. 0 si juste, sinon le code
// (401) ; `*defi` : 401 avec WWW-Authenticate. Échec d'une identité lue : acces_echec.
[[nodiscard]] int admin_controler(struct connexion *c, bool *defi);

// service.c
// Rechargement (SIGHUP, ou `POST /adm/api/v1/reload` : `par_api`, sans la ligne « Reloading
// configuration », comme l'actuel) : faux si caster.yaml est refusé (l'ancienne configuration
// reste).
[[nodiscard]] bool service_recharger(struct service *s, bool par_api);
// Rechargement demandé par l'API (comme SIGHUP) ; rend son résultat.
[[nodiscard]] enum api_resultat service_recharger_pb(struct service *s, struct demande_hub *h);
// Contrôle préalable d'une révision du hub, sans rien changer : caster.yaml, mandataires,
// certificats TLS, et chaque fichier que le rechargement relirait (lu dans un objet temporaire,
// puis libéré), modules WebAssembly (fichier et empreinte). Faux si un seul est en défaut :
// `r` les nomme (une ligne ERR par fichier).
[[nodiscard]] bool service_verifier_revision(struct service *s, struct api_refus *r);
[[nodiscard]] bool service_mandataire(const struct service *s, const struct adresse *a);
[[nodiscard]] bool service_exemptee(const struct service *s, const struct adresse *a);
// Adresse du hub qui pilote ce caster (hub_addresses) : jamais coupée par la liste de blocage au
// rechargement (auth.md § 4.3).
[[nodiscard]] bool service_hub(const struct service *s, const struct adresse *a);
// Le point de montage (sans « / ») est-il connu du caster : sourcetable, source.auth, base vivante ?
[[nodiscard]] bool service_montage_connu(struct service *s, const char *montage);
// Dernier « @ » du texte (terminé par un nul), écrit tel quel, encodé « %40 », ou « %25 » (encodage
// double possible) ; nullptr sinon.
[[nodiscard]] const char *service_dernier_arobase(const char *texte);
// Le nom porte-t-il la marque d'identifiants collés dans un chemin : « @ » ou « : », tels quels
// ou encodés (« %40 », « %3A » en toute casse, et « %25 » : encodage double) ? (journaux.md § 2.)
[[nodiscard]] bool service_montage_suspect(const char *montage);
// Rechargement : `nom` ajouté aux fichiers gardés du bilan (une fois chacun).
void bilan_garder(struct bilan_rechargement *b, const char *nom);

// wasm.c : modules WebAssembly (docs/extensions/modules-externes.md § 4). Sans clé wasm_*, rien.
// Démarrage (après evenements_demarrer ; `b` nul) et rechargement (après le changement de s->cfg) :
// modules relus et rechargés ; au rechargement, un module qui ne se charge pas laisse en place le
// précédent du même crochet (même base pour un filtre), noté dans les fichiers gardés de `b`.
void wasm_regler(struct service *s, struct bilan_rechargement *b);
// Contrôle préalable des modules de `cfg`, sans rien changer au service : chaque fichier est lu,
// son empreinte comparée à celle de caster.yaml, puis il est chargé pour de bon dans un objet à
// part, libéré aussitôt (le moteur est démarré pour cela s'il ne l'était pas, puis arrêté).
// `*regle`, `*filtres` : faux si un module de ce crochet est en défaut (une ligne ERR par module).
void wasm_verifier(const struct service *s, const struct caster_config *cfg, bool *regle, bool *filtres);
void wasm_service_liberer(struct service *s);
// Règle d'accès d'un rover que le cœur va servir sur `montage` : vrai si le module le refuse
// (journal, acces.refus « regle_wasm ») ; faux s'il l'admet, s'il n'y a pas de règle, ou en cas
// d'erreur du module (le cœur garde sa décision).
[[nodiscard]] bool wasm_regle_refuse(struct connexion *c, const char *montage);
// Filtre de la base `b` sur le paquet `p` : faux si la trame est retirée ; sinon `q` est le paquet
// à envoyer (`p`, ou la trame rendue par le module, copiée dans `tampon`).
// Vrai si la base `b` a en ce moment un filtre chargé et non mis de côté.
[[nodiscard]] bool wasm_base_filtree(struct service *s, struct base_vivante *b);
[[nodiscard]] bool wasm_filtrer(struct service *s, struct base_vivante *b, const struct rtcm_paquet *p,
				struct rtcm_paquet *q, unsigned char tampon[RTCM_TRAME_MAX]);
// Modules chargés et absents, par crochet (page des métriques).
void wasm_compteurs(const struct service *s, struct metriques_etat *e);

// Secondes d'une horloge monotone (inactivité des rovers : insensible aux changements d'heure).
[[nodiscard]] time_t service_secondes(void);
// Millisecondes de la même horloge (bannissement, garde des connexions bannies).
[[nodiscard]] int64_t service_millisecondes(void);
// Millisecondes Unix (horloge du système : heures écrites par l'API d'administration).
[[nodiscard]] int64_t service_unix_ms(void);

#endif
