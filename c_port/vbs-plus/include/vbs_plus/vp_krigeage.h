/*
 * VBS+ : interpolation par covariance spatiale (krigeage universel à dérive plane).
 *
 * L'interpolation plane (triangle du rover, ou plan des moindres carrés sur toutes les bases)
 * suppose que l'erreur du réseau est un plan sur toute l'étendue des bases. Le krigeage garde la
 * pente d'ensemble (la « dérive », un plan) et y ajoute une part locale : les bases proches du
 * point pèsent plus que les bases lointaines, d'autant plus que le champ est irrégulier. Il passe
 * exactement par les valeurs des bases.
 *
 * Variogramme : γ(h) = h^expo, 0 < expo < 2 (modèle en puissance, sans palier : il n'y a pas de
 * portée à régler, et le résultat ne dépend pas de l'unité des distances). Les poids ne dépendent
 * que de la géométrie des bases et du point : ils se calculent une fois par époque et par jeu de
 * bases, pas par satellite.
 *
 * Mesuré au banc, non retenu comme réglage (résultats § 7.4) : à la place du triangle, il fait entrer
 * toutes les bases dans la station virtuelle de chaque rover, et le défaut d'une base atteint alors
 * des rovers que le triangle en protégeait. Le module reste, pour les options du banc.
 *
 * Références (à vérifier) : Matheron, « Principles of geostatistics », Economic Geology, 1963 ;
 * Wanninger, « Improved ambiguity resolution by regional differential modelling of the
 * ionosphere », ION GPS 1995 ; Odijk, van der Marel et Song, « Precise GPS positioning by applying
 * ionospheric corrections from an active control network », GPS Solutions, 2000.
 */
#ifndef VP_KRIGEAGE_H
#define VP_KRIGEAGE_H

#include <stddef.h>

#define VP_KRIGEAGE_MAX 32   /* points au plus */
#define VP_KRIGEAGE_EXPO 1.9 /* exposant qui donne la plus petite erreur sur un front, hors banc (résultats § 7.3) */

/* Poids des `n` points (est, nord, en mètres) pour le point `p` : la valeur interpolée est
 * Σ poids[k] · valeur[k]. Les poids somment à 1 et reproduisent exactement tout plan
 * (Σ poids·est = est du point, de même au nord). `variance` (facultatif) : variance de krigeage,
 * dans l'unité du variogramme (m^expo) ; elle grandit quand le point s'éloigne des bases.
 * GC_OK ; GC_NONE (moins de trois points, plus de VP_KRIGEAGE_MAX, points alignés ou confondus,
 * exposant hors de ]0, 2[) ; GC_ERR_NULL. */
[[nodiscard]] int vp_krigeage_poids(const double (*pts)[2], size_t n, const double p[2], double expo, double *poids,
                                    double *variance);

/* Validation croisée : chaque point est prédit par les autres ; `pire` et `rms` reçoivent le plus
 * grand écart et l'écart quadratique moyen entre la valeur prédite et la valeur du point. C'est
 * une mesure directe de l'erreur d'interpolation à l'échelle de la maille. Il faut au moins quatre
 * points. Mêmes codes. */
[[nodiscard]] int vp_krigeage_croise(const double (*pts)[2], const double *valeurs, size_t n, double expo, double *pire,
                                     double *rms);

#endif
