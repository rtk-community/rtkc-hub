// =====================================================================================
// Support mural paramétrique pour antenne GNSS de base (RTK Community, base expérimentale SSR)
// =====================================================================================
//
// Principe : la rigidité vient du TUBE du commerce (acier/alu) et de la platine ; les pièces
// imprimées servent de berceau, de colliers et de TÊTE DE RÉGLAGE D'APLOMB. Le plastique seul
// flue sous charge permanente : ne lui confiez jamais seul un porte-à-faux long.
//
// Repère de l'assemblage ("repère bras") :
//   - le mur est le plan y = 0, l'extérieur est du côté y > 0 ;
//   - z est vertical (haut), x est latéral ;
//   - l'axe du tube est y, à x = 0, z = 0 ; il part de la face de la platine (y = platine_ep).
//
// Utilisation (une pièce par export, orientée pour l'impression) :
//   openscad -D 'piece="platine"'    -o platine.stl    support-mural.scad
//   openscad -D 'piece="collier"'    -o collier.stl    support-mural.scad   (x4 à imprimer)
//   openscad -D 'piece="embase"'     -o embase.stl     support-mural.scad
//   openscad -D 'piece="plateau"'    -o plateau.stl    support-mural.scad
//   openscad -D 'piece="bras"'       -o bras.stl       support-mural.scad   (variante imprimée)
//   openscad -D 'piece="assemblage"' -o assemblage.png --imgsize=1200,900 support-mural.scad
//
// Découpe laser (pièces plates, export 2D) : sortie = "laser", extension .dxf ou .svg
//   openscad -D 'sortie="laser"' -D 'piece="platine"' -o platine.dxf support-mural.scad
//   openscad -D 'sortie="laser"' -D 'piece="plateau"' -o plateau.dxf support-mural.scad
//   openscad -D 'sortie="laser"' -D 'piece="gousset"' -o gousset.dxf support-mural.scad  (x2 a x4)
//   openscad -D 'sortie="laser"' -D 'piece="planche"' -o planche.dxf support-mural.scad  (les trois)
//
// Toutes les cotes sont en millimètres. Licence : libre (même licence que le dépôt).
// =====================================================================================

/* [Pièce à produire] */
// "assemblage" | "platine" | "collier" | "plateau" | "embase" | "bras"
piece = "assemblage";

/* [Sortie] */
// "3d" : pièces à imprimer / assemblage ; "laser" : pièces plates 2D (platine, plateau,
// gousset, planche) à exporter en DXF pour un découpeur. Épaisseur de la tôle : à donner
// au découpeur (3 à 5 mm inox, 5 à 8 mm aluminium), elle n'est pas dans le dessin 2D.
sortie = "3d";

/* [Qualité de rendu] */
$fn = 72;

/* [Tolérances d'impression] */
// Jeu ajouté au diamètre des trous de vis (mm)
tol_trou = 0.4;
// Jeu ajouté à la cote sur plats des logements d'écrous hexagonaux (mm)
tol_hex = 0.3;
// Jeu ajouté au diamètre du tube dans les gorges et colliers (mm)
tol_tube = 0.5;
// Jeu ajouté au diamètre du logement du niveau à bulle (mm)
tol_niveau = 0.4;
// Jeu ajouté au diamètre du trou du boulon 5/8" (mm). Valeur faible voulue : le jeu inclinerait
// l'axe de l'antenne (0,6 mm de jeu sur 24 mm de guidage = 1,4 degré). Aléser à 16,0 mm si besoin.
tol_boulon = 0.2;
// Chanfrein des arêtes extérieures (mm)
chanfrein = 1.5;

/* [Fixation murale] */
// Diamètre nominal du goujon/cheville (M8 par défaut)
ancrage_d = 8;
// Entraxe horizontal des 4 trous (mm)
entraxe_x = 80;
// Entraxe vertical des 4 trous (mm)
entraxe_z = 120;
// Marge entre l'axe des trous et le bord de la platine (mm)
platine_marge = 22;
// Épaisseur de la platine (mm), ≥ 10
platine_ep = 12;

