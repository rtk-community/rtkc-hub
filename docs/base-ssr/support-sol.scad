// =====================================================================================
// Support sol / toit-terrasse paramétrique pour antenne GNSS de base (RTK Community, SSR)
// =====================================================================================
//
// Principe : une semelle plate (tôle découpée au laser) porte un mât court en tube du commerce
// (acier galvanisé, inox ou aluminium), tenu par quatre goussets soudés. En tête : la MÊME tête
// de réglage d'aplomb que le support mural (disque + trois vis de calage + plateau + boulon
// 5/8"-11), réutilisée par « use <support-mural.scad> ». Un manchon imprimé coiffe le tube et
// porte le disque. Un haubanage de quatre câbles est optionnel (mât de plus de 600 mm).
//
// Deux modes de fixation de la semelle (variable fixation) :
//   - "lestee"    : semelle de 600 mm posée sur le sol ou sur une toiture-terrasse, quatre
//                   dalles béton posées dans les quatre quadrants (rien n'est percé) ;
//   - "chevillee" : platine de 280 mm chevillée (4 x M10) dans une dalle béton ou une
//                   embase maçonnée.
//
// Repère : z vertical (haut), axe du mât en x = y = 0 ; le nord est du côté +y quand
// azimut_tete = 0. Tolérances de la tête, du plateau et du boulon : celles de
// support-mural.scad (une variable -D de la ligne de commande ne s'applique qu'à ce fichier).
//
// Utilisation (une pièce par export) :
//   openscad -D 'piece="semelle"'    -o semelle.stl    support-sol.scad
//   openscad -D 'piece="gousset"'    -o gousset.stl    support-sol.scad   (x4)
//   openscad -D 'piece="collerette"' -o collerette.stl support-sol.scad   (haubans)
//   openscad -D 'piece="manchon"'    -o manchon.stl    support-sol.scad   (imprimé)
//   openscad -D 'piece="plateau"'    -o plateau.stl    support-sol.scad   (imprimé)
//   openscad -D 'piece="assemblage"' -o assemblage.png --imgsize=1200,900 support-sol.scad
// Découpe laser (DXF) :
//   openscad -D 'sortie="laser"' -D 'piece="semelle"'    -o semelle.dxf    support-sol.scad
//   openscad -D 'sortie="laser"' -D 'piece="gousset"'    -o gousset.dxf    support-sol.scad
//   openscad -D 'sortie="laser"' -D 'piece="collerette"' -o collerette.dxf support-sol.scad
//   openscad -D 'sortie="laser"' -D 'piece="plateau"'    -o plateau.dxf    support-sol.scad
//   openscad -D 'sortie="laser"' -D 'piece="planche"'    -o planche.dxf    support-sol.scad
//
// Toutes les cotes sont en millimètres. Licence : libre (même licence que le dépôt).
// =====================================================================================

use <support-mural.scad>

/* [Pièce à produire] */
// "assemblage" | "semelle" | "gousset" | "collerette" | "manchon" | "plateau" | "planche"
piece = "assemblage";
// "3d" : pièces extrudées / imprimées ; "laser" : pièces plates 2D (semelle, gousset,
// collerette, plateau, planche) pour un export DXF
sortie = "3d";

/* [Qualité de rendu] */
$fn = 72;

/* [Fixation] */
// "lestee" (semelle posée, dalles béton) | "chevillee" (platine chevillée)
fixation = "lestee";
// Épaisseur de la tôle de la semelle et des goussets (mm) : inox 4 à 5, aluminium 6 à 8
semelle_ep = 6;
// Diamètre des chevilles de la platine chevillée (M10)
ancrage_sol_d = 10;
// Dalles béton de la semelle lestée : épaisseur (mm) ; le côté se déduit de la semelle
dalle_ep = 40;
// Distance du centre au bord intérieur des dalles : laisse un couloir libre pour les goussets,
// la flèche nord et les trous de hauban
dalle_couloir = 50;

