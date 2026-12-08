// Support d'antenne GNSS en mât mural coulissant (pignon, façade) — base expérimentale SSR.
// Remplace le support mural à bras (support-mural.scad) à la demande du propriétaire (6/11) :
// tube rond vertical tenu par deux pattes à déport (4 points de fixation au mur), tube intérieur
// coulissant pour dépasser le faîtage, câble d'antenne dans le tube, niveaux à bulle sur le mât et
// sur la platine, platine réglable en inclinaison (3 vis à 120°) et en orientation (trous oblongs).
//
// Pièces 3D : piece = "assemblage" | "tete" (vue éclatée) | "patte" | "manchon" (avec le disque
// d'embase) | "plateau" | "niveau_mat" | "bouchon".
// Découpe laser (sortie = "laser") : "patte_platine", "patte_flasque", "patte_plaque",
// "patte_gousset", "plateau", "embase", "planche" (tout en une planche).
// Unités : mm. OpenSCAD 2021.01.

piece = "assemblage";
sortie = "3d";

/* [Tubes] */
// Tube extérieur fixé au mur : Ø 50 × 2 (mât télescopique d'antenne du commerce, acier galvanisé
// ou aluminium ; un couple Ø 40/35 convient aussi pour une sortie courte)
tube_ext_d = 50;
tube_ext_e = 2;
tube_ext_long = 1500;
// Tube intérieur coulissant : Ø 45 × 2 (jeu de 0,5 mm au rayon dans le Ø 50 × 2)
tube_int_d = 45;
tube_int_e = 2;
tube_int_long = 1500;
// Sortie du tube intérieur au-dessus du tube extérieur (réglée sur place pour dépasser le faîtage)
sortie_int = 800;
// Recouvrement minimal des deux tubes (absolu, et fraction de la sortie)
recouvrement_min = 300;
recouvrement_frac = 0.4;
// Trous de goupille du tube intérieur (sécurité, Ø et pas)
goupille_d = 8;
goupille_pas = 100;

/* [Fixation au mur] */
// Distance mur → axe du mât (passer l'avant-toit, la gouttière, l'enduit)
deport = 150;
// Hauteur de la patte basse au-dessus du bas du tube extérieur
z_patte_basse = 100;
// Entraxe vertical des deux pattes
entraxe_pattes = 800;
// Platine murale de patte : largeur, hauteur, épaisseur ; 2 chevilles par patte (4 en tout)
patte_l = 90;
patte_h = 160;
patte_ep = 8;
cheville_d = 10;
entraxe_chevilles = 110;
// Oblongs verticaux : réglage d'aplomb (± mm)
oblong = 8;
// Flasque (bras) de la patte : épaisseur et hauteur
flasque_ep = 8;
flasque_h = 70;

/* [Limites] */
// Hauteur libre (patte haute → plateau) au-delà de laquelle des haubans sont exigés
libre_max_sans_hauban = 1600;
haubans = false;

/* [Tête et platine] */
tete_d = 140;
emb_ep = 12;
plateau_ep = 10;
manchon_long = 70;
manchon_paroi = 6;
rayon_vis = 54;
vis_calage_d = 8;
vis_tenue_d = 6;
jeu_nominal = 18;
// Orientation : oblongs de ± ce nombre de degrés autour des vis de maintien
azimut_reglage = 20;
// Fenêtre de sortie du câble sous la platine (largeur, hauteur)
fenetre_l = 22;
fenetre_h = 34;
// Boulon d'antenne 5/8"-11 UNC (creux possible : alésage du câble)
boulon_d = 15.875;
boulon_af = 23.8125;
boulon_tete = 10.7;
// Niveaux à bulle : circulaire sur le plateau ; tubulaires sur le mât (2 axes)
niveau_d = 20;
niveau_h = 6;
niveau_tube_d = 12;
niveau_tube_l = 45;
antenne_d = 152;
antenne_h = 67;

/* [Impression] */
tol_trou = 0.4;
tol_tube = 0.5;
tol_hex = 0.3;
chanfrein = 1.5;

$fn = 72;