/* [Bras] */
// "tube" : tube du commerce (recommandé) ; "imprime" : tube imprimé court (dépannage)
bras_mode = "tube";
// Diamètre extérieur du tube du commerce (mm) : 40 par défaut
tube_d = 40;
// Épaisseur de paroi du tube (mm), pour l'affichage seulement
tube_paroi = 3;
// Longueur du tube, de la face de la platine à son extrémité (mm)
bras_long = 400;
// Éloignement minimal exigé : distance mur → axe du boulon d'antenne (mm)
eloignement_min = 300;
// Paroi du tube imprimé (variante "imprime")
bras_imprime_paroi = 6;
// Longueur maximale du tube imprimé (plateau d'impression, mm)
bras_imprime_max = 300;

/* [Berceau et colliers] */
// Épaisseur de paroi des colliers (mm)
collier_ep = 8;
// Longueur d'un collier le long du tube (mm)
collier_long = 28;
// Épaisseur de la bride d'un collier (mm)
collier_bride = 8;
// Diamètre nominal des vis de collier (M6)
vis_collier_d = 6;
// Longueur du berceau sur la platine (mm)
berceau_long = 96;
// Marge entre l'extrémité du berceau et le premier collier (mm)
berceau_marge = 6;
// Surserrage : le collier doit laisser ce jeu visible avec le berceau (mm)
collier_serrage = 0.8;

/* [Tête de réglage d'aplomb] */
// Diamètre de l'embase et du plateau (mm)
tete_d = 140;
// Épaisseur de l'embase (mm)
emb_ep = 12;
// Épaisseur du plateau (mm)
plateau_ep = 12;
// Longueur du socle (tasseau) de l'embase le long du tube (mm)
socle_long = 72;
// Hauteur du socle au-dessus du tube (mm)
socle_haut = 8;
// Rayon d'implantation des vis (mm)
rayon_vis = 54;
// Diamètre nominal des vis de calage (M8 par défaut ; M6 possible)
vis_calage_d = 8;
// Diamètre nominal des vis de maintien (M6)
vis_tenue_d = 6;
// Rondelle d'appui sous le plateau : diamètre et épaisseur (M8 : 16 x 1,6)
rondelle_d = 16;
rondelle_e = 1.6;
// Jeu nominal entre dessus d'embase et dessous de plateau (mm)
jeu_nominal = 20;
// Hauteur du moyeu du plateau sous le plateau (mm)
moyeu_haut = 12;
// Diamètre du moyeu (mm)
moyeu_d = 44;

/* [Embase 5/8"-11 UNC] */
// Diamètre nominal du boulon 5/8" (15,875 mm)
boulon_d = 15.875;
// Cote sur plats de la tête hexagonale 5/8" (15/16" = 23,8125 mm)
boulon_af = 23.8125;
// Hauteur de la tête (27/64" = 10,7 mm)
boulon_tete = 10.7;
// Longueur du boulon sous tête (1,5" = 38,1 mm ; 2" = 50,8 mm)
boulon_long = 38.1;

/* [Pièces métalliques découpées au laser] */
// Goussets soudés entre platine et tube (variante métal) : base et hauteur (mm)
gousset_b = 55;
gousset_h = 70;
// Chanfrein du gousset à l'angle platine / tube, pour passer le cordon de soudure (mm)
gousset_coin = 8;
// Plateau métal : coefficient d'agrandissement de la flèche nord découpée (la lettre N gravée
// n'existe qu'en version imprimée)
fleche_laser_k = 1.5;

/* [Niveau à bulle et marquage nord] */
// Diamètre du niveau à bulle circulaire (mm)
niveau_d = 20;
// Profondeur du logement du niveau (mm)
niveau_h = 6;
// Diamètre de l'antenne (pour que le niveau et la flèche restent visibles hors de son empreinte)
antenne_d = 152;
// Hauteur de l'antenne (affichage seulement)
antenne_h = 67;
// Azimut de la direction « mur → bras » (° depuis le nord, sens horaire).
// Mur orienté plein sud (le bras part vers le sud) : 180.
azimut_bras = 180;
// Profondeur de gravure de la flèche (mm)
gravure = 0.8;

