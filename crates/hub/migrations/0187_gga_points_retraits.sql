-- Traces des rovers : une seule suppression de points à la fois (hub C).
-- Deux suppressions en lot simultanées (purge à la durée de conservation, conservation raccourcie ou
-- coupée, effacement des données d'un rover) verrouillaient les mêmes points dans un ordre différent :
-- PostgreSQL annulait alors l'une des deux (« deadlock detected »), et des points à effacer restaient
-- jusqu'à la purge suivante. La seconde attend maintenant la fin de la première.
-- Verrou de transaction, pris avant de lire les points ; les ajouts des rovers ne le prennent pas et
-- ne sont pas ralentis.
CREATE FUNCTION gga_points_retraits_un_a_un() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
    PERFORM pg_advisory_xact_lock(hashtextextended('gga_points : suppressions', 0));
    RETURN NULL;
END
$$;

CREATE TRIGGER gga_points_retraits BEFORE DELETE ON gga_points
    FOR EACH STATEMENT EXECUTE FUNCTION gga_points_retraits_un_a_un();
