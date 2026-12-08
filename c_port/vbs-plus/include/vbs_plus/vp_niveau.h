/*
 * VBS+ : niveau commun des ambiguïtés du réseau, et continuité de phase d'une session.
 *
 * Le problème. La station virtuelle recopie la phase de sa base d'ancrage. D'une base à l'autre,
 * la phase d'un même satellite diffère d'un nombre **entier** de cycles (l'ambiguïté propre à
 * chaque récepteur), plus un terme commun à tous les satellites d'un même signal (horloge et
 * biais du récepteur), que le rover élimine de lui-même. Quand l'ancre change, le rover voit donc
 * chaque phase sauter d'un entier différent par satellite : ses ambiguïtés fixées sont perdues,
 * sans qu'il soit prévenu.
 *
 * La réponse. On tient, pour tout le réseau, une table : pour chaque base, chaque satellite et
 * chaque signal, l'entier K à retirer pour que « phase virtuelle − K » soit la même quelle que
 * soit la base d'ancrage (à la part commune près). Cette table se mesure à chaque époque sur
 * chaque liaison du réseau : les mesures de B, portées sur A avec la correction du réseau, moins
 * les mesures de A, valent un entier par satellite plus une part commune par signal.
 *
 * Ce que cela donne :
 *   - un changement d'ancre sans saut de phase ;
 *   - un repli sur une autre base sans saut de phase quand l'ancre se tait ;
 *   - un saut de cycle d'une base **réparé** pour le rover (l'entier est relu sur les voisines), au
 *     lieu d'être recopié ;
 *   - un contrôle d'intégrité : un écart qui n'est pas entier (fermeture, en cycles, par signal)
 *     désigne le couple (base, satellite, signal) qui ne s'accorde plus avec ses voisines ; ce
 *     signal n'est plus émis tant que le désaccord dure.
 *
 * Part commune d'un signal. Entre deux récepteurs, tous les satellites d'un même signal diffèrent
 * en plus d'une constante (biais de phase et de code propres à chaque récepteur). Un rover qui
 * travaille en différences entre satellites ne la voit pas. Un rover qui estime une seule horloge
 * pour tous ses signaux (le moteur du dépôt est de ceux-là) la voit : à la bascule, ses signaux se
 * décalent les uns par rapport aux autres et il repart. La **session** d'un rover s'en charge :
 * elle compare ce qu'elle va émettre à ce qu'elle a émis l'époque d'avant, signal contre signal de
 * référence (la plus petite bande de la constellation), et retire le décalage quand il saute
 * (ancre ou appui qui change). Pour le rover, il ne reste alors qu'un saut d'horloge, le même sur
 * tous ses signaux, code et phase.
 */
#ifndef VP_NIVEAU_H
#define VP_NIVEAU_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_obs.h"

typedef struct {
    double pose_cycles;      /* écart à l'entier toléré pour poser un niveau (lu sur une voisine) */
    double conflit_cycles;   /* écart à l'entier au-delà duquel deux bases sont en désaccord */
    double oubli_s;          /* un signal qui n'est plus vu depuis ce temps est oublié */
    bool garder_en_desaccord; /* un désaccord sans saut déclaré garde le niveau et retire le signal (au lieu de relire le niveau sur
                               * les voisines) ; mesuré, non retenu : résultats § 4.6 */
} vp_reglages_niveau;
void vp_reglages_niveau_defaut(vp_reglages_niveau *r);

typedef struct vp_niveau vp_niveau;
/* GC_OK, GC_ERR_NULL, GC_ERR_ARG (aucune base, trop de bases), GC_ERR_NOMEM. */
[[nodiscard]] int vp_niveau_creer(vp_niveau **out, const vp_reglages_niveau *r, size_t n_bases);
void vp_niveau_liberer(vp_niveau *n);

/* Une époque. `bases` : les mesures propres de chaque base (nullptr : muette ou écartée), celles
 * que le cœur réseau vient de traiter pour rendre `epoch`. Un signal dont le drapeau de saut est
 * levé perd son niveau, puis le retrouve sur ses voisines si elles s'accordent. */
[[nodiscard]] int vp_niveau_epoque(vp_niveau *n, const ge_net_core *core, const ge_net_epoch *epoch, const ge_epoch_obs *const *bases,
                                   size_t n_bases, const ge_nav_store *nav, double t_s);

