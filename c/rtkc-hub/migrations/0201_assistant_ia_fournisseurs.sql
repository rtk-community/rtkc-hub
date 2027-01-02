-- Page « Assistant IA » : la migration 0200 autorisait un fournisseur « google » que ni la page ni le
-- hub ne proposent (src/ai_fournisseurs.c). La liste de la base est ramenée à celle du hub.
-- Aucun réglage ne peut porter cette valeur (le hub la refusait déjà) ; s'il en restait un, il
-- redevient « jamais réglé », sans clé.
UPDATE ai_reglages SET fournisseur = NULL, actif = NULL, cle_scellee = NULL, cle_fin = '', cle_saisie_le = NULL,
       adresse = '', modele = ''
 WHERE fournisseur = 'google';
ALTER TABLE ai_reglages DROP CONSTRAINT ai_reglages_fournisseur_check;
ALTER TABLE ai_reglages ADD CONSTRAINT ai_reglages_fournisseur_check
    CHECK (fournisseur IN ('anthropic', 'mistral', 'openai', 'reseau', 'compatible'));

-- « Ne rien garder de trop » : empreinte SHA-256 (64 chiffres hexadécimaux) du résumé de situation
-- joint à une demande, tel qu'il est parti. Avec la question gardée (protégée, celle qui est partie),
-- elle permet de vérifier après coup ce qui est sorti du hub sans garder le résumé lui-même.
-- Vide pour une demande refusée (rien n'est parti), pour les demandes d'avant cette migration, et
-- quand la purge a effacé le texte de la demande (durée gardée dépassée).
ALTER TABLE ai_requests ADD COLUMN context_sha256 TEXT
    CHECK (context_sha256 IS NULL OR context_sha256 ~ '^[0-9a-f]{64}$');

-- Demande partie, mais dont le résultat n'est pas su (délai dépassé, coupure, réponse illisible) : le
-- fournisseur a pu la traiter et la facturer. Elle compte donc dans la limite du mois, avec son coût estimé
-- quand le prix est connu.
ALTER TABLE ai_requests ADD COLUMN issue_inconnue BOOLEAN NOT NULL DEFAULT false;