// ------------------------------------------------------------------------------------
// Grandeurs dérivées (ne pas modifier)
// ------------------------------------------------------------------------------------
R_tube = tube_d / 2;
R_bore = R_tube + tol_tube / 2;
R_ext = R_tube + collier_ep;                  // rayon extérieur du collier
x_vis = R_ext + 5;                            // abscisse des vis de collier
x_bride = x_vis + 8;                          // demi-largeur de la bride
x_bloc = x_vis + 11;                          // demi-largeur du berceau et du socle
y_tete = platine_ep + bras_long - socle_long / 2;   // distance mur → axe du boulon
z_haut_emb = R_tube + socle_haut + emb_ep;    // dessus de l'embase (z, repère tête)
z_plateau = z_haut_emb + jeu_nominal;         // dessous du plateau (z, repère tête)

// Écrous métriques (ISO 4032) : cote sur plats et hauteur
function af_ecrou(d) = d == 5 ? 8 : d == 6 ? 10 : d == 8 ? 13 : d == 10 ? 17 : 1.7 * d;
function h_ecrou(d) = d == 5 ? 4 : d == 6 ? 5.2 : d == 8 ? 6.8 : d == 10 ? 8.4 : 0.8 * d;

// Contrôles de conception : le fichier refuse de compiler si une exigence n'est pas tenue
assert(y_tete >= eloignement_min,
       "Éloignement mur-antenne inférieur à eloignement_min : allonger bras_long");
assert(platine_ep >= 10, "platine_ep doit être au moins 10 mm");
assert(bras_mode != "imprime" || bras_long <= bras_imprime_max,
       "Tube imprimé trop long : utiliser un tube du commerce (bras_mode = \"tube\")");
assert(rayon_vis + 8 < tete_d / 2, "rayon_vis trop grand pour le diamètre de la tête");

echo(str("Distance mur -> axe du boulon d'antenne (mm) : ", y_tete));
echo(str("Dépassement du filetage 5/8\" au-dessus du plateau (mm) : ",
         -moyeu_haut + boulon_tete + 0.8 + boulon_long - plateau_ep));

// ------------------------------------------------------------------------------------
// Outils géométriques
// ------------------------------------------------------------------------------------

// Prisme hexagonal (cote sur plats af), axe z, sommets sur ±x
module hexa(af, h) {
    cylinder(d = af / cos(30), h = h, $fn = 6);
}

// Boîte à toutes arêtes chanfreinées ; coin à l'origine, dimensions s = [x, y, z]
module bch(s, c = chanfrein) {
    hull() {
        translate([c, c, 0]) cube([s[0] - 2 * c, s[1] - 2 * c, s[2]]);
        translate([c, 0, c]) cube([s[0] - 2 * c, s[1], s[2] - 2 * c]);
        translate([0, c, c]) cube([s[0], s[1] - 2 * c, s[2] - 2 * c]);
    }
}

// Cylindre chanfreiné aux deux extrémités, axe z, de z = 0 à h
module cyl_ch(d, h, c = chanfrein) {
    hull() {
        translate([0, 0, c]) cylinder(d = d, h = h - 2 * c);
        cylinder(d = d - 2 * c, h = h);
    }
}

// Cylindre d'axe y, de y0 à y0 + l, centré en x = z = 0
module cyl_y(r, y0, l) {
    translate([0, y0, 0]) rotate([-90, 0, 0]) cylinder(r = r, h = l);
}

// Ordonnées (début) des deux colliers d'un berceau de longueur L
function collier_debuts(L) = [berceau_marge, L - berceau_marge - collier_long];

// ------------------------------------------------------------------------------------
// Platine murale + berceau (repère bras ; imprimée dos au plateau)
// ------------------------------------------------------------------------------------
module platine_brut() {
    W = entraxe_x + 2 * platine_marge;
    H = entraxe_z + 2 * platine_marge;
    h_bloc = R_tube + 10;
    ys = collier_debuts(berceau_long);
    difference() {
        union() {
            translate([-W / 2, 0, -H / 2]) bch([W, platine_ep, H], 2);
            // berceau : bloc dont le plan supérieur (z = 0) passe par l'axe du tube
            translate([-x_bloc, platine_ep - 0.01, -h_bloc])
                bch([2 * x_bloc, berceau_long + 0.01, h_bloc]);
        }
        // gorge du tube (moitié basse)
        cyl_y(R_bore, platine_ep, berceau_long + 1);
        // vis de collier : trou traversant et logement d'écrou captif sous le berceau
        for (sx = [-1, 1], y0 = ys) {
            yc = platine_ep + y0 + collier_long / 2;
            translate([sx * x_vis, yc, -h_bloc - 1])
                cylinder(d = vis_collier_d + tol_trou, h = h_bloc + 2);
            translate([sx * x_vis, yc, -h_bloc - 0.01])
                hexa(af_ecrou(vis_collier_d) + tol_hex, h_ecrou(vis_collier_d) + 1);
        }
        // 4 trous de fixation murale, lamage côté extérieur (tête/rondelle)
        for (sx = [-1, 1], sz = [-1, 1]) {
            translate([sx * entraxe_x / 2, -1, sz * entraxe_z / 2])
                rotate([-90, 0, 0]) cylinder(d = ancrage_d + 1 + tol_trou, h = platine_ep + 2);
            translate([sx * entraxe_x / 2, platine_ep - 4, sz * entraxe_z / 2])
                rotate([-90, 0, 0]) cylinder(d = 2.75 * ancrage_d, h = 5);
        }
    }
}

