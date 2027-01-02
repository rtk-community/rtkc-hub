-- Appairage (contrat 20, § 20.3, point 5) : la Station peut annuler sa demande.
-- Nouvel état « cancelled » : demande close par la Station, aucun jeton émis, place libérée
-- tout de suite dans les bornes (3 par adresse, 10 en tout).
ALTER TABLE pairing_requests DROP CONSTRAINT IF EXISTS pairing_requests_state_check;
ALTER TABLE pairing_requests ADD CONSTRAINT pairing_requests_state_check
    CHECK (state IN ('opened','pending','accepted','done','refused','expired','cancelled'));
