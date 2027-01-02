-- Point auquel se rapporte la position de référence d'une base :
--   'arp'    point de référence de l'antenne (RTCM 1005 avec une antenne réelle annoncée) ;
--   'apc_l1' centre de phase L1 : bases qui annoncent ADVNULLANTENNA (convention Centipède) ;
--   'marker' repère au sol (ARP moins la hauteur d'antenne), choisi au levé absolu.
-- NULL : déduit de l'antenne annoncée (1033) — ADVNULLANTENNA ou NONE → 'apc_l1', antenne réelle
-- ou 1033 pas encore vue → 'arp' (définition de la 1005).
-- Le hub exprime ses solutions (PPP, lignes de base) au même point que la référence avant toute
-- comparaison : sans cela, une antenne réelle connue (ANTEX) et une référence au centre de phase
-- feraient un faux écart vertical de quelques centimètres.
ALTER TABLE bases ADD COLUMN IF NOT EXISTS ref_point TEXT
    CHECK (ref_point IS NULL OR ref_point IN ('arp', 'apc_l1', 'marker'));