// Platine exportée : à plat sur la face arrière (y devient z)
module platine() {
    rotate([90, 0, 0]) platine_brut();
}

// ------------------------------------------------------------------------------------
// Collier : demi-anneau + bride, orienté pour l'impression (axe du tube vertical)
//   plan de joint : y = 0 ; le demi-anneau occupe y de 0 à R_ext ; axe du tube : z
// ------------------------------------------------------------------------------------
module collier() {
    difference() {
        union() {
            intersection() {
                cylinder(r = R_ext, h = collier_long);
                translate([-R_ext - 1, 0, -1]) cube([2 * R_ext + 2, R_ext + 1, collier_long + 2]);
            }
            translate([-x_bride, 0, 0]) bch([2 * x_bride, collier_bride, collier_long]);
        }
        // alésage légèrement décentré vers le joint : crée le surserrage
        translate([0, -collier_serrage, -1]) cylinder(r = R_bore, h = collier_long + 2);
        // trous des vis de collier
        for (sx = [-1, 1])
            translate([sx * x_vis, -1, collier_long / 2]) rotate([-90, 0, 0])
                cylinder(d = vis_collier_d + tol_trou, h = collier_bride + 2);
    }
}

// ------------------------------------------------------------------------------------
// Embase de la tête (repère tête : origine sur l'axe du tube, z = 0 plan de joint)
//   socle posé sur le tube, disque dessus ; imprimée face supérieure sur le plateau
// ------------------------------------------------------------------------------------
// Disque de l'embase (partie ajoutée) : de z0 à z0 + emb_ep. Partagé avec la tête du support sol.
module tete_disque_ajout(z0) {
    translate([0, 0, z0 - 0.01]) cyl_ch(tete_d, emb_ep + 0.01, 2);
}

// Perçages du disque de l'embase (partie retranchée) : 3 vis de calage à 60/180/300 degrés (trou
// traversant, écrou captif par le haut), 3 vis de maintien à 0/120/240 degrés (trou traversant,
// écrou captif par le dessous). z0 : dessous du disque. Partagé avec la tête du support sol.
module tete_disque_trous(z0) {
    z_haut = z0 + emb_ep;
    for (a = [60, 180, 300]) {
        translate([rayon_vis * sin(a), rayon_vis * cos(a), z0 - 1])
            cylinder(d = vis_calage_d + tol_trou, h = emb_ep + 2);
        translate([rayon_vis * sin(a), rayon_vis * cos(a), z_haut - h_ecrou(vis_calage_d) - 0.8])
            hexa(af_ecrou(vis_calage_d) + tol_hex, h_ecrou(vis_calage_d) + 1.8);
    }
    for (a = [0, 120, 240]) {
        translate([rayon_vis * sin(a), rayon_vis * cos(a), z0 - 1])
            cylinder(d = vis_tenue_d + tol_trou, h = emb_ep + 2);
        translate([rayon_vis * sin(a), rayon_vis * cos(a), z0 - 1])
            hexa(af_ecrou(vis_tenue_d) + tol_hex, h_ecrou(vis_tenue_d) + 1.8);
    }
}