// ------------------------------------------------------------------------------------
// Grandeurs dérivées et contrôles
// ------------------------------------------------------------------------------------
z_patte_haute = z_patte_basse + entraxe_pattes;
z_haut_ext = tube_ext_long;
z_haut_int = z_haut_ext + sortie_int;
z_bas_int = z_haut_int - tube_int_long;
recouvrement = z_haut_ext - z_bas_int;
recouvrement_exige = max(recouvrement_min, recouvrement_frac * sortie_int);
z_tete = z_haut_int;                                  // dessus du tube intérieur
z_plateau = z_tete + emb_ep + jeu_nominal;            // dessous du plateau
libre = z_plateau - z_patte_haute;

assert(tube_int_d + 2 * 0.2 < tube_ext_d - 2 * tube_ext_e,
       "le tube intérieur ne coulisse pas dans le tube extérieur");
assert(recouvrement >= recouvrement_exige,
       str("recouvrement des tubes ", recouvrement, " mm < ", recouvrement_exige,
           " mm : allonger le tube intérieur ou réduire la sortie"));
assert(z_bas_int > z_patte_basse + 60,
       "le tube intérieur descend sous la patte basse : il bloquerait le passe-câble");
assert(z_patte_haute + 60 < z_haut_ext, "patte haute trop près du haut du tube extérieur");
assert(entraxe_pattes >= max(400, libre / 2),
       str("entraxe des pattes ", entraxe_pattes, " mm trop court pour ", libre,
           " mm de hauteur libre (au moins la moitié)"));
assert(haubans || libre <= libre_max_sans_hauban,
       str("hauteur libre ", libre, " mm au-delà de ", libre_max_sans_hauban,
           " mm : haubans exigés (haubans = true)"));
assert(x_plaque - patte_ep >= 60, "déport trop court pour la flasque et l'étrier");

echo(str("Recouvrement ", recouvrement, " mm (exigé ", recouvrement_exige, ") ; hauteur libre ",
         libre, " mm ; plateau à ", z_plateau, " mm du bas du tube extérieur"));

// ------------------------------------------------------------------------------------
// Outils
// ------------------------------------------------------------------------------------
function af_ecrou(d) = d == 6 ? 10 : d == 8 ? 13 : d == 10 ? 17 : 1.7 * d;
function h_ecrou(d) = d == 6 ? 5.2 : d == 8 ? 6.8 : d == 10 ? 8.4 : 0.8 * d;
module hexa(af, h) { cylinder(d = af / cos(30), h = h, $fn = 6); }
module cyl_ch(d, h, c = chanfrein) {
    hull() {
        translate([0, 0, c]) cylinder(d = d, h = h - 2 * c);
        cylinder(d = d - 2 * c, h = h);
    }
}
module tube(d, e, l) { difference() { cylinder(d = d, h = l); translate([0, 0, -1]) cylinder(d = d - 2 * e, h = l + 2); } }
module rect_arrondi(l, h, r = 4) {
    translate([r, r]) offset(r) square([l - 2 * r, h - 2 * r]);
}
module oblong_2d(d, course) {
    hull() for (s = [-1, 1]) translate([0, s * course / 2]) circle(d = d);
}

// ------------------------------------------------------------------------------------
// Patte à déport (mur dans le plan x = 0, mât en x = deport). Platine murale verticale, deux
// chevilles dans des oblongs horizontaux (aplomb latéral ; avant-arrière par cales sous la
// platine) ; flasque horizontale soudée, gousset dessous ; plaque d'étrier verticale au bout,
// deux boulons en U (M8) serrent le mât contre une cale en V. Deux pattes : 4 points au mur.
// ------------------------------------------------------------------------------------
etrier_d = 8;                                  // boulons en U M8
etrier_r = tube_ext_d / 2 + etrier_d / 2 + 1;  // rayon intérieur du U, à l'axe des branches
etrier_z = 16;                                 // demi-écart vertical des deux U
flasque_l = 70;                                // largeur de la flasque (y)
cale_v = 12;                                   // épaisseur de la cale en V
x_plaque = deport - tube_ext_d / 2 - cale_v - patte_ep;   // face mur de la plaque d'étrier
plaque_l = 2 * etrier_r + 2 * etrier_d + 10;
plaque_h = 2 * etrier_z + 2 * etrier_d + 14;

