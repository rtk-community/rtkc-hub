-- Adoptions de position de référence (hub C seulement : POST /api/v1/ppp/bases/{mp}/adopt,
-- c/rtkc-hub/src/routes_adoption.c ; docs/hub-c/adoption-ppp.md).
--
-- Une ligne par adoption acceptée, écrite dans la MÊME transaction que la référence (bases) et que
-- l'historique (base_positions) : si l'une des trois écritures échoue, aucune n'a lieu.
--
--   request_id   clé de la demande (en-tête Idempotency-Key, ou tirée par le hub) : la même clé
--                rejouée rend la même adoption, sans nouvelle écriture ;
--   old_*, x/y/z ancienne et nouvelle référence ; frame, point : repère et point d'antenne de la
--                base au moment de l'adoption (NULL si la base n'en a pas) ; epoch : instant de la
--                dernière solution PPP ; n : solutions moyennées ; min_n : minimum appliqué ;
--                generation : génération de référence ouverte par l'adoption ; actor : auteur ;
--   etat         diffusion_en_attente : enregistrée, le flux des relais n'a pas encore été relu ;
--                diffusee_verifiee    : la 1005 lue sur chaque relais de la base est la nouvelle ;
--                aucun_relais         : enregistrée ; aucun relais du hub ne diffuse cette référence ;
--                remplacee            : la référence a changé depuis (autre adoption, saisie…) ;
--   relais       dernier contrôle de chaque relais (cible, résultat, valeur lue, cause) ;
--   controle_a, verifiee_a, detail : date du dernier contrôle, de la vérification, cause d'attente.
--
-- Retour arrière : la table n'est lue que par le hub C. Pour revenir à un hub sans cette migration :
--   DROP TABLE base_reference_adoptions;
--   DELETE FROM settings WHERE key = 'ppp:adoption_min_n';
--   DELETE FROM _sqlx_migrations WHERE version = 182;
-- (sans la dernière ligne, un hub plus ancien refuse de démarrer : migration inconnue).
CREATE TABLE base_reference_adoptions (
    id          BIGSERIAL PRIMARY KEY,
    mountpoint  TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    request_id  TEXT NOT NULL CHECK (length(request_id) BETWEEN 1 AND 128),
    source      TEXT NOT NULL DEFAULT 'ppp',
    x           DOUBLE PRECISION NOT NULL,
    y           DOUBLE PRECISION NOT NULL,
    z           DOUBLE PRECISION NOT NULL,
    old_x       DOUBLE PRECISION,
    old_y       DOUBLE PRECISION,
    old_z       DOUBLE PRECISION,
    old_source  TEXT,
    frame       TEXT,
    point       TEXT,
    epoch       TIMESTAMPTZ,
    n           BIGINT NOT NULL,
    min_n       BIGINT NOT NULL,
    generation  BIGINT,
    actor       BIGINT REFERENCES users(id) ON DELETE SET NULL,
    etat        TEXT NOT NULL CHECK (etat IN ('diffusion_en_attente', 'diffusee_verifiee', 'aucun_relais', 'remplacee')),
    relais      JSONB NOT NULL DEFAULT '[]'::jsonb,
    detail      TEXT,
    sourcetable TEXT,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    controle_a  TIMESTAMPTZ,
    verifiee_a  TIMESTAMPTZ,
    UNIQUE (mountpoint, request_id)
);
CREATE INDEX base_reference_adoptions_mp ON base_reference_adoptions (mountpoint, id DESC);
CREATE INDEX base_reference_adoptions_attente ON base_reference_adoptions (id)
    WHERE etat = 'diffusion_en_attente';
