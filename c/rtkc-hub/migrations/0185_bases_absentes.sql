-- Bases « proxy » absentes de la table des sources (hub C seulement : mh-poller, src/poller.c ;
-- routes c/rtkc-hub/src/routes_bases_absentes.c ; docs/hub-c/bases-absentes.md).
--
-- Une base d'origine « proxy » est une entrée de la table des sources que le caster local relayait
-- depuis un caster amont. Quand le relais est coupé, l'entrée disparaît de la table des sources mais
-- la ligne de `bases` reste « active » : elle était comptée parmi les bases du réseau, muette, avec
-- ses alertes et son repère sur la carte. Cette table garde, pour chaque base proxy :
--
--   listed_at     dernière fois que mh-poller l'a vue dans la table des sources du caster local
--                 (premier relevé : updated_at de la base, dernière écriture connue du relevé) ;
--   absent_since  NULL : présente ; sinon, instant où mh-poller l'a déclarée « absente » (plus vue
--                 dans la table des sources, ni comme source vivante, depuis la durée réglée,
--                 7 jours par défaut, réglage « bases:table_sources » de `settings`).
--
-- Une base absente sort des comptes « bases du réseau », de la disponibilité, des alertes et de la
-- carte ; elle reste dans `bases`, avec son état : RIEN n'est supprimé automatiquement. Elle revient
-- d'elle-même si elle réapparaît dans la table des sources. Un administrateur peut l'archiver (et la
-- rétablir) depuis la liste « Absentes de la table des sources » de la page Bases.
--
-- La migration n'écrit ni ne modifie aucune ligne existante : la table naît vide, mh-poller la
-- remplit à son premier relevé réussi de la table des sources.
--
-- Retour arrière : la table n'est lue que par le hub C. Pour revenir à un hub sans cette migration :
--   DROP TABLE base_sourcetable_presence;
--   DELETE FROM settings WHERE key = 'bases:table_sources';
--   DELETE FROM _sqlx_migrations WHERE version = 185;
-- (sans la dernière ligne, un hub plus ancien refuse de démarrer : migration inconnue).
CREATE TABLE base_sourcetable_presence (
    mountpoint   TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    listed_at    TIMESTAMPTZ NOT NULL,
    absent_since TIMESTAMPTZ
);
CREATE INDEX base_sourcetable_presence_absentes ON base_sourcetable_presence (mountpoint) WHERE absent_since IS NOT NULL;