module patte_platine_2d() {
    // repère : x 2D = y (largeur), y 2D = z (hauteur)
    difference() {
        translate([-patte_l / 2, -patte_h / 2]) rect_arrondi(patte_l, patte_h, 6);
        for (s = [-1, 1]) translate([0, s * entraxe_chevilles / 2])
            hull() for (dy = [-oblong, oblong]) translate([dy, 0]) circle(d = cheville_d + 1);
    }
}
module patte_flasque_2d() {
    // repère : x 2D = x (du mur vers la plaque d'étrier), y 2D = y
    difference() {
        translate([0, -flasque_l / 2]) square([x_plaque - patte_ep, flasque_l]);
        translate([(x_plaque - patte_ep) / 2, 0]) circle(d = 18);   // allègement
    }
}
module patte_plaque_2d() {
    // repère : x 2D = y, y 2D = z ; 4 trous des branches des deux U
    difference() {
        translate([-plaque_l / 2, -plaque_h / 2]) rect_arrondi(plaque_l, plaque_h, 5);
        for (sy = [-1, 1], sz = [-1, 1]) translate([sy * etrier_r, sz * etrier_z]) circle(d = etrier_d + 1);
    }
}
module patte_gousset_2d() {
    // repère : x 2D = x, y 2D = profondeur sous la flasque
    polygon([[0, 0], [x_plaque - patte_ep - 10, 0], [0, patte_h / 2 - 12]]);
}
module patte() {
    color("silver") {
        rotate([90, 0, 90]) linear_extrude(patte_ep) patte_platine_2d();
        translate([patte_ep, 0, -flasque_ep / 2]) linear_extrude(flasque_ep) patte_flasque_2d();
        translate([patte_ep, flasque_ep / 4, -flasque_ep / 2]) rotate([90, 0, 0]) mirror([0, 1, 0])
            linear_extrude(flasque_ep / 2) patte_gousset_2d();
        translate([x_plaque, 0, 0]) rotate([90, 0, 90]) linear_extrude(patte_ep) patte_plaque_2d();
    }
    color("dimgray") {
        // cale en V
        translate([x_plaque + patte_ep, -etrier_r + etrier_d, -plaque_h / 2 + 4])
            cube([cale_v, 2 * etrier_r - 2 * etrier_d, plaque_h - 8]);
        // boulons en U : demi-tore autour du mât, branches à travers la plaque, écrous côté mur
        for (sz = [-1, 1]) translate([deport, 0, sz * etrier_z]) {
            rotate([0, 0, -90]) rotate_extrude(angle = 180, $fn = 48) translate([etrier_r, 0]) circle(d = etrier_d);
            for (sy = [-1, 1]) translate([0, sy * etrier_r, 0]) rotate([0, -90, 0])
                cylinder(d = etrier_d, h = deport - x_plaque + 14);
            for (sy = [-1, 1]) translate([x_plaque - deport - 8, sy * etrier_r, 0]) rotate([0, 90, 0])
                hexa(13, 7);
        }
    }
}