/* [Mât] */
// Diamètre extérieur du tube du commerce (mm) : 40 par défaut
tube_d = 40;
// Épaisseur de paroi du tube (mm), affichage seulement
tube_paroi = 3;
// Longueur du tube au-dessus de la semelle (mm)
mat_long = 1000;
// Longueur maximale d'un mât sans haubans (mm) ; au-delà, haubans exigés par le fichier
mat_long_sans_hauban = 600;
// Haubans : quatre câbles de la collerette aux trous de la semelle
haubans = true;
// Jeu ajouté au diamètre du tube dans le manchon et la collerette (mm)
tol_tube_sol = 0.5;
// Jeu ajouté au diamètre des trous de vis (mm)
tol_trou_sol = 0.4;
// Jeu ajouté à la cote sur plats des logements d'écrous hexagonaux (mm)
tol_hex_sol = 0.3;

/* [Goussets] */
// Base, hauteur et chanfrein des quatre goussets soudés (mm)
gousset_base = 55;
gousset_haut = 70;
gousset_chanfrein = 8;

/* [Manchon (imprimé)] */
// Hauteur du manchon qui coiffe le tube (mm)
manchon_h = 60;
// Épaisseur de paroi du manchon autour du tube (mm)
manchon_paroi = 8;
// Fond fermé sous le disque : le tube vient en butée (mm)
manchon_fond = 4;
// Vis de serrage du manchon : diamètre nominal (M6)
manchon_vis_d = 6;

/* [Haubans] */
// Diamètre du trou des oreilles de la collerette (mm), pour un tendeur ou une manille
oreille_trou_d = 9;
// Rayon du centre du trou d'oreille (mm)
oreille_rayon = 46;
// Largeur d'une oreille (mm)
oreille_larg = 24;
// Écart sous le manchon : la collerette repose sur un collier de serrage inox du commerce
collerette_ecart = 8;
// Épaisseur de la collerette (mm)
collerette_ep = 5;
// Diamètre du câble de hauban pour l'affichage (mm)
cable_d = 3;

/* [Orientation et marquage nord] */
// Azimut de l'axe +y de la tête (° depuis le nord, sens horaire). 0 : la flèche nord de la
// semelle et celle du plateau pointent vers +y.
azimut_tete = 0;

// ------------------------------------------------------------------------------------
// Grandeurs dérivées (ne pas modifier)
// ------------------------------------------------------------------------------------
semelle_c = fixation == "lestee" ? 600 : 280;     // côté de la semelle
R_tube = tube_d / 2;
R_bore = R_tube + tol_tube_sol / 2;
R_man = R_tube + manchon_paroi;                   // rayon extérieur du manchon
r_ancrage_trous = semelle_c / 2 - 35;             // chevilles : 35 mm du bord
r_hauban_trous = semelle_c / 2 - 22;              // trous de hauban au milieu des côtés
y_fleche = R_tube + gousset_base + 6;             // flèche nord : au-delà du gousset
z_mat_haut = semelle_ep + mat_long;               // sommet du tube
z_man_bas = z_mat_haut - manchon_h + manchon_fond;// bas du manchon (tube en butée sous le disque)
z_disque = z_man_bas + manchon_h;                 // dessous du disque
z_plateau = z_disque + tete_emb_ep() + tete_jeu();// dessous du plateau
z_collerette = z_man_bas - collerette_ecart - collerette_ep;

function af_ecrou_s(d) = d == 5 ? 8 : d == 6 ? 10 : d == 8 ? 13 : d == 10 ? 17 : 1.7 * d;
function h_ecrou_s(d) = d == 5 ? 4 : d == 6 ? 5.2 : d == 8 ? 6.8 : d == 10 ? 8.4 : 0.8 * d;

assert(mat_long <= mat_long_sans_hauban || haubans,
       "Mât de plus de mat_long_sans_hauban mm : activer haubans = true");
assert(fixation == "lestee" || fixation == "chevillee", "fixation : lestee ou chevillee");
assert(semelle_c / 2 - 22 - oreille_trou_d / 2 > y_fleche + 22 + 2,
       "Semelle trop petite : la flèche nord rejoint le trou de hauban");
assert(R_man + 20 < tete_d_val() / 2, "Manchon trop large pour le disque de la tête");

echo(str("Fixation : ", fixation, ", semelle ", semelle_c, " x ", semelle_c, " mm"));
echo(str("Hauteur du plan d'appui de l'antenne au-dessus de la semelle (mm) : ",
         z_plateau + tete_plateau_ep()));