/* Niveau d'un signal d'une base : vrai s'il est connu et sûr. `k` : entier à retirer de la phase
 * (cycles). `serie` : numéro de la référence de phase de ce signal ; deux époques de même série
 * sont continues entre elles, quelle que soit la base. */
bool vp_niveau_de(const vp_niveau *n, size_t base, gc_sat sat, gc_signal sig, int64_t *k, uint32_t *serie);

/* Vrai si, à la dernière époque, aucune liaison entre deux de ces bases n'est en désaccord pour ce
 * satellite (quel que soit le signal). Un désaccord sans saut déclaré dit que les entiers du réseau
 * sont faux pour ce satellite sur cette liaison : toute station virtuelle qui s'appuie sur ces
 * bases doit se passer de lui. */
bool vp_niveau_satellite_sain(const vp_niveau *n, const size_t *bases, size_t n_bases, gc_sat sat);

/* Bilan cumulé depuis la création. */
typedef struct {
    uint64_t liaisons;        /* (liaison, époque) mesurées */
    uint64_t mesures;         /* (liaison, satellite, signal, époque) comparées à leur niveau */
    uint64_t poses;           /* niveaux posés sur une voisine (satellite qui se lève, base qui arrive) */
    uint64_t reparations;     /* niveaux relus sur les voisines après un saut de la base (déclaré ou non) */
    uint64_t references;      /* nouvelles références de phase (aucune base ne tenait ce signal) */
    uint64_t conflits;        /* (base, satellite, signal, époque) comparés à une voisine et restés sans niveau : non émis */
    double ecart_max_cycles;  /* plus grand écart à l'entier parmi les mesures accordées */
    double ecart_carre;       /* somme des carrés des écarts à l'entier (cycles²) */
} vp_bilan_niveau;
void vp_niveau_bilan(const vp_niveau *n, vp_bilan_niveau *out);

/* ---- Session d'un rover : continuité de ce qui lui est émis -------------------------------- */

typedef struct vp_session vp_session;
[[nodiscard]] int vp_session_creer(vp_session **out);
void vp_session_liberer(vp_session *s);

/* Rupture voulue : la prochaine émission marque tous ses signaux d'un saut. À appeler quand une
 * base qui servait ce rover vient d'être écartée pour une faute (antenne qui a bougé) : le rover a
 * pu fixer ses ambiguïtés sur des corrections faussées, il doit les reprendre. Une base qui se
 * tait, elle, n'est pas une faute : la continuité est gardée. */
void vp_session_rompre(vp_session *s);

typedef struct {
    bool ancre_changee;   /* la base d'ancrage n'est plus celle de l'émission précédente */
    size_t signaux;       /* signaux émis */
    size_t continus;      /* …dont continus avec l'émission précédente */
    size_t sauts;         /* …dont marqués d'un saut (le rover doit reprendre cette ambiguïté) */
    size_t retires;       /* signaux retirés de l'époque : niveau inconnu ou en désaccord */
    size_t recalages;     /* (constellation, signal) dont la part commune a sauté et a été retirée */
    double recalage_max_m; /* plus grand saut de part commune retiré sur une phase (m) */
} vp_emission;

/* Met une époque fabriquée (vp_fabrique, ancre `ancrage`) au niveau commun : retire l'entier de
 * chaque phase, tient la part commune de chaque signal continue d'une époque à la suivante (phase
 * et code, par rapport au signal de référence de la constellation), pose le drapeau de saut et le temps de verrouillage **de la session** (et non
 * ceux de la base : un saut de la base réparé n'est pas un saut pour le rover ; un changement
 * d'ancre sans série commune en est un), et retire les signaux sans niveau sûr. Si `niveau` est
 * nul, l'époque n'est pas touchée, sauf les drapeaux : tout signal est marqué d'un saut quand
 * l'ancre change (comportement honnête sans table). `appui` : façon dont l'époque a été fabriquée
 * (vp_appui) ; un changement d'appui est, comme un changement d'ancre, une occasion de saut de la
 * part commune. */
[[nodiscard]] int vp_session_emettre(vp_session *s, const vp_niveau *niveau, size_t ancrage, int appui, double t_s, ge_epoch_obs *epoque,
                                     vp_emission *bilan);

#endif