module embase_brut() {
    z_socle = R_tube + socle_haut;
    ys = collier_debuts(socle_long);
    difference() {
        union() {
            translate([-x_bloc, -socle_long / 2, 0]) bch([2 * x_bloc, socle_long, z_socle]);
            tete_disque_ajout(z_socle);
        }
        // gorge du tube, ouverte vers le bas
        cyl_y(R_bore, -socle_long / 2 - 1, socle_long + 2);
        // vis de collier : montées par le bas, écrous captifs logés par le haut du disque
        for (sx = [-1, 1], y0 = ys) {
            yc = -socle_long / 2 + y0 + collier_long / 2;
            translate([sx * x_vis, yc, -1])
                cylinder(d = vis_collier_d + tol_trou, h = z_haut_emb + 2);
            translate([sx * x_vis, yc, z_haut_emb - h_ecrou(vis_collier_d) - 0.8])
                hexa(af_ecrou(vis_collier_d) + tol_hex, h_ecrou(vis_collier_d) + 1.8);
        }
        tete_disque_trous(z_socle);
    }
}

// Embase exportée : retournée, face supérieure plane sur le plateau
module embase() {
    translate([0, 0, z_haut_emb]) rotate([180, 0, 0]) embase_brut();
}

// ------------------------------------------------------------------------------------
// Plateau (repère plateau : z = 0 dessous du disque, moyeu en dessous)
// ------------------------------------------------------------------------------------

// Flèche nord gravée (pointe vers +y), base à y = r0
module fleche_nord(r0) {
    translate([0, r0, 0]) polygon([[-2, 0], [2, 0], [2, 11], [7, 11], [0, 22], [-7, 11], [-2, 11]]);
}
// Lettre N gravée, hauteur 10, largeur 8, base à y = r0
module lettre_n(r0) {
    s = 1.8;
    translate([-4, r0, 0]) {
        square([s, 10]);
        translate([8 - s, 0]) square([s, 10]);
        polygon([[0, 10], [s * 1.4, 10], [8, 0], [8 - s * 1.4, 0]]);
    }
}

module plateau_brut(az = azimut_bras) {
    t = plateau_ep;
    R = tete_d / 2;
    r_niv = antenne_d / 2 + niveau_d / 2 + 4;     // centre du niveau, hors empreinte d'antenne
    tab_niv = niveau_d + 14;
    angles_calage = [60, 180, 300];
    angles_tenue = [0, 120, 240];
    difference() {
        union() {
            cyl_ch(tete_d, t, 2);
            translate([0, 0, -moyeu_haut]) cyl_ch(moyeu_d, moyeu_haut + 1, chanfrein);
            // languette du niveau, côté sud (opposée à la flèche)
            rotate([0, 0, az + 180]) {
                translate([0, r_niv, 0]) cyl_ch(tab_niv, t, chanfrein);
                translate([-tab_niv / 2, R - 6, 0]) bch([tab_niv, r_niv - R + 6, t]);
            }
            // languette de la flèche nord
            rotate([0, 0, az])
                translate([-15, R - 6, 0]) bch([30, 46, t]);
        }
        // boulon 5/8" : trou traversant et logement de la tête hexagonale par le dessous
        translate([0, 0, -moyeu_haut - 1]) cylinder(d = boulon_d + tol_boulon, h = moyeu_haut + t + 2);
        translate([0, 0, -moyeu_haut - 0.01])
            hexa(boulon_af + tol_hex, boulon_tete + 0.8 + 0.01);
        // vis de maintien : trou et lamage (tête + rondelles Belleville)
        for (a = angles_tenue) {
            translate([rayon_vis * sin(a), rayon_vis * cos(a), -1])
                cylinder(d = vis_tenue_d + 1 + tol_trou, h = t + 2);
            translate([rayon_vis * sin(a), rayon_vis * cos(a), t - 8])
                cylinder(d = 14.5, h = 9);
        }
        // logements de rondelle d'appui sous le plateau (au droit des vis de calage)
        for (a = angles_calage)
            translate([rayon_vis * sin(a), rayon_vis * cos(a), -0.01])
                cylinder(d = rondelle_d + tol_trou, h = rondelle_e + 0.2);
        // niveau à bulle
        rotate([0, 0, az + 180])
            translate([0, r_niv, t - niveau_h]) cylinder(d = niveau_d + tol_niveau, h = niveau_h + 1);
        // marquage nord gravé
        rotate([0, 0, az]) translate([0, 0, t - gravure])
            linear_extrude(gravure + 1) {
                fleche_nord(R + 2);
                lettre_n(R + 26);
            }
    }
}