if (fixation == "lestee") {
    dc = semelle_c / 2 - dalle_couloir;
    echo(str("Quatre dalles de ", dc, " x ", dc, " x ", dalle_ep, " mm (masse estimée avec 2 300 kg/m3 : ",
             round(4 * dc * dc * dalle_ep * 2300 / 1e9 * 10) / 10, " kg)"));
}

// ------------------------------------------------------------------------------------
// Outils
// ------------------------------------------------------------------------------------
module hexa_s(af, h) { cylinder(d = af / cos(30), h = h, $fn = 6); }

// ------------------------------------------------------------------------------------
// Pièces plates (2D), exportables en DXF
// ------------------------------------------------------------------------------------

// Flèche nord découpée dans la semelle (aucun îlot) : pointe vers +y avant rotation
module fleche_semelle() {
    translate([0, y_fleche]) polygon([[-2.5, 0], [2.5, 0], [2.5, 11], [7, 11], [0, 22], [-7, 11], [-2.5, 11]]);
}

module semelle_2d() {
    c = semelle_c;
    difference() {
        offset(r = 6) square([c - 12, c - 12], center = true);
        // trous de hauban au milieu des quatre côtés
        for (a = [0, 90, 180, 270])
            rotate(a) translate([0, r_hauban_trous]) circle(d = oreille_trou_d);
        // chevilles aux quatre coins (platine chevillée seulement)
        if (fixation == "chevillee")
            for (sx = [-1, 1], sy = [-1, 1])
                translate([sx * r_ancrage_trous, sy * r_ancrage_trous]) circle(d = ancrage_sol_d + 1.5);
        // flèche nord : tournée de azimut_tete, comme la flèche du plateau (support-mural.scad)
        rotate(azimut_tete) fleche_semelle();
    }
}

// Collerette de hauban : anneau plat avec quatre oreilles à 0, 90, 180 et 270 degrés
module collerette_2d() {
    difference() {
        union() {
            circle(r = R_bore + 16);
            for (a = [0, 90, 180, 270])
                rotate(a) translate([-oreille_larg / 2, 0])
                    hull() {
                        square([oreille_larg, 1]);
                        translate([oreille_larg / 2, oreille_rayon]) circle(d = oreille_larg);
                    }
        }
        circle(r = R_bore);
        for (a = [0, 90, 180, 270])
            rotate(a) translate([0, oreille_rayon]) circle(d = oreille_trou_d);
    }
}

module gousset_sol_2d() {
    gousset_2d(gousset_base, gousset_haut, gousset_chanfrein);
}

// Planche : semelle, plateau, collerette, quatre goussets, sans recouvrement
module planche_sol_2d() {
    c = semelle_c;
    semelle_2d();
    translate([c / 2 + tete_d_val() / 2 + 40, 0]) plateau_2d(azimut_tete);
    translate([c / 2 + tete_d_val() / 2 + 40, tete_d_val() / 2 + 48 + oreille_rayon + oreille_larg / 2 + 12]) collerette_2d();
    for (i = [0 : 3])
        translate([-c / 2 + i * (gousset_base + 12), -c / 2 - gousset_haut - 20]) gousset_sol_2d();
}

// ------------------------------------------------------------------------------------
// Pièces extrudées
// ------------------------------------------------------------------------------------
module semelle_3d() { linear_extrude(semelle_ep) semelle_2d(); }

// Gousset debout : base le long de +x sur la semelle, plan vertical, côté tube en x = 0
module gousset_3d() {
    rotate([90, 0, 0]) linear_extrude(semelle_ep, center = true) gousset_sol_2d();
}

module collerette_3d() { linear_extrude(collerette_ep) collerette_2d(); }