// ------------------------------------------------------------------------------------
// Tête : manchon emboîté sur le tube intérieur (3 vis pointeau M6), disque d'embase (3 vis de
// calage à 120° : inclinaison sur deux axes), fenêtre de sortie du câble, plateau orientable.
// Repère : z = 0 dessus du tube intérieur.
// ------------------------------------------------------------------------------------
module manchon() {
    di = tube_int_d + tol_tube;
    difference() {
        union() {
            translate([0, 0, -manchon_long]) cyl_ch(di + 2 * manchon_paroi, manchon_long + 0.01);
            cyl_ch(tete_d, emb_ep, 2);
        }
        translate([0, 0, -manchon_long - 1]) cylinder(d = di, h = manchon_long + 1);
        // passage du câble au centre et fenêtre latérale de sortie
        translate([0, 0, -1]) cylinder(d = tube_int_d - 2 * tube_int_e, h = emb_ep + 2);
        translate([0, 0, emb_ep / 2]) rotate([0, 90, 0]) translate([0, 0, 0]) hull() {
            translate([0, -fenetre_l / 2 + fenetre_l / 4, 0]) cylinder(d = fenetre_l / 2, h = tete_d);
            translate([0, fenetre_l / 2 - fenetre_l / 4, 0]) cylinder(d = fenetre_l / 2, h = tete_d);
        }
        // vis pointeau M6 à 120°, écrous captifs
        for (a = [0, 120, 240]) rotate([0, 0, a + 60])
            translate([0, 0, -manchon_long / 2]) rotate([0, 90, 0]) {
                cylinder(d = 6 + tol_trou, h = di);
                translate([0, 0, di / 2 + 1]) hexa(af_ecrou(6) + tol_hex, h_ecrou(6) + 0.5);
            }
        // vis de calage (inclinaison) à 60/180/300°, vis de tenue à 0/120/240°
        for (a = [60, 180, 300]) translate([rayon_vis * sin(a), rayon_vis * cos(a), -1]) {
            cylinder(d = vis_calage_d + tol_trou, h = emb_ep + 2);
            translate([0, 0, emb_ep - h_ecrou(vis_calage_d) + 0.2]) hexa(af_ecrou(vis_calage_d) + tol_hex, h_ecrou(vis_calage_d) + 1);
        }
        for (a = [0, 120, 240]) translate([rayon_vis * sin(a), rayon_vis * cos(a), -1]) {
            cylinder(d = vis_tenue_d + tol_trou, h = emb_ep + 2);
            hexa(af_ecrou(vis_tenue_d) + tol_hex, h_ecrou(vis_tenue_d) + 1);
        }
    }
}
module plateau_2d() {
    R = tete_d / 2;
    difference() {
        union() {
            circle(r = R);
            // languette du niveau (sud) et flèche nord
            translate([-15, -R - 18]) rect_arrondi(30, 30, 6);
            translate([-6, R - 4]) square([12, 26]);
        }
        circle(d = boulon_d + 0.4);
        // oblongs d'orientation autour des vis de tenue (± azimut_reglage)
        for (a = [0, 120, 240]) for (k = [-azimut_reglage : 2 : azimut_reglage])
            hull() for (dk = [0, 2]) let(b = a + k + dk)
                if (k + dk <= azimut_reglage) translate([rayon_vis * sin(b), rayon_vis * cos(b)]) circle(d = vis_tenue_d + 1);
        translate([0, -R - 3]) circle(d = niveau_d + 0.4);
    }
}
module plateau() {
    difference() {
        linear_extrude(plateau_ep) plateau_2d();
        // logement du niveau circulaire (fond plein en impression ; collé en version tôle)
        translate([0, -tete_d / 2 - 3, plateau_ep - niveau_h]) cylinder(d = niveau_d + 0.4, h = niveau_h + 1);
    }
}
module embase_2d() {
    difference() {
        circle(d = tete_d);
        circle(d = tube_int_d - 2 * tube_int_e);
        for (a = [60, 180, 300]) translate([rayon_vis * sin(a), rayon_vis * cos(a)]) circle(d = vis_calage_d + 0.4);
        for (a = [0, 120, 240]) translate([rayon_vis * sin(a), rayon_vis * cos(a)]) circle(d = vis_tenue_d + 0.4);
    }
}

// Pince de niveau sur le mât : deux niveaux tubulaires à 90° (aplomb sur deux axes)
module niveau_mat() {
    di = tube_ext_d + tol_tube;
    difference() {
        union() {
            cylinder(d = di + 10, h = 30);
            for (a = [0, 90]) rotate([0, 0, a]) translate([di / 2 + 3, -niveau_tube_l / 2, 0])
                cube([niveau_tube_d + 4, niveau_tube_l, 30]);
        }
        translate([0, 0, -1]) cylinder(d = di, h = 32);
        // fente de serrage et vis M5
        rotate([0, 0, 225]) translate([0, -1.5, -1]) cube([di, 3, 32]);
        for (a = [0, 90]) rotate([0, 0, a]) translate([di / 2 + 5 + niveau_tube_d / 2, 0, 30 - niveau_tube_d / 2 - 2])
            rotate([90, 0, 0]) translate([0, 0, -niveau_tube_l / 2 - 1]) cylinder(d = niveau_tube_d + 0.4, h = niveau_tube_l + 2);
    }
}

// Bouchon passe-câble (TPU), à glisser dans le trou Ø 20 du tube extérieur
module bouchon() {
    difference() {
        union() { cylinder(d = 20, h = 6); cylinder(d = 26, h = 2); }
        translate([0, 0, -1]) cylinder(d = 8, h = 8);
        translate([-0.4, 0, -1]) cube([0.8, 14, 8]);
    }
}

