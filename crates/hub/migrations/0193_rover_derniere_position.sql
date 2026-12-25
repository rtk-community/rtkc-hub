-- Hub C seulement. Le poller date le dernier résultat GGA, même si le
-- résumé de session est réécrit plus tard. Il efface cette heure à la
-- fermeture et reprend le nettoyage au démarrage. Aucune coordonnée.
-- Retour arrière (hub arrêté) :
-- DROP TABLE rover_derniere_position ;
-- DELETE FROM _sqlx_migrations WHERE version = 193 ;
CREATE TABLE rover_derniere_position (
    session_id BIGINT PRIMARY KEY REFERENCES sessions(id) ON DELETE CASCADE,
    at TIMESTAMPTZ NOT NULL
);