// Plateau exporté : retourné, face supérieure plane sur le plateau d'impression
module plateau(az = azimut_bras) {
    translate([0, 0, plateau_ep]) rotate([180, 0, 0]) plateau_brut(az);
}

// ------------------------------------------------------------------------------------
// Pièces plates pour la découpe laser (2D). Tous les trous sont percés à travers ; l'épaisseur
// de la tôle n'est pas dessinée. Les modules et fonctions ci-dessous sont aussi utilisés par
// support-sol.scad (use <support-mural.scad>).
// ------------------------------------------------------------------------------------

// Rectangle à coins arrondis centré, côtés l x h, rayon r
module rect_arrondi(l, h, r = 4) {
    offset(r = r) square([l - 2 * r, h - 2 * r], center = true);
}

// Platine murale métal : plaque seule, 4 trous de fixation. Le tube (axe y du repère bras) est
// soudé au centre par un serrurier, avec des goussets ; ou bien on garde la platine imprimée.
// Dessin vu de face (côté extérieur), haut de la platine vers +y.
module platine_2d() {
    W = entraxe_x + 2 * platine_marge;
    H = entraxe_z + 2 * platine_marge;
    difference() {
        rect_arrondi(W, H, 5);
        for (sx = [-1, 1], sz = [-1, 1])
            translate([sx * entraxe_x / 2, sz * entraxe_z / 2]) circle(d = ancrage_d + 1 + tol_trou);
    }
}

// Plateau métal : même gabarit de trous que le plateau imprimé. Le trou central laisse passer
// le boulon 5/8" (tête sous le plateau) ; les trois trous de maintien M6 sont traversants ;
// aucun trou aux vis de calage (le dôme appuie sur la tôle) ; la flèche nord est découpée
// (sans îlot) ; le niveau à bulle se colle sur la languette opposée, sans trou.
// az : azimut de l'axe +y de la tête (° depuis le nord, sens horaire).
module plateau_2d(az = azimut_bras) {
    R = tete_d / 2;
    r_niv = antenne_d / 2 + niveau_d / 2 + 4;
    tab_niv = niveau_d + 14;
    k = fleche_laser_k;
    difference() {
        union() {
            circle(d = tete_d);
            rotate(az + 180) {
                translate([0, r_niv]) circle(d = tab_niv);
                translate([-tab_niv / 2, R - 6]) square([tab_niv, r_niv - R + 6]);
            }
            rotate(az) translate([-18, R - 6]) square([36, 54]);
        }
        circle(d = boulon_d + tol_boulon);
        for (a = [0, 120, 240])
            translate([rayon_vis * sin(a), rayon_vis * cos(a)]) circle(d = vis_tenue_d + 1 + tol_trou);
        rotate(az) translate([0, R + 6]) scale([k, k]) polygon([[-2, 0], [2, 0], [2, 11], [7, 11], [0, 22], [-7, 11], [-2, 11]]);
    }
}

// Gousset triangulaire soudé entre une platine et un tube : base b sur la platine, hauteur h le
// long du tube ; l'angle droit est coupé (coin) pour dégager le cordon de soudure.
module gousset_2d(b = gousset_b, h = gousset_h, coin = gousset_coin) {
    polygon([[coin, 0], [b, 0], [0, h], [0, coin]]);
}

// Planche de découpe : platine, plateau et 4 goussets, rangés sans recouvrement
module planche_2d(az = azimut_bras) {
    W = entraxe_x + 2 * platine_marge;
    H = entraxe_z + 2 * platine_marge;
    platine_2d();
    translate([W / 2 + tete_d / 2 + 30, 0]) plateau_2d(az);
    for (i = [0 : 3])
        translate([-W / 2 + i * (gousset_b + 10), -H / 2 - gousset_h - 20]) gousset_2d();
}

// Accès pour support-sol.scad : valeurs de la tête de réglage (use ne transmet pas les variables)
function tete_d_val() = tete_d;
function tete_emb_ep() = emb_ep;
function tete_jeu() = jeu_nominal;
function tete_plateau_ep() = plateau_ep;
function tete_antenne_d() = antenne_d;
function tete_antenne_h() = antenne_h;
function tete_rayon_vis() = rayon_vis;
function tete_vis_calage_d() = vis_calage_d;
function tete_vis_tenue_d() = vis_tenue_d;
function tete_moyeu_haut() = moyeu_haut;
function tete_boulon_d() = boulon_d;
function tete_boulon_tete() = boulon_tete;
function tete_boulon_long() = boulon_long;
function tete_collier_ep() = collier_ep;