// ------------------------------------------------------------------------------------
// Manchon imprimé : tube en bas, disque de la tête (même perçage que l'embase murale) en haut
// ------------------------------------------------------------------------------------
module manchon_brut() {
    ear_x = R_man + 14;
    z_vis = [14, manchon_h - 14];
    difference() {
        union() {
            cylinder(r = R_man, h = manchon_h + 0.01);
            // oreilles de serrage, côté +x
            translate([0, -9, 0]) cube([ear_x, 18, manchon_h + 0.01]);
            // disque de la tête, partagé avec l'embase du support mural
            tete_disque_ajout(manchon_h);
        }
        // alésage du tube, fermé par un fond
        translate([0, 0, -1]) cylinder(r = R_bore, h = manchon_h - manchon_fond + 1);
        // fente de serrage dans le plan y = 0, côté +x
        translate([0, -1, -1]) cube([ear_x + 5, 2, manchon_h - manchon_fond + 1]);
        // vis de serrage M6 selon y, avec logement d'écrou captif côté -y
        for (z = z_vis) {
            translate([R_man + 5, -20, z]) rotate([-90, 0, 0])
                cylinder(d = manchon_vis_d + tol_trou_sol, h = 40);
            translate([R_man + 5, -9.01, z]) rotate([-90, 0, 0])
                hexa_s(af_ecrou_s(manchon_vis_d) + tol_hex_sol, h_ecrou_s(manchon_vis_d) + 1.2);
        }
        tete_disque_trous(manchon_h);
    }
}

// Manchon exporté : retourné, face supérieure du disque à plat sur le plateau d'impression
module manchon() {
    translate([0, 0, manchon_h + tete_emb_ep()]) rotate([180, 0, 0]) manchon_brut();
}

// ------------------------------------------------------------------------------------
// Assemblage (aperçu ; quincaillerie et antenne en transparence)
// ------------------------------------------------------------------------------------
module dalles() {
    dc = semelle_c / 2 - dalle_couloir;
    for (sx = [-1, 1], sy = [-1, 1])
        color("gray", 0.85)
            translate([sx * (dalle_couloir + dc / 2) - dc / 2, sy * (dalle_couloir + dc / 2) - dc / 2, semelle_ep])
                cube([dc, dc, dalle_ep]);
}

module haubans_3d() {
    z_o = z_collerette + collerette_ep / 2;
    for (a = [0, 90, 180, 270]) {
        p1 = [oreille_rayon * sin(a), oreille_rayon * cos(a), z_o];
        p2 = [r_hauban_trous * sin(a), r_hauban_trous * cos(a), semelle_ep];
        v = p2 - p1;
        l = norm(v);
        color("black") translate(p1)
            rotate([0, acos(v[2] / l), atan2(v[1], v[0])]) cylinder(d = cable_d, h = l, $fn = 12);
    }
}

module assemblage() {
    color("steelblue") semelle_3d();
    if (fixation == "lestee") dalles();
    for (a = [0, 90, 180, 270])
        color("lightsteelblue") rotate(a)
            translate([R_tube - 1, 0, semelle_ep - 0.01]) gousset_3d();
    // tube (fantôme)
    color("gray", 0.6) translate([0, 0, semelle_ep])
        difference() {
            cylinder(r = R_tube, h = mat_long);
            translate([0, 0, -1]) cylinder(r = R_tube - tube_paroi, h = mat_long + 2);
        }
    if (haubans) {
        color("steelblue") translate([0, 0, z_collerette]) collerette_3d();
        haubans_3d();
    }
    translate([0, 0, z_man_bas]) color("seagreen") manchon_brut();
    translate([0, 0, z_plateau]) {
        color("darkorange") plateau_brut(azimut_tete);
        color("dimgray") translate([0, 0, -tete_moyeu_haut() + tete_boulon_tete() + 0.8])
            cylinder(d = tete_boulon_d(), h = tete_boulon_long());
        color("white", 0.3) translate([0, 0, tete_plateau_ep()])
            cylinder(d = tete_antenne_d(), h = tete_antenne_h());
    }
}

// ------------------------------------------------------------------------------------
// Sélection de la pièce
// ------------------------------------------------------------------------------------
if (sortie == "laser") {
    if (piece == "semelle") semelle_2d();
    else if (piece == "gousset") gousset_sol_2d();
    else if (piece == "collerette") collerette_2d();
    else if (piece == "plateau") plateau_2d(azimut_tete);
    else if (piece == "planche") planche_sol_2d();
    else echo("sortie = \"laser\" : choisir piece = semelle, gousset, collerette, plateau ou planche");
} else {
    if (piece == "assemblage") assemblage();
    else if (piece == "semelle") semelle_3d();
    else if (piece == "gousset") gousset_3d();
    else if (piece == "collerette") collerette_3d();
    else if (piece == "manchon") manchon();
    else if (piece == "plateau") plateau(azimut_tete);
    else echo("Valeur de 'piece' inconnue : choisir assemblage, semelle, gousset, collerette, manchon ou plateau");
}