// ------------------------------------------------------------------------------------
// Assemblage
// ------------------------------------------------------------------------------------
// Pignon (indication) : mur jusqu'à l'égout, puis rampants jusqu'au faîtage, à la hauteur du haut
// du tube extérieur ; le mât est posé contre le pignon, près du faîtage.
module mur() {
    egout = z_patte_haute + 150;
    faitage = z_haut_ext - 40;
    demi = 1100;
    color([0.85, 0.83, 0.8]) rotate([90, 0, 90]) translate([0, 0, -120]) linear_extrude(120)
        polygon([[-demi, -150], [demi, -150], [demi, egout], [0, faitage], [-demi, egout]]);
    // tuiles du rampant (indication)
    color([0.6, 0.35, 0.3]) for (s = [-1, 1]) hull() {
        translate([-160, s * (demi + 60), egout - 10]) cube([200, 1, 25]);
        translate([-160, 0, faitage]) cube([200, 1, 25]);
    }
}
module assemblage() {
    mur();
    for (z = [z_patte_basse, z_patte_haute]) translate([0, 0, z]) patte();
    translate([deport, 0, 0]) {
        color("gainsboro") tube(tube_ext_d, tube_ext_e, tube_ext_long);
        color("lightsteelblue") translate([0, 0, z_bas_int]) tube(tube_int_d, tube_int_e, tube_int_long);
        // collier de blocage en haut du tube extérieur
        color("dimgray") translate([0, 0, z_haut_ext - 40]) tube(tube_ext_d + 12, 6, 40);
        // passe-câble
        color("black") translate([-tube_ext_d / 2 - 1, 0, z_patte_basse + 120]) rotate([0, 90, 0]) cylinder(d = 26, h = 3);
        // pince de niveau sur le mât
        color("orange") translate([0, 0, z_patte_haute + 120]) niveau_mat();
        // tête et antenne
        translate([0, 0, z_tete]) {
            color("seagreen") manchon();
            color("gold") translate([0, 0, emb_ep + jeu_nominal]) plateau();
            color("white") translate([0, 0, emb_ep + jeu_nominal + plateau_ep + 12]) cylinder(d = antenne_d, h = antenne_h);
        }
    }
}

// ------------------------------------------------------------------------------------
// Sorties
// ------------------------------------------------------------------------------------
if (sortie == "laser") {
    if (piece == "patte_platine") patte_platine_2d();
    else if (piece == "patte_flasque") patte_flasque_2d();
    else if (piece == "patte_gousset") patte_gousset_2d();
    else if (piece == "patte_plaque") patte_plaque_2d();
    else if (piece == "plateau") plateau_2d();
    else if (piece == "embase") embase_2d();
    else if (piece == "planche") {
        // 2 platines murales, 2 flasques, 2 plaques d'étrier, 2 goussets, plateau, embase
        for (i = [0, 1]) translate([i * (patte_l + 10), 0]) patte_platine_2d();
        for (i = [0, 1]) translate([2 * (patte_l + 10), -95 + i * (flasque_l + 10)]) patte_flasque_2d();
        for (i = [0, 1]) translate([2 * (patte_l + 10) + 20 + plaque_l / 2 + i * (plaque_l + 10), 100]) patte_plaque_2d();
        for (i = [0, 1]) translate([2 * (patte_l + 10) + i * (x_plaque - patte_ep), 150]) patte_gousset_2d();
        translate([2 * (patte_l + 10) + x_plaque + 110, 60]) plateau_2d();
        translate([2 * (patte_l + 10) + x_plaque + 110, -120]) embase_2d();
    }
} else {
    if (piece == "assemblage") assemblage();
    else if (piece == "patte") patte();
    else if (piece == "manchon") manchon();
    else if (piece == "plateau") plateau();
    else if (piece == "niveau_mat") niveau_mat();
    else if (piece == "bouchon") bouchon();
    else if (piece == "tete") {
        // Vue éclatée de la tête : haut du tube intérieur, manchon et embase, plateau, antenne.
        color("lightsteelblue") translate([0, 0, -200]) tube(tube_int_d, tube_int_e, 200);
        color("seagreen") manchon();
        color("gold") translate([0, 0, emb_ep + 60]) plateau();
        color("white", 0.6) translate([0, 0, emb_ep + 60 + plateau_ep + 70]) cylinder(d = antenne_d, h = antenne_h);
        for (a = [60, 180, 300]) color("black") translate([rayon_vis * sin(a), rayon_vis * cos(a), -10]) cylinder(d = vis_calage_d, h = emb_ep + 50);
    }
}
