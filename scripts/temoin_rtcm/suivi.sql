-- SPDX-License-Identifier: AGPL-3.0-or-later
-- Compatibilité des anciens bancs. La migration ordinaire 0197 du Hub
-- installe et met à niveau le schéma. Ne jamais écraser ses fonctions.
DO $$
BEGIN
    IF to_regprocedure('vigie_relever(text,bigint,jsonb)') IS NULL THEN
        RAISE EXCEPTION 'Mettre à jour le Hub avant de lancer le banc';
    END IF;
END $$;
