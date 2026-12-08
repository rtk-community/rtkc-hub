-- DNS dynamique : répartition de charge qui sert aussi de secours (note de conception :
-- docs/conception/dns-repartition-secours.md), PROPRE AU HUB C : le hub Rust crée les tables mais n'y
-- écrit jamais. Tout est éteint par défaut (réglage « dns:repartition » absent = fonction éteinte,
-- mode « à blanc ») ; ces tables restent vides tant que la fonction n'a pas tourné.
--
-- Le réglage lui-même est dans `settings` (clé « dns:repartition », JSON, jamais de secret : les
-- accès au fournisseur restent dans le coffre `dns_credentials`).
--
-- Façon de répartir : réglage « mode_repartition » de CHAQUE groupe, dans ce même JSON, au choix de
-- l'administrateur (aucune colonne : « liste_simple » par défaut, ou « pondere »).
--   liste_simple : enregistrements A/AAAA ordinaires, le hub garde les serveurs sains et retire les autres ;
--   pondere      : chaque serveur retenu reçoit une part en pourcents (somme 100), Cloudflare seulement
--                  (équilibreur de charge et réserve du hub) ; refusé avec OVH, jamais simulé.
-- L'état gardé (colonne `etat`) retient en plus, par serveur, la part publiée (« pct ») et si la dernière
-- publication était un partage pondéré (« pondere_publie »), pour défaire l'équilibreur en revenant à la
-- liste simple. Les champs sont facultatifs à la relecture : un état écrit avant eux reste lisible.

-- État gardé entre deux cycles, par groupe de serveurs : hystérésis de chaque serveur, dernière
-- liste publiée (ou simulée en mode à blanc), dernier changement. Et l'ÉTAT D'ORIGINE de
-- l'enregistrement, lu chez le fournisseur et sauvegardé AVANT le premier changement : il sert au
-- retour arrière (« revenir à l'enregistrement d'origine »). Toujours la liste des enregistrements A/AAAA
-- d'avant, quel que soit le mode : le retour arrière supprime aussi l'équilibreur et la réserve que le hub
-- a créés en partage pondéré. Aucun identifiant du fournisseur ni secret dedans : seulement type, adresse
-- et durée de mémorisation.
CREATE TABLE dns_repartition_etat (
    groupe      TEXT PRIMARY KEY CHECK (groupe ~ '^[a-z0-9][a-z0-9-]{0,31}$'),
    etat        JSONB NOT NULL,
    original    JSONB,
    original_at TIMESTAMPTZ,
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    CHECK ((original IS NULL) = (original_at IS NULL))
);

-- Journal de chaque changement : qui (le compte, ou NULL pour le cycle automatique du hub), quand,
-- l'ancienne et la nouvelle valeur. Les genres : reglage (un réglage change), defaut (retour au défaut
-- d'un champ), blanc (le calcul aurait écrit, rien n'est écrit), ecriture (écrit chez le fournisseur,
-- réussi ou raté : voir detail), retour (retour arrière), reprise (levée de la suspension), alerte
-- (retrait, retour d'un serveur, blocage), cycle (cycle sans changement, seulement sur demande).
-- Durée gardée : réglage « journal_jours » de l'administrateur (90 par défaut), purge au passage.
-- RGPD : aucune donnée personnelle (adresses de serveurs de l'installation, jamais celles de rovers).
CREATE TABLE dns_repartition_journal (
    id      BIGSERIAL PRIMARY KEY,
    at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    groupe  TEXT CHECK (groupe IS NULL OR groupe ~ '^[a-z0-9][a-z0-9-]{0,31}$'),
    acteur  BIGINT REFERENCES users(id) ON DELETE SET NULL,
    genre   TEXT NOT NULL CHECK (genre IN ('reglage', 'defaut', 'blanc', 'ecriture', 'retour', 'reprise', 'alerte', 'cycle')),
    ancien  JSONB,
    nouveau JSONB,
    detail  TEXT CHECK (detail IS NULL OR char_length(detail) <= 200)
);
CREATE INDEX dns_repartition_journal_at ON dns_repartition_journal (at);