// ------------------------------------------------------------------------------------
// Variante : tube imprimé court (déconseillé pour une base de référence)
// ------------------------------------------------------------------------------------
module bras() {
    // à plat sur le plateau d'impression, axe selon x
    translate([0, 0, R_tube]) rotate([0, 90, 0])
        difference() {
            cylinder(d = tube_d, h = bras_long);
            translate([0, 0, -1]) cylinder(d = tube_d - 2 * bras_imprime_paroi, h = bras_long + 2);
        }
}

// ------------------------------------------------------------------------------------
// Assemblage (aperçu ; la quincaillerie est en transparence)
// ------------------------------------------------------------------------------------

// Collier posé sur un bloc dont le plan de joint est z = 0, début à y0 (sens +y)
module collier_pose(y0) {
    translate([0, y0 + collier_long, collier_serrage]) rotate([90, 0, 0]) collier();
}

module assemblage() {
    ys_p = collier_debuts(berceau_long);
    ys_e = collier_debuts(socle_long);
    // mur (fantôme)
    color("silver", 0.25) translate([-100, -40, -140]) cube([200, 40, 280]);
    // platine et berceau
    color("steelblue") platine_brut();
    // colliers de la platine
    for (y0 = ys_p) color("lightsteelblue") collier_pose(platine_ep + y0);
    // tube (fantôme) ou bras imprimé
    if (bras_mode == "tube")
        color("gray", 0.55) translate([0, platine_ep, 0]) rotate([-90, 0, 0])
            difference() {
                cylinder(r = R_tube, h = bras_long);
                translate([0, 0, -1]) cylinder(r = R_tube - tube_paroi, h = bras_long + 2);
            }
    else
        color("orange") translate([0, platine_ep, 0]) rotate([-90, 0, 0])
            difference() {
                cylinder(r = R_tube, h = bras_long);
                translate([0, 0, -1]) cylinder(r = R_tube - bras_imprime_paroi, h = bras_long + 2);
            }
    // tête
    translate([0, y_tete, 0]) {
        color("seagreen") embase_brut();
        for (y0 = ys_e)
            color("lightsteelblue") mirror([0, 0, 1]) collier_pose(-socle_long / 2 + y0);
        // vis de calage (fantômes) et vis de maintien
        for (a = [60, 180, 300])
            color("dimgray") translate([rayon_vis * sin(a), rayon_vis * cos(a), R_tube + socle_haut - 14])
                cylinder(d = vis_calage_d, h = z_plateau + 2 - (R_tube + socle_haut - 14));
        for (a = [0, 120, 240])
            color("dimgray") translate([rayon_vis * sin(a), rayon_vis * cos(a), z_haut_emb - emb_ep - 2])
                cylinder(d = vis_tenue_d, h = z_plateau + plateau_ep - (z_haut_emb - emb_ep - 2) - 1);
        // plateau
        translate([0, 0, z_plateau]) {
            color("darkorange") plateau_brut();
            // boulon 5/8" (fantôme)
            color("dimgray") translate([0, 0, -moyeu_haut + boulon_tete + 0.8])
                cylinder(d = boulon_d, h = boulon_long);
            // antenne (fantôme) posée sur le plateau
            color("white", 0.3) translate([0, 0, plateau_ep]) cylinder(d = antenne_d, h = antenne_h);
        }
    }
}

// ------------------------------------------------------------------------------------
// Sélection de la pièce
// ------------------------------------------------------------------------------------
if (sortie == "laser") {
    if (piece == "platine") platine_2d();
    else if (piece == "plateau") plateau_2d();
    else if (piece == "gousset") gousset_2d();
    else if (piece == "planche") planche_2d();
    else echo("sortie = \"laser\" : choisir piece = platine, plateau, gousset ou planche");
} else {
    if (piece == "assemblage") assemblage();
    else if (piece == "platine") platine();
    else if (piece == "collier") collier();
    else if (piece == "plateau") plateau();
    else if (piece == "embase") embase();
    else if (piece == "bras") bras();
    else echo("Valeur de 'piece' inconnue : choisir assemblage, platine, collier, plateau, embase ou bras");
}
