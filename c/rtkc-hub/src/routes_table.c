/*
 * Table des routes du hub C : SOURCE ÉDITÉE À LA MAIN (sortie du Rust, étape 1,
 * docs/hub-c/sortie-du-rust.md). Elle était produite par tools/routes_rust.py ; elle ne l'est plus.
 *
 * Une entrée : {"MÉTHODE", "/motif", mh_h_<module>_<fonction>, LIMITE, "<module>::<fonction>"}.
 * Le gestionnaire est déclaré « faible » plus haut (une ligne par gestionnaire) : s'il n'est écrit
 * nulle part, la route répond 501. Limite : 0 (limite générale) ou MH_LIMIT_* (routes.h).
 *
 * Contrôles (make routes-check, dans make check) :
 *   - tools/routes_coherence.py : forme des entrées, méthodes, motifs (sans conflit), noms des
 *     gestionnaires, déclarations, limites, et aucun gestionnaire indéfini dans mh-backoffice ;
 *   - tant que le hub Rust existe (crates/hub), tools/routes_rust.py --verifier : les routes qui ne
 *     sont pas « c_seul:: » sont exactement celles du routeur Rust, dans le même ordre, et aucune
 *     route « c_seul:: » n'existe dans le Rust (banc de parité).
 *
 * 270 routes du hub Rust (226 motifs), puis les routes propres au hub C (« c_seul:: »).
 */
#include "routes.h"

void mh_h_agent_ai_ask(mh_ctx *c) __attribute__((weak));
void mh_h_agent_ai_budget(mh_ctx *c) __attribute__((weak));
void mh_h_agent_ai_requests(mh_ctx *c) __attribute__((weak));
void mh_h_agent_ai_set_budget(mh_ctx *c) __attribute__((weak));
void mh_h_agent_approve(mh_ctx *c) __attribute__((weak));
void mh_h_agent_brief(mh_ctx *c) __attribute__((weak));
void mh_h_agent_create(mh_ctx *c) __attribute__((weak));
void mh_h_agent_fleet_agents(mh_ctx *c) __attribute__((weak));
void mh_h_agent_list(mh_ctx *c) __attribute__((weak));
void mh_h_agent_proposals(mh_ctx *c) __attribute__((weak));
void mh_h_agent_propose(mh_ctx *c) __attribute__((weak));
void mh_h_agent_reject(mh_ctx *c) __attribute__((weak));
void mh_h_agent_revoke(mh_ctx *c) __attribute__((weak));
void mh_h_bases_archive(mh_ctx *c) __attribute__((weak));
void mh_h_bases_bulk(mh_ctx *c) __attribute__((weak));
void mh_h_bases_create(mh_ctx *c) __attribute__((weak));
void mh_h_bases_create_bench(mh_ctx *c) __attribute__((weak));
void mh_h_bases_get_bench(mh_ctx *c) __attribute__((weak));
void mh_h_bases_get_one(mh_ctx *c) __attribute__((weak));
void mh_h_bases_hybrid_series(mh_ctx *c) __attribute__((weak));
void mh_h_bases_list(mh_ctx *c) __attribute__((weak));
void mh_h_bases_list_benches(mh_ctx *c) __attribute__((weak));
void mh_h_bases_monitoring(mh_ctx *c) __attribute__((weak));
void mh_h_bases_network_series(mh_ctx *c) __attribute__((weak));
void mh_h_bases_positions(mh_ctx *c) __attribute__((weak));
void mh_h_bases_qc_series(mh_ctx *c) __attribute__((weak));
void mh_h_bases_regenerate_credentials(mh_ctx *c) __attribute__((weak));
void mh_h_bases_register(mh_ctx *c) __attribute__((weak));
void mh_h_bases_rtk_series(mh_ctx *c) __attribute__((weak));
void mh_h_bases_set_state(mh_ctx *c) __attribute__((weak));
void mh_h_bases_sky(mh_ctx *c) __attribute__((weak));
void mh_h_bases_telemetry(mh_ctx *c) __attribute__((weak));
void mh_h_bases_update(mh_ctx *c) __attribute__((weak));
void mh_h_bases_vpn_create(mh_ctx *c) __attribute__((weak));
void mh_h_bases_vpn_delete(mh_ctx *c) __attribute__((weak));
void mh_h_bases_vpn_list(mh_ctx *c) __attribute__((weak));
void mh_h_branding_get(mh_ctx *c) __attribute__((weak));
void mh_h_branding_put(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_age_corrections_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_age_corrections_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_alertes_envois(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_alertes_seuils(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_alertes_escalade_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_alertes_escalade_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ppp_adoption(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ppp_adoption_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ppp_adoption_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_positions(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ssr_ages(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ssr_ages_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ssr_ages_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_watch_incertain_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_watch_incertain_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rapport_qualite_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rapport_qualite_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rapport_qualite_base(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rapport_qualite_csv(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ginan_observation(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ginan_observation_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ginan_observation_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_alertes_envois_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_alertes_envois_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_altimetrie_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_altimetrie_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bascule_get(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bascule_put(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_absentes(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_absentes_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ai_apercu(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ai_duree_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ai_duree_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ai_essai(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ai_modifier(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ai_reglages(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ai_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ai_retirer_cle(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_demandes_moyenne(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_events(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_extras(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_iono(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_live(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_meteo(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_meteo_accord(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_meteo_accord_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_motion(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_notify_owner(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_offres_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_offres_proposer(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_receivers(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_reglages_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_reglages_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_situation(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_tropo(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_tropo_epn(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_tropo_epn_controle(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_tropo_epn_station(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_tropo_sinex(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_caster_hot_reload(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_caster_settings(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_caster_settings_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_caster_virtual(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_code_source(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_collectes_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_collectes_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_conservation_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_conservation_positions_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_conservation_positions_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_conservation_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_demandes_moyenne_accepter(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_demandes_moyenne_refuser(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_dns_repartition_cycle(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_dns_repartition_etat(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_dns_repartition_journal(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_dns_repartition_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_dns_repartition_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_dns_repartition_reprise(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_dns_repartition_retour(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_etat_accord_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_etat_accord_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_etat_page(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_etat_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_etat_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_inscription_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_inscription_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_fond_carte(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_fond_carte_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_fond_carte_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_geo(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vendor_maplibre(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rapport_technique(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_host_outage(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_invitations_accepter(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_invitations_creer(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_invitations_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_invitations_revoquer(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_legal_fields(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_legal_get(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_legal_list(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_legal_public(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_legal_publish(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_legal_put(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_maintenance_cancel(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_maintenance_create(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_maintenance_list(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_manuel(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_fiche_incident(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ia_interne_a_faire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ia_interne_causes(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_accord_mes_bases(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_accord_rappel(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_bases(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_epn_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_epn_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_iono_bases(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_iono_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_iono_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_kp(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_sources_essai(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_sources_etat(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_sources_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_sources_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_tro_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_meteo_tro_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_moderation_bannissement_lever(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_moderation_bannissements(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_moderation_controle_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_moderation_controles(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_moderation_historique(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_moderation_deplacement(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_moderation_mouvement_vu(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_moderation_regle_base_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_moderation_regles_bases(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_nom_hub_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_nom_hub_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_offres_accepter(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_offres_bilan(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_offres_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_offres_refuser(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_offres_retirer(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_osnma(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_planif_ajouter(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_sauvegarde_etat(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_sauvegarde_demande(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_sauvegarde_depot(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_sauvegarde_fichier(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_planif_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_planif_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_planif_retirer(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_maj_suivi(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_versions_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_versions_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_versions_chercher(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_polices(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_publiques(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_publiques_bilan_brouillon(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_publiques_bilan_publier(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_publiques_bilan_retirer(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_publiques_bilans_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_publiques_exploitant_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_publiques_exploitant_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_publiques_recepteurs_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_publiques_recepteurs_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_publiques_reglages_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_publiques_reglages_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_near_get(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_near_put(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_near_settings_preview(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_near_preview(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_near_state(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_roles(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_access_put(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_accounts_connections(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_accounts_create(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_accounts_delete(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_accounts_get(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_accounts_list(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_accounts_update(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_apps_description(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_apps_details(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_devices_details(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_icone(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_journal_get(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_journal_put(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_manifeste(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_messages_historique(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_messages_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_messages_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_messages_retirer(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_self_account(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_requests_list(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_requests_set(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_requests_reject(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_requests_submit(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_self_password(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_self_service_get(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_self_service_put(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_sw(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_usage_csv(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_usage_daily_get(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rover_usage_daily_put(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rovers_agl_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rovers_agl_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rovers_export_csv(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rovers_mouvement(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rovers_mouvement_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rovers_mouvement_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rovers_types_regles_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rovers_types_regles_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_secours_caster(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_secours_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_secours_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_securite_csp_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_securite_csp_rapport(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_securite_csp_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_ssr_history(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_station_demande_moyenne(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_station_demande_moyenne_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_stats_availability(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_stats_concurrent(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_stats_conservation_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_stats_conservation_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_stats_flows(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_stats_peaks(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_stats_rovers_distinct(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_stats_rtcm_counts(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_users_last_seen(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_users_remind(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vbs_actif_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vbs_actif_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vbs_journal_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vbs_journal_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_demo_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_demo_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rovers_parcourir(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_compactes(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_demo_vbs(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_demo_vbs_decide(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_demo_ssr(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_demo_ginan(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vbs_couverture_lecture(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vbs_vigie_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vbs_vigie_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vbs_zones_reglage_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vbs_zones_reglage_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vendor_echarts(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vigie(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_corrections(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_engines(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_engine_recommend(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_engine_mounts(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vbs_plus_status(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vbs_plus_settings(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_vbs_plus_update(mh_ctx *c) __attribute__((weak));
void mh_h_core_caster_reload(mh_ctx *c) __attribute__((weak));
void mh_h_core_caster_status(mh_ctx *c) __attribute__((weak));
void mh_h_core_change_password(mh_ctx *c) __attribute__((weak));
void mh_h_core_charte(mh_ctx *c) __attribute__((weak));
void mh_h_core_close_all_sessions(mh_ctx *c) __attribute__((weak));
void mh_h_core_close_session(mh_ctx *c) __attribute__((weak));
void mh_h_core_create_user(mh_ctx *c) __attribute__((weak));
void mh_h_core_delete_user(mh_ctx *c) __attribute__((weak));
void mh_h_core_health(mh_ctx *c) __attribute__((weak));
void mh_h_core_i18n(mh_ctx *c) __attribute__((weak));
void mh_h_core_index(mh_ctx *c) __attribute__((weak));
void mh_h_core_list_users(mh_ctx *c) __attribute__((weak));
void mh_h_core_login(mh_ctx *c) __attribute__((weak));
void mh_h_core_logout(mh_ctx *c) __attribute__((weak));
void mh_h_core_me(mh_ctx *c) __attribute__((weak));
void mh_h_core_metrics(mh_ctx *c) __attribute__((weak));
void mh_h_core_my_channels(mh_ctx *c) __attribute__((weak));
void mh_h_core_my_sessions(mh_ctx *c) __attribute__((weak));
void mh_h_core_overview(mh_ctx *c) __attribute__((weak));
void mh_h_core_rover_app(mh_ctx *c) __attribute__((weak));
void mh_h_core_rover_icon(mh_ctx *c) __attribute__((weak));
void mh_h_core_rover_links(mh_ctx *c) __attribute__((weak));
void mh_h_core_rover_manifest(mh_ctx *c) __attribute__((weak));
void mh_h_core_rover_page(mh_ctx *c) __attribute__((weak));
void mh_h_core_rover_sw(mh_ctx *c) __attribute__((weak));
void mh_h_core_set_my_channels(mh_ctx *c) __attribute__((weak));
void mh_h_core_update_user(mh_ctx *c) __attribute__((weak));
void mh_h_core_vendor_leaflet(mh_ctx *c) __attribute__((weak));
void mh_h_core_well_known(mh_ctx *c) __attribute__((weak));
void mh_h_core_ws(mh_ctx *c) __attribute__((weak));
void mh_h_decipede_config(mh_ctx *c) __attribute__((weak));
void mh_h_decipede_firmware_file(mh_ctx *c) __attribute__((weak));
void mh_h_decipede_firmware_manifest(mh_ctx *c) __attribute__((weak));
void mh_h_decipede_network_create(mh_ctx *c) __attribute__((weak));
void mh_h_decipede_network_get(mh_ctx *c) __attribute__((weak));
void mh_h_decipede_seen_delete(mh_ctx *c) __attribute__((weak));
void mh_h_decipede_seen_list(mh_ctx *c) __attribute__((weak));
void mh_h_decipede_telemetry(mh_ctx *c) __attribute__((weak));
void mh_h_dns_credentials_check(mh_ctx *c) __attribute__((weak));
void mh_h_dns_credentials_create(mh_ctx *c) __attribute__((weak));
void mh_h_dns_credentials_list(mh_ctx *c) __attribute__((weak));
void mh_h_dns_credentials_remove(mh_ctx *c) __attribute__((weak));
void mh_h_engine_network(mh_ctx *c) __attribute__((weak));
void mh_h_engine_network_adopt(mh_ctx *c) __attribute__((weak));
void mh_h_engine_ppp_adopt(mh_ctx *c) __attribute__((weak));
void mh_h_engine_ppp_base(mh_ctx *c) __attribute__((weak));
void mh_h_engine_ppp_history(mh_ctx *c) __attribute__((weak));
void mh_h_engine_ppp_status(mh_ctx *c) __attribute__((weak));
void mh_h_engine_ppp_update_settings(mh_ctx *c) __attribute__((weak));
void mh_h_engine_ssr_create_source(mh_ctx *c) __attribute__((weak));
void mh_h_engine_ssr_delete_source(mh_ctx *c) __attribute__((weak));
void mh_h_engine_ssr_sourcetable(mh_ctx *c) __attribute__((weak));
void mh_h_engine_ssr_status(mh_ctx *c) __attribute__((weak));
void mh_h_engine_ssr_update_config(mh_ctx *c) __attribute__((weak));
void mh_h_engine_ssr_update_source(mh_ctx *c) __attribute__((weak));
void mh_h_engine_watch_bases(mh_ctx *c) __attribute__((weak));
void mh_h_engine_watch_get(mh_ctx *c) __attribute__((weak));
void mh_h_engine_watch_patch(mh_ctx *c) __attribute__((weak));
void mh_h_failover_action(mh_ctx *c) __attribute__((weak));
void mh_h_failover_status(mh_ctx *c) __attribute__((weak));
void mh_h_help_aide(mh_ctx *c) __attribute__((weak));
void mh_h_help_help(mh_ctx *c) __attribute__((weak));
void mh_h_host_cancel_request(mh_ctx *c) __attribute__((weak));
void mh_h_host_get(mh_ctx *c) __attribute__((weak));
void mh_h_host_history(mh_ctx *c) __attribute__((weak));
void mh_h_host_redundancy(mh_ctx *c) __attribute__((weak));
void mh_h_host_report(mh_ctx *c) __attribute__((weak));
void mh_h_host_request(mh_ctx *c) __attribute__((weak));
void mh_h_host_security_event(mh_ctx *c) __attribute__((weak));
void mh_h_invitations_claim(mh_ctx *c) __attribute__((weak));
void mh_h_invitations_confirm(mh_ctx *c) __attribute__((weak));
void mh_h_invitations_create(mh_ctx *c) __attribute__((weak));
void mh_h_invitations_list(mh_ctx *c) __attribute__((weak));
void mh_h_invitations_revoke(mh_ctx *c) __attribute__((weak));
void mh_h_mfa_admin_reset(mh_ctx *c) __attribute__((weak));
void mh_h_mfa_disable(mh_ctx *c) __attribute__((weak));
void mh_h_mfa_enable(mh_ctx *c) __attribute__((weak));
void mh_h_mfa_recovery(mh_ctx *c) __attribute__((weak));
void mh_h_mfa_setup(mh_ctx *c) __attribute__((weak));
void mh_h_mfa_status(mh_ctx *c) __attribute__((weak));
void mh_h_ops_ack_alert(mh_ctx *c) __attribute__((weak));
void mh_h_ops_alerts(mh_ctx *c) __attribute__((weak));
void mh_h_ops_create_transform(mh_ctx *c) __attribute__((weak));
void mh_h_ops_delete_transform(mh_ctx *c) __attribute__((weak));
void mh_h_ops_drop_session(mh_ctx *c) __attribute__((weak));
void mh_h_ops_inspect(mh_ctx *c) __attribute__((weak));
void mh_h_ops_list_transforms(mh_ctx *c) __attribute__((weak));
void mh_h_ops_rovers_map(mh_ctx *c) __attribute__((weak));
void mh_h_ops_sessions(mh_ctx *c) __attribute__((weak));
void mh_h_ops_stats_base(mh_ctx *c) __attribute__((weak));
void mh_h_ops_stats_export(mh_ctx *c) __attribute__((weak));
void mh_h_ops_stats_network(mh_ctx *c) __attribute__((weak));
void mh_h_ops_stats_rtcm(mh_ctx *c) __attribute__((weak));
void mh_h_ops_update_transform(mh_ctx *c) __attribute__((weak));
void mh_h_pairing_accept(mh_ctx *c) __attribute__((weak));
void mh_h_pairing_cancel(mh_ctx *c) __attribute__((weak));
void mh_h_pairing_confirm(mh_ctx *c) __attribute__((weak));
void mh_h_pairing_list(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_stations_liees(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_station_delier(mh_ctx *c) __attribute__((weak));
void mh_h_pairing_open(mh_ctx *c) __attribute__((weak));
void mh_h_pairing_poll(mh_ctx *c) __attribute__((weak));
void mh_h_pairing_refuse(mh_ctx *c) __attribute__((weak));
void mh_h_pairing_reveal(mh_ctx *c) __attribute__((weak));
void mh_h_pairing_auto_cancel(mh_ctx *c) __attribute__((weak));
void mh_h_pairing_auto_get_policy(mh_ctx *c) __attribute__((weak));
void mh_h_pairing_auto_put_policy(mh_ctx *c) __attribute__((weak));
void mh_h_password_forgot(mh_ctx *c) __attribute__((weak));
void mh_h_password_options(mh_ctx *c) __attribute__((weak));
void mh_h_password_reset(mh_ctx *c) __attribute__((weak));
void mh_h_privacy_page(mh_ctx *c) __attribute__((weak));
void mh_h_public_casters_action(mh_ctx *c) __attribute__((weak));
void mh_h_public_casters_create(mh_ctx *c) __attribute__((weak));
void mh_h_public_casters_dns_access(mh_ctx *c) __attribute__((weak));
void mh_h_public_casters_for_base(mh_ctx *c) __attribute__((weak));
void mh_h_public_casters_list(mh_ctx *c) __attribute__((weak));
void mh_h_public_casters_list_members(mh_ctx *c) __attribute__((weak));
void mh_h_public_casters_members(mh_ctx *c) __attribute__((weak));
void mh_h_public_casters_readiness(mh_ctx *c) __attribute__((weak));
void mh_h_receivers_base_receiver(mh_ctx *c) __attribute__((weak));
void mh_h_receivers_firmware_delete(mh_ctx *c) __attribute__((weak));
void mh_h_receivers_firmware_list(mh_ctx *c) __attribute__((weak));
void mh_h_receivers_firmware_upload(mh_ctx *c) __attribute__((weak));
void mh_h_receivers_order_cancel(mh_ctx *c) __attribute__((weak));
void mh_h_receivers_order_create(mh_ctx *c) __attribute__((weak));
void mh_h_receivers_order_list(mh_ctx *c) __attribute__((weak));
void mh_h_receivers_station_file(mh_ctx *c) __attribute__((weak));
void mh_h_receivers_station_order(mh_ctx *c) __attribute__((weak));
void mh_h_receivers_station_report(mh_ctx *c) __attribute__((weak));
void mh_h_reports_export(mh_ctx *c) __attribute__((weak));
void mh_h_reports_list(mh_ctx *c) __attribute__((weak));
void mh_h_reports_post(mh_ctx *c) __attribute__((weak));
void mh_h_reports_set_status(mh_ctx *c) __attribute__((weak));
void mh_h_resources_apply(mh_ctx *c) __attribute__((weak));
void mh_h_resources_get(mh_ctx *c) __attribute__((weak));
void mh_h_resources_reconcile(mh_ctx *c) __attribute__((weak));
void mh_h_resources_save(mh_ctx *c) __attribute__((weak));
void mh_h_rinex_portal_get(mh_ctx *c) __attribute__((weak));
void mh_h_rover_advice_get(mh_ctx *c) __attribute__((weak));
void mh_h_rover_advice_post(mh_ctx *c) __attribute__((weak));
void mh_h_rover_base_one(mh_ctx *c) __attribute__((weak));
void mh_h_rover_bases(mh_ctx *c) __attribute__((weak));
void mh_h_rover_apps_create(mh_ctx *c) __attribute__((weak));
void mh_h_rover_apps_list(mh_ctx *c) __attribute__((weak));
void mh_h_rover_apps_revoke(mh_ctx *c) __attribute__((weak));
void mh_h_rover_devices_create(mh_ctx *c) __attribute__((weak));
void mh_h_rover_devices_erase(mh_ctx *c) __attribute__((weak));
void mh_h_rover_devices_list(mh_ctx *c) __attribute__((weak));
void mh_h_rover_devices_revoke(mh_ctx *c) __attribute__((weak));
void mh_h_rover_devices_session(mh_ctx *c) __attribute__((weak));
void mh_h_rover_events_events(mh_ctx *c) __attribute__((weak));
void mh_h_rover_events_operator_message(mh_ctx *c) __attribute__((weak));
void mh_h_rover_ppk_create(mh_ctx *c) __attribute__((weak));
void mh_h_rover_ppk_positions(mh_ctx *c) __attribute__((weak));
void mh_h_rover_ppk_status(mh_ctx *c) __attribute__((weak));
void mh_h_rover_rinex_create(mh_ctx *c) __attribute__((weak));
void mh_h_rover_rinex_download(mh_ctx *c) __attribute__((weak));
void mh_h_rover_rinex_files(mh_ctx *c) __attribute__((weak));
void mh_h_rover_rinex_status(mh_ctx *c) __attribute__((weak));
void mh_h_rover_ws_ws_ntrip(mh_ctx *c) __attribute__((weak));
void mh_h_rover_ws_ws_ticket(mh_ctx *c) __attribute__((weak));
void mh_h_rovers_ack_flag(mh_ctx *c) __attribute__((weak));
void mh_h_rovers_create_block(mh_ctx *c) __attribute__((weak));
void mh_h_rovers_drop_rover(mh_ctx *c) __attribute__((weak));
void mh_h_rovers_flags(mh_ctx *c) __attribute__((weak));
void mh_h_rovers_flags_summary(mh_ctx *c) __attribute__((weak));
void mh_h_rovers_get_one(mh_ctx *c) __attribute__((weak));
void mh_h_rovers_journal(mh_ctx *c) __attribute__((weak));
void mh_h_rovers_lift_block(mh_ctx *c) __attribute__((weak));
void mh_h_rovers_list(mh_ctx *c) __attribute__((weak));
void mh_h_rovers_list_blocks(mh_ctx *c) __attribute__((weak));
void mh_h_rovers_stats(mh_ctx *c) __attribute__((weak));
void mh_h_search_search(mh_ctx *c) __attribute__((weak));
void mh_h_service_probe_api_create(mh_ctx *c) __attribute__((weak));
void mh_h_service_probe_api_list(mh_ctx *c) __attribute__((weak));
void mh_h_service_probe_api_remove(mh_ctx *c) __attribute__((weak));
void mh_h_service_probe_api_results(mh_ctx *c) __attribute__((weak));
void mh_h_service_probe_api_update(mh_ctx *c) __attribute__((weak));
void mh_h_station_events(mh_ctx *c) __attribute__((weak));
void mh_h_station_fleet_context(mh_ctx *c) __attribute__((weak));
void mh_h_station_generations(mh_ctx *c) __attribute__((weak));
void mh_h_station_issue_token(mh_ctx *c) __attribute__((weak));
void mh_h_station_list_tokens(mh_ctx *c) __attribute__((weak));
void mh_h_station_meta(mh_ctx *c) __attribute__((weak));
void mh_h_station_metadata(mh_ctx *c) __attribute__((weak));
void mh_h_station_metadata_put(mh_ctx *c) __attribute__((weak));
void mh_h_station_operation(mh_ctx *c) __attribute__((weak));
void mh_h_station_operator_message(mh_ctx *c) __attribute__((weak));
void mh_h_station_position_check(mh_ctx *c) __attribute__((weak));
void mh_h_station_position_history(mh_ctx *c) __attribute__((weak));
void mh_h_station_reference_change(mh_ctx *c) __attribute__((weak));
void mh_h_station_revoke_token(mh_ctx *c) __attribute__((weak));
void mh_h_station_rotate_token(mh_ctx *c) __attribute__((weak));
void mh_h_station_station_ca(mh_ctx *c) __attribute__((weak));
void mh_h_station_status(mh_ctx *c) __attribute__((weak));
void mh_h_station_stream_advice(mh_ctx *c) __attribute__((weak));
void mh_h_station_stream_health(mh_ctx *c) __attribute__((weak));
void mh_h_station_telemetry(mh_ctx *c) __attribute__((weak));
void mh_h_storage_action(mh_ctx *c) __attribute__((weak));
void mh_h_survey_adopt(mh_ctx *c) __attribute__((weak));
void mh_h_survey_antennas(mh_ctx *c) __attribute__((weak));
void mh_h_survey_cancel(mh_ctx *c) __attribute__((weak));
void mh_h_survey_create(mh_ctx *c) __attribute__((weak));
void mh_h_survey_list(mh_ctx *c) __attribute__((weak));
void mh_h_updates_fleet(mh_ctx *c) __attribute__((weak));
void mh_h_updates_release_binary(mh_ctx *c) __attribute__((weak));
void mh_h_updates_release_create(mh_ctx *c) __attribute__((weak));
void mh_h_updates_release_delete(mh_ctx *c) __attribute__((weak));
void mh_h_updates_release_list(mh_ctx *c) __attribute__((weak));
void mh_h_updates_release_signed(mh_ctx *c) __attribute__((weak));
void mh_h_updates_rollout_cancel(mh_ctx *c) __attribute__((weak));
void mh_h_updates_rollout_create(mh_ctx *c) __attribute__((weak));
void mh_h_updates_rollout_get(mh_ctx *c) __attribute__((weak));
void mh_h_updates_rollout_list(mh_ctx *c) __attribute__((weak));
void mh_h_updates_rollout_resume(mh_ctx *c) __attribute__((weak));
void mh_h_updates_rotate_key(mh_ctx *c) __attribute__((weak));
void mh_h_updates_station_binary(mh_ctx *c) __attribute__((weak));
void mh_h_updates_station_report(mh_ctx *c) __attribute__((weak));
void mh_h_updates_station_update(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_bases(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_coverage(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_coverage_refresh(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_create_probe(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_decide(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_delete_coordinates(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_delete_probe(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_import_coordinates(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_list_coordinates(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_probes(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_reload(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_rovers(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_stats(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_status(mh_ctx *c) __attribute__((weak));
void mh_h_vbs_update_probe(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_archive_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_archive_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_archive_effacer(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_archive_base_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_archive_base_regler(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_traces_rovers_lire(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_traces_rovers_regler(mh_ctx *c) __attribute__((weak));

const mh_route mh_routes[] = {
	{"POST", "/api/v1/auth/login", mh_h_core_login, 0, "core::login"},
	{"GET", "/api/v1/auth/forgot", mh_h_password_options, 0, "password::options"},
	{"POST", "/api/v1/auth/forgot", mh_h_password_forgot, 0, "password::forgot"},
	{"POST", "/api/v1/auth/reset", mh_h_password_reset, 0, "password::reset"},
	{"POST", "/api/v1/auth/logout", mh_h_core_logout, 0, "core::logout"},
	{"GET", "/api/v1/auth/totp", mh_h_mfa_status, 0, "mfa::status"},
	{"POST", "/api/v1/auth/totp/setup", mh_h_mfa_setup, 0, "mfa::setup"},
	{"POST", "/api/v1/auth/totp/enable", mh_h_mfa_enable, 0, "mfa::enable"},
	{"POST", "/api/v1/auth/totp/disable", mh_h_mfa_disable, 0, "mfa::disable"},
	{"POST", "/api/v1/auth/totp/recovery", mh_h_mfa_recovery, 0, "mfa::recovery"},
	{"POST", "/api/v1/users/{id}/totp/reset", mh_h_mfa_admin_reset, 0, "mfa::admin_reset"},
	{"POST", "/api/v1/register", mh_h_bases_register, 0, "bases::register"},
	{"POST", "/api/v1/ingest/telemetry", mh_h_bases_telemetry, 0, "bases::telemetry"},
	{"GET", "/api/v1/meta", mh_h_station_meta, 0, "station::meta"},
	{"GET", "/api/v1/branding", mh_h_branding_get, 0, "branding::get"},
	{"PUT", "/api/v1/branding", mh_h_branding_put, 0, "branding::put"},
	{"GET", "/api/v1/reports", mh_h_reports_list, 0, "reports::list"},
	{"POST", "/api/v1/reports", mh_h_reports_post, 0, "reports::post"},
	{"GET", "/api/v1/reports/export", mh_h_reports_export, 0, "reports::export"},
	{"PATCH", "/api/v1/reports/{fingerprint}", mh_h_reports_set_status, 0, "reports::set_status"},
	{"GET", "/api/v1/decipede/network", mh_h_decipede_network_get, 0, "decipede::network_get"},
	{"POST", "/api/v1/decipede/network", mh_h_decipede_network_create, 0, "decipede::network_create"},
	{"GET", "/api/v1/decipede/seen", mh_h_decipede_seen_list, 0, "decipede::seen_list"},
	{"DELETE", "/api/v1/decipede/seen/{id}", mh_h_decipede_seen_delete, 0, "decipede::seen_delete"},
	{"GET", "/api/v1/decipede/{token}/config.json", mh_h_decipede_config, 0, "decipede::config"},
	{"POST", "/api/v1/decipede/{token}/telemetry", mh_h_decipede_telemetry, 0, "decipede::telemetry"},
	{"GET", "/api/v1/decipede/{token}/firmware.json", mh_h_decipede_firmware_manifest, 0, "decipede::firmware_manifest"},
	{"GET", "/api/v1/decipede/{token}/firmware/{name}", mh_h_decipede_firmware_file, 0, "decipede::firmware_file"},
	{"GET", "/api/v1/updates/releases", mh_h_updates_release_list, 0, "updates::release_list"},
	{"DELETE", "/api/v1/updates/releases/{id}", mh_h_updates_release_delete, 0, "updates::release_delete"},
	{"GET", "/api/v1/updates/releases/{id}/signed.json", mh_h_updates_release_signed, 0, "updates::release_signed"},
	{"GET", "/api/v1/updates/releases/{id}/binary", mh_h_updates_release_binary, 0, "updates::release_binary"},
	{"POST", "/api/v1/updates/signing-key/rotate", mh_h_updates_rotate_key, 0, "updates::rotate_key"},
	{"GET", "/api/v1/updates/rollouts", mh_h_updates_rollout_list, 0, "updates::rollout_list"},
	{"POST", "/api/v1/updates/rollouts", mh_h_updates_rollout_create, 0, "updates::rollout_create"},
	{"GET", "/api/v1/updates/rollouts/{id}", mh_h_updates_rollout_get, 0, "updates::rollout_get"},
	{"POST", "/api/v1/updates/rollouts/{id}/cancel", mh_h_updates_rollout_cancel, 0, "updates::rollout_cancel"},
	{"POST", "/api/v1/updates/rollouts/{id}/resume", mh_h_updates_rollout_resume, 0, "updates::rollout_resume"},
	{"GET", "/api/v1/updates/fleet", mh_h_updates_fleet, 0, "updates::fleet"},
	{"GET", "/api/v1/receivers/firmwares", mh_h_receivers_firmware_list, 0, "receivers::firmware_list"},
	{"DELETE", "/api/v1/receivers/firmwares/{id}", mh_h_receivers_firmware_delete, 0, "receivers::firmware_delete"},
	{"GET", "/api/v1/receivers/updates", mh_h_receivers_order_list, 0, "receivers::order_list"},
	{"POST", "/api/v1/receivers/updates", mh_h_receivers_order_create, 0, "receivers::order_create"},
	{"POST", "/api/v1/receivers/updates/{id}/cancel", mh_h_receivers_order_cancel, 0, "receivers::order_cancel"},
	{"GET", "/api/v1/station/receiver-update", mh_h_receivers_station_order, 0, "receivers::station_order"},
	{"GET", "/api/v1/station/receiver-update/{id}/file", mh_h_receivers_station_file, 0, "receivers::station_file"},
	{"POST", "/api/v1/station/receiver-update/{id}/report", mh_h_receivers_station_report, 0, "receivers::station_report"},
	{"GET", "/api/v1/station/update", mh_h_updates_station_update, 0, "updates::station_update"},
	{"GET", "/api/v1/station/update/{id}/binary", mh_h_updates_station_binary, 0, "updates::station_binary"},
	{"POST", "/api/v1/station/update/{id}/report", mh_h_updates_station_report, 0, "updates::station_report"},
	{"GET", "/api/v1/station/status", mh_h_station_status, 0, "station::status"},
	{"GET", "/api/v1/station/generations", mh_h_station_generations, 0, "station::generations"},
	{"GET", "/api/v1/station/position-check", mh_h_station_position_check, 0, "station::position_check"},
	{"GET", "/api/v1/station/position-check/history", mh_h_station_position_history, 0, "station::position_history"},
	{"GET", "/api/v1/station/stream-advice", mh_h_station_stream_advice, 0, "station::stream_advice"},
	{"GET", "/api/v1/station/fleet-context", mh_h_station_fleet_context, 0, "station::fleet_context"},
	{"GET", "/api/v1/station/events", mh_h_station_events, 0, "station::events"},
	{"GET", "/api/v1/station/metadata", mh_h_station_metadata, 0, "station::metadata"},
	{"PUT", "/api/v1/station/metadata", mh_h_station_metadata_put, 0, "station::metadata_put"},
	{"POST", "/api/v1/station/telemetry", mh_h_station_telemetry, 0, "station::telemetry"},
	{"POST", "/api/v1/station/reference-change", mh_h_station_reference_change, 0, "station::reference_change"},
	{"GET", "/api/v1/station/operations/{key}", mh_h_station_operation, 0, "station::operation"},
	{"GET", "/api/v1/bases/{mp}/station-tokens", mh_h_station_list_tokens, 0, "station::list_tokens"},
	{"POST", "/api/v1/bases/{mp}/station-tokens", mh_h_station_issue_token, 0, "station::issue_token"},
	{"DELETE", "/api/v1/station-tokens/{id}", mh_h_station_revoke_token, 0, "station::revoke_token"},
	{"POST", "/api/v1/station-tokens/{id}/rotate", mh_h_station_rotate_token, 0, "station::rotate_token"},
	{"GET", "/api/v1/station-invitations", mh_h_invitations_list, 0, "invitations::list"},
	{"POST", "/api/v1/station-invitations", mh_h_invitations_create, 0, "invitations::create"},
	{"DELETE", "/api/v1/station-invitations/{id}", mh_h_invitations_revoke, 0, "invitations::revoke"},
	{"GET", "/api/v1/public-casters", mh_h_public_casters_list, 0, "public_casters::list"},
	{"POST", "/api/v1/public-casters", mh_h_public_casters_create, 0, "public_casters::create"},
	{"POST", "/api/v1/public-casters/{id}/actions", mh_h_public_casters_action, 0, "public_casters::action"},
	{"GET", "/api/v1/public-casters/{id}/readiness", mh_h_public_casters_readiness, 0, "public_casters::readiness"},
	{"POST", "/api/v1/public-casters/{id}/dns-access", mh_h_public_casters_dns_access, 0, "public_casters::dns_access"},
	{"GET", "/api/v1/dns-credentials", mh_h_dns_credentials_list, 0, "dns_credentials::list"},
	{"POST", "/api/v1/dns-credentials", mh_h_dns_credentials_create, 0, "dns_credentials::create"},
	{"POST", "/api/v1/dns-credentials/{id}/remove", mh_h_dns_credentials_remove, 0, "dns_credentials::remove"},
	{"POST", "/api/v1/dns-credentials/{id}/check", mh_h_dns_credentials_check, 0, "dns_credentials::check"},
	{"GET", "/api/v1/bases/{mp}/public-casters", mh_h_public_casters_for_base, 0, "public_casters::for_base"},
	{"GET", "/api/v1/public-casters/{id}/members", mh_h_public_casters_list_members, 0, "public_casters::list_members"},
	{"POST", "/api/v1/public-casters/{id}/members", mh_h_public_casters_members, 0, "public_casters::members"},
	{"GET", "/api/v1/station-ca", mh_h_station_station_ca, 0, "station::station_ca"},
	{"POST", "/api/v1/bases/{mp}/station-message", mh_h_station_operator_message, 0, "station::operator_message"},
	{"GET", "/api/v1/me", mh_h_core_me, 0, "core::me"},
	{"POST", "/api/v1/me/password", mh_h_core_change_password, 0, "core::change_password"},
	{"GET", "/api/v1/me/sessions", mh_h_core_my_sessions, 0, "core::my_sessions"},
	{"POST", "/api/v1/me/sessions/revoke-all", mh_h_core_close_all_sessions, 0, "core::close_all_sessions"},
	{"DELETE", "/api/v1/me/sessions/{id}", mh_h_core_close_session, 0, "core::close_session"},
	{"GET", "/api/v1/me/channels", mh_h_core_my_channels, 0, "core::my_channels"},
	{"PATCH", "/api/v1/me/channels", mh_h_core_set_my_channels, 0, "core::set_my_channels"},
	{"GET", "/api/v1/host", mh_h_host_get, 0, "host::get"},
	{"GET", "/api/v1/host/resources", mh_h_resources_get, 0, "resources::get"},
	{"POST", "/api/v1/host/resources", mh_h_resources_save, 0, "resources::save"},
	{"POST", "/api/v1/host/resources/apply", mh_h_resources_apply, 0, "resources::apply"},
	{"POST", "/api/v1/host/resources/reconcile", mh_h_resources_reconcile, 0, "resources::reconcile"},
	{"POST", "/api/v1/host/storage", mh_h_storage_action, 0, "storage::action"},
	{"GET", "/api/v1/host/redundancy", mh_h_host_redundancy, 0, "host::redundancy"},
	{"GET", "/api/v1/host/redundancy/control", mh_h_failover_status, 0, "failover::status"},
	{"POST", "/api/v1/host/redundancy/control", mh_h_failover_action, 0, "failover::action"},
	{"GET", "/api/v1/host/history", mh_h_host_history, 0, "host::history"},
	{"POST", "/api/v1/host/report", mh_h_host_report, 0, "host::report"},
	{"POST", "/api/v1/host/security-event", mh_h_host_security_event, 0, "host::security_event"},
	{"POST", "/api/v1/host/request", mh_h_host_request, 0, "host::request"},
	{"DELETE", "/api/v1/host/request", mh_h_host_cancel_request, 0, "host::cancel_request"},
	{"GET", "/api/v1/watch", mh_h_engine_watch_get, 0, "engine::watch_get"},
	{"PATCH", "/api/v1/watch", mh_h_engine_watch_patch, 0, "engine::watch_patch"},
	{"GET", "/api/v1/network", mh_h_engine_network, 0, "engine::network"},
	{"POST", "/api/v1/network/adopt", mh_h_engine_network_adopt, 0, "engine::network_adopt"},
	{"GET", "/api/v1/watch/bases", mh_h_engine_watch_bases, 0, "engine::watch_bases"},
	{"GET", "/api/v1/users", mh_h_core_list_users, 0, "core::list_users"},
	{"POST", "/api/v1/users", mh_h_core_create_user, 0, "core::create_user"},
	{"PATCH", "/api/v1/users/{id}", mh_h_core_update_user, 0, "core::update_user"},
	{"DELETE", "/api/v1/users/{id}", mh_h_core_delete_user, 0, "core::delete_user"},
	{"GET", "/api/v1/overview", mh_h_core_overview, 0, "core::overview"},
	{"GET", "/api/v1/caster/status", mh_h_core_caster_status, 0, "core::caster_status"},
	{"POST", "/api/v1/caster/reload", mh_h_core_caster_reload, 0, "core::caster_reload"},
	{"GET", "/api/v1/ws", mh_h_core_ws, 0, "core::ws"},
	{"GET", "/api/v1/bases", mh_h_bases_list, 0, "bases::list"},
	{"POST", "/api/v1/bases", mh_h_bases_create, 0, "bases::create"},
	{"GET", "/api/v1/monitoring", mh_h_bases_monitoring, 0, "bases::monitoring"},
	{"GET", "/api/v1/bases/{mp}/surveys", mh_h_survey_list, 0, "survey::list"},
	{"POST", "/api/v1/bases/{mp}/surveys", mh_h_survey_create, 0, "survey::create"},
	{"POST", "/api/v1/surveys/{id}/cancel", mh_h_survey_cancel, 0, "survey::cancel"},
	{"POST", "/api/v1/surveys/{id}/adopt", mh_h_survey_adopt, 0, "survey::adopt"},
	{"GET", "/api/v1/antex/antennas", mh_h_survey_antennas, 0, "survey::antennas"},
	{"POST", "/api/v1/bases/bulk", mh_h_bases_bulk, 0, "bases::bulk"},
	{"GET", "/api/v1/bases/{mp}", mh_h_bases_get_one, 0, "bases::get_one"},
	{"PATCH", "/api/v1/bases/{mp}", mh_h_bases_update, 0, "bases::update"},
	{"DELETE", "/api/v1/bases/{mp}", mh_h_bases_archive, 0, "bases::archive"},
	{"POST", "/api/v1/bases/{mp}/state", mh_h_bases_set_state, 0, "bases::set_state"},
	{"GET", "/api/v1/streams/{mp}/health", mh_h_station_stream_health, 0, "station::stream_health"},
	{"POST", "/api/v1/rover-messages", mh_h_rover_events_operator_message, 0, "rover_events::operator_message"},
	{"GET", "/api/v1/search", mh_h_search_search, 0, "search::search"},
	{"GET", "/api/v1/agents", mh_h_agent_list, 0, "agent::list"},
	{"POST", "/api/v1/agents", mh_h_agent_create, 0, "agent::create"},
	{"DELETE", "/api/v1/agents/{id}", mh_h_agent_revoke, 0, "agent::revoke"},
	{"GET", "/api/v1/agent/brief", mh_h_agent_brief, 0, "agent::brief"},
	{"GET", "/api/v1/fleet/agents", mh_h_agent_fleet_agents, 0, "agent::fleet_agents"},
	{"GET", "/api/v1/agent/proposals", mh_h_agent_proposals, 0, "agent::proposals"},
	{"POST", "/api/v1/agent/proposals", mh_h_agent_propose, 0, "agent::propose"},
	{"POST", "/api/v1/agent/proposals/{id}/approve", mh_h_agent_approve, 0, "agent::approve"},
	{"POST", "/api/v1/agent/proposals/{id}/reject", mh_h_agent_reject, 0, "agent::reject"},
	{"GET", "/api/v1/ai/budget", mh_h_agent_ai_budget, 0, "agent::ai_budget"},
	{"PATCH", "/api/v1/ai/budget", mh_h_agent_ai_set_budget, 0, "agent::ai_set_budget"},
	{"POST", "/api/v1/ai/ask", mh_h_agent_ai_ask, 0, "agent::ai_ask"},
	{"GET", "/api/v1/ai/requests", mh_h_agent_ai_requests, 0, "agent::ai_requests"},
	{"GET", "/api/v1/rover-apps", mh_h_rover_apps_list, 0, "rover_apps::list"},
	{"POST", "/api/v1/rover-apps", mh_h_rover_apps_create, 0, "rover_apps::create"},
	{"DELETE", "/api/v1/rover-apps/{id}", mh_h_rover_apps_revoke, 0, "rover_apps::revoke"},
	{"POST", "/api/v1/bases/{mp}/credentials", mh_h_bases_regenerate_credentials, 0, "bases::regenerate_credentials"},
	{"GET", "/api/v1/bases/{mp}/qc", mh_h_bases_qc_series, 0, "bases::qc_series"},
	{"GET", "/api/v1/bases/{mp}/sky", mh_h_bases_sky, 0, "bases::sky"},
	{"GET", "/api/v1/bases/{mp}/rinex", mh_h_rinex_portal_get, 0, "rinex_portal::get"},
	{"GET", "/api/v1/bases/{mp}/rtk", mh_h_bases_rtk_series, 0, "bases::rtk_series"},
	{"GET", "/api/v1/bases/{mp}/hybrid", mh_h_bases_hybrid_series, 0, "bases::hybrid_series"},
	{"GET", "/api/v1/bases/{mp}/network", mh_h_bases_network_series, 0, "bases::network_series"},
	{"GET", "/api/v1/stats/rtcm", mh_h_ops_stats_rtcm, 0, "ops::stats_rtcm"},
	{"GET", "/api/v1/bases/{mp}/positions", mh_h_bases_positions, 0, "bases::positions"},
	{"GET", "/api/v1/bases/{mp}/receiver", mh_h_receivers_base_receiver, 0, "receivers::base_receiver"},
	{"POST", "/api/v1/bases/{mp}/vpn", mh_h_bases_vpn_create, 0, "bases::vpn_create"},
	{"DELETE", "/api/v1/bases/{mp}/vpn", mh_h_bases_vpn_delete, 0, "bases::vpn_delete"},
	{"GET", "/api/v1/vpn", mh_h_bases_vpn_list, 0, "bases::vpn_list"},
	{"GET", "/api/v1/benches", mh_h_bases_list_benches, 0, "bases::list_benches"},
	{"POST", "/api/v1/benches", mh_h_bases_create_bench, 0, "bases::create_bench"},
	{"GET", "/api/v1/benches/{name}", mh_h_bases_get_bench, 0, "bases::get_bench"},
	{"GET", "/api/v1/sessions", mh_h_ops_sessions, 0, "ops::sessions"},
	{"DELETE", "/api/v1/sessions/{caster_id}", mh_h_ops_drop_session, 0, "ops::drop_session"},
	{"GET", "/api/v1/rovers", mh_h_rovers_list, 0, "rovers::list"},
	{"GET", "/api/v1/rovers/map", mh_h_ops_rovers_map, 0, "ops::rovers_map"},
	{"GET", "/api/v1/rovers/stats", mh_h_rovers_stats, 0, "rovers::stats"},
	{"GET", "/api/v1/rovers/{id}", mh_h_rovers_get_one, 0, "rovers::get_one"},
	{"POST", "/api/v1/rovers/{id}/drop", mh_h_rovers_drop_rover, 0, "rovers::drop_rover"},
	{"GET", "/api/v1/moderation/flags", mh_h_rovers_flags, 0, "rovers::flags"},
	{"GET", "/api/v1/moderation/flags/summary", mh_h_rovers_flags_summary, 0, "rovers::flags_summary"},
	{"POST", "/api/v1/moderation/flags/{id}/ack", mh_h_rovers_ack_flag, 0, "rovers::ack_flag"},
	{"GET", "/api/v1/moderation/blocks", mh_h_rovers_list_blocks, 0, "rovers::list_blocks"},
	{"POST", "/api/v1/moderation/blocks", mh_h_rovers_create_block, 0, "rovers::create_block"},
	{"DELETE", "/api/v1/moderation/blocks/{id}", mh_h_rovers_lift_block, 0, "rovers::lift_block"},
	{"GET", "/api/v1/moderation/journal", mh_h_rovers_journal, 0, "rovers::journal"},
	{"GET", "/api/v1/vbs", mh_h_vbs_status, 0, "vbs::status"},
	{"GET", "/api/v1/vbs/bases", mh_h_vbs_bases, 0, "vbs::bases"},
	{"GET", "/api/v1/vbs/coordinates", mh_h_vbs_list_coordinates, 0, "vbs::list_coordinates"},
	{"PUT", "/api/v1/vbs/coordinates", mh_h_vbs_import_coordinates, 0, "vbs::import_coordinates"},
	{"DELETE", "/api/v1/vbs/coordinates/{mp}", mh_h_vbs_delete_coordinates, 0, "vbs::delete_coordinates"},
	{"POST", "/api/v1/vbs/reload", mh_h_vbs_reload, 0, "vbs::reload"},
	{"GET", "/api/v1/vbs/decide", mh_h_vbs_decide, 0, "vbs::decide"},
	{"GET", "/api/v1/vbs/coverage", mh_h_vbs_coverage, 0, "vbs::coverage"},
	{"POST", "/api/v1/vbs/coverage/refresh", mh_h_vbs_coverage_refresh, 0, "vbs::coverage_refresh"},
	{"GET", "/api/v1/vbs/probes", mh_h_vbs_probes, 0, "vbs::probes"},
	{"POST", "/api/v1/vbs/probes", mh_h_vbs_create_probe, 0, "vbs::create_probe"},
	{"PATCH", "/api/v1/vbs/probes/{id}", mh_h_vbs_update_probe, 0, "vbs::update_probe"},
	{"DELETE", "/api/v1/vbs/probes/{id}", mh_h_vbs_delete_probe, 0, "vbs::delete_probe"},
	{"GET", "/api/v1/vbs/rovers", mh_h_vbs_rovers, 0, "vbs::rovers"},
	{"GET", "/api/v1/vbs/stats", mh_h_vbs_stats, 0, "vbs::stats"},
	{"GET", "/api/v1/ppp", mh_h_engine_ppp_status, 0, "engine::ppp_status"},
	{"PATCH", "/api/v1/ppp", mh_h_engine_ppp_update_settings, 0, "engine::ppp_update_settings"},
	{"GET", "/api/v1/ppp/bases/{mp}", mh_h_engine_ppp_base, 0, "engine::ppp_base"},
	{"GET", "/api/v1/ppp/bases/{mp}/history", mh_h_engine_ppp_history, 0, "engine::ppp_history"},
	{"POST", "/api/v1/ppp/bases/{mp}/adopt", mh_h_engine_ppp_adopt, 0, "engine::ppp_adopt"},
	{"GET", "/api/v1/ssr", mh_h_engine_ssr_status, 0, "engine::ssr_status"},
	{"PATCH", "/api/v1/ssr", mh_h_engine_ssr_update_config, 0, "engine::ssr_update_config"},
	{"POST", "/api/v1/ssr/sources", mh_h_engine_ssr_create_source, 0, "engine::ssr_create_source"},
	{"POST", "/api/v1/ssr/sourcetable", mh_h_engine_ssr_sourcetable, 0, "engine::ssr_sourcetable"},
	{"PATCH", "/api/v1/ssr/sources/{id}", mh_h_engine_ssr_update_source, 0, "engine::ssr_update_source"},
	{"DELETE", "/api/v1/ssr/sources/{id}", mh_h_engine_ssr_delete_source, 0, "engine::ssr_delete_source"},
	{"GET", "/api/v1/stats/network", mh_h_ops_stats_network, 0, "ops::stats_network"},
	{"GET", "/api/v1/stats/bases/{mp}", mh_h_ops_stats_base, 0, "ops::stats_base"},
	{"GET", "/api/v1/stats/export.csv", mh_h_ops_stats_export, 0, "ops::stats_export"},
	{"GET", "/api/v1/alerts", mh_h_ops_alerts, 0, "ops::alerts"},
	{"POST", "/api/v1/alerts/{id}/ack", mh_h_ops_ack_alert, 0, "ops::ack_alert"},
	{"GET", "/api/v1/transforms", mh_h_ops_list_transforms, 0, "ops::list_transforms"},
	{"POST", "/api/v1/transforms", mh_h_ops_create_transform, 0, "ops::create_transform"},
	{"PATCH", "/api/v1/transforms/{id}", mh_h_ops_update_transform, 0, "ops::update_transform"},
	{"DELETE", "/api/v1/transforms/{id}", mh_h_ops_delete_transform, 0, "ops::delete_transform"},
	{"GET", "/api/v1/rtcm/inspect/{mp}", mh_h_ops_inspect, 0, "ops::inspect"},
	{"GET", "/api/v1/rover/bases", mh_h_rover_bases, 0, "rover::bases"},
	{"GET", "/api/v1/rover/bases/{mp}", mh_h_rover_base_one, 0, "rover::base_one"},
	{"GET", "/api/v1/rover/advice", mh_h_rover_advice_get, 0, "rover::advice_get"},
	{"POST", "/api/v1/rover/advice", mh_h_rover_advice_post, 0, "rover::advice_post"},
	{"POST", "/api/v1/rover/ws-ticket", mh_h_rover_ws_ws_ticket, 0, "rover_ws::ws_ticket"},
	{"GET", "/api/v1/rover/ntrip/{mount}", mh_h_rover_ws_ws_ntrip, 0, "rover_ws::ws_ntrip"},
	{"GET", "/api/v1/rover/devices", mh_h_rover_devices_list, 0, "rover_devices::list"},
	{"POST", "/api/v1/rover/devices", mh_h_rover_devices_create, 0, "rover_devices::create"},
	{"DELETE", "/api/v1/rover/devices/{id}", mh_h_rover_devices_revoke, 0, "rover_devices::revoke"},
	{"POST", "/api/v1/rover/devices/{id}/erase", mh_h_rover_devices_erase, 0, "rover_devices::erase"},
	{"GET", "/api/v1/rover/session", mh_h_rover_devices_session, 0, "rover_devices::session"},
	{"GET", "/api/v1/rover/events", mh_h_rover_events_events, 0, "rover_events::events"},
	{"GET", "/api/v1/rover/ppk/{job}", mh_h_rover_ppk_status, 0, "rover_ppk::status"},
	{"GET", "/api/v1/rover/ppk/{job}/positions.csv", mh_h_rover_ppk_positions, 0, "rover_ppk::positions"},
	{"POST", "/api/v1/rover/rinex", mh_h_rover_rinex_create, 0, "rover_rinex::create"},
	{"GET", "/api/v1/rover/rinex/{job}", mh_h_rover_rinex_status, 0, "rover_rinex::status"},
	{"GET", "/api/v1/rover/rinex/{job}/files", mh_h_rover_rinex_files, 0, "rover_rinex::files"},
	{"GET", "/api/v1/rover/rinex/{job}/files/{name}", mh_h_rover_rinex_download, 0, "rover_rinex::download"},
	{"POST", "/api/v1/station-enrollment/{id}", mh_h_invitations_claim, MH_LIMIT_PAIRING, "invitations::claim"},
	{"POST", "/api/v1/station-enrollment/{id}/confirm", mh_h_invitations_confirm, MH_LIMIT_PAIRING, "invitations::confirm"},
	{"POST", "/api/v1/pairing", mh_h_pairing_open, MH_LIMIT_PAIRING, "pairing::open"},
	{"GET", "/api/v1/pairing", mh_h_pairing_list, MH_LIMIT_PAIRING, "pairing::list"},
	{"GET", "/api/v1/pairing/linked", mh_h_c_seul_stations_liees, MH_LIMIT_PAIRING, "c_seul::stations_liees"},
	{"POST", "/api/v1/bases/{mp}/unlink-station", mh_h_c_seul_station_delier, 0, "c_seul::station_delier"},
	{"GET", "/api/v1/pairing/{id}", mh_h_pairing_poll, MH_LIMIT_PAIRING, "pairing::poll"},
	{"POST", "/api/v1/pairing/{id}/reveal", mh_h_pairing_reveal, MH_LIMIT_PAIRING, "pairing::reveal"},
	{"POST", "/api/v1/pairing/{id}/confirm", mh_h_pairing_confirm, MH_LIMIT_PAIRING, "pairing::confirm"},
	{"POST", "/api/v1/pairing/{id}/withdraw", mh_h_pairing_cancel, MH_LIMIT_PAIRING, "pairing::cancel"},
	{"POST", "/api/v1/pairing/{id}/accept", mh_h_pairing_accept, MH_LIMIT_PAIRING, "pairing::accept"},
	{"POST", "/api/v1/pairing/{id}/refuse", mh_h_pairing_refuse, MH_LIMIT_PAIRING, "pairing::refuse"},
	{"POST", "/api/v1/pairing/{id}/cancel", mh_h_pairing_auto_cancel, MH_LIMIT_PAIRING, "pairing_auto::cancel"},
	{"GET", "/api/v1/pairing/auto", mh_h_pairing_auto_get_policy, MH_LIMIT_PAIRING, "pairing_auto::get_policy"},
	{"PUT", "/api/v1/pairing/auto", mh_h_pairing_auto_put_policy, MH_LIMIT_PAIRING, "pairing_auto::put_policy"},
	{"GET", "/api/v1/service-probes", mh_h_service_probe_api_list, 0, "service_probe_api::list"},
	{"POST", "/api/v1/service-probes", mh_h_service_probe_api_create, 0, "service_probe_api::create"},
	{"PATCH", "/api/v1/service-probes/{id}", mh_h_service_probe_api_update, 0, "service_probe_api::update"},
	{"DELETE", "/api/v1/service-probes/{id}", mh_h_service_probe_api_remove, 0, "service_probe_api::remove"},
	{"GET", "/api/v1/service-probes/{id}/results", mh_h_service_probe_api_results, 0, "service_probe_api::results"},
	{"GET", "/health", mh_h_core_health, 0, "core::health"},
	{"GET", "/.well-known/rtkc-hub", mh_h_core_well_known, 0, "core::well_known"},
	{"GET", "/metrics", mh_h_core_metrics, 0, "core::metrics"},
	{"GET", "/", mh_h_core_index, 0, "core::index"},
	{"GET", "/rover", mh_h_core_rover_page, 0, "core::rover_page"},
	{"GET", "/rover-app.js", mh_h_core_rover_app, 0, "core::rover_app"},
	{"GET", "/rover-links.js", mh_h_core_rover_links, 0, "core::rover_links"},
	{"GET", "/rover.webmanifest", mh_h_core_rover_manifest, 0, "core::rover_manifest"},
	{"GET", "/rover-icon.svg", mh_h_core_rover_icon, 0, "core::rover_icon"},
	{"GET", "/rover-sw.js", mh_h_core_rover_sw, 0, "core::rover_sw"},
	{"GET", "/i18n/{name}", mh_h_core_i18n, 0, "core::i18n"},
	{"GET", "/charte.css", mh_h_core_charte, 0, "core::charte"},
	{"GET", "/vendor/leaflet/{*name}", mh_h_core_vendor_leaflet, 0, "core::vendor_leaflet"},
	{"GET", "/aide", mh_h_help_aide, 0, "help::aide"},
	{"GET", "/help", mh_h_help_help, 0, "help::help"},
	{"GET", "/vie-privee", mh_h_privacy_page, 0, "privacy::page"},
	{"POST", "/api/v1/rover/ppk", mh_h_rover_ppk_create, MH_LIMIT_ROVER_PPK, "rover_ppk::create"},
	{"POST", "/api/v1/updates/releases/upload", mh_h_updates_release_create, MH_LIMIT_RELEASE, "updates::release_create"},
	{"POST", "/api/v1/receivers/firmwares/upload", mh_h_receivers_firmware_upload, MH_LIMIT_FIRMWARE, "receivers::firmware_upload"},
	/* Routes propres au hub C (différence voulue, décision du 02/12/2026 : aucune fonction nouvelle
	 * en Rust), absentes du hub Rust : à ajouter ici, à la main. */
	{"GET", "/vendor/echarts/{*name}", mh_h_c_seul_vendor_echarts, 0, "c_seul::vendor_echarts"},
	{"GET", "/geo/{*name}", mh_h_c_seul_geo, 0, "c_seul::geo"},
	{"GET", "/polices/{*name}", mh_h_c_seul_polices, 0, "c_seul::polices"},
	/* Interface Vigie : feuille de style, scripts et polices intégrés au programme (src/routes_vigie.c). */
	{"GET", "/vigie/{*name}", mh_h_c_seul_vigie, 0, "c_seul::vigie"},
	{"GET", "/api/v1/caster/virtual", mh_h_c_seul_caster_virtual, 0, "c_seul::caster_virtual"},
	/* Rovers simultanés (pages Vigie), calculés de la table traffic : donnees_simultanes.c. */
	{"GET", "/api/v1/stats/network/concurrent", mh_h_c_seul_stats_concurrent, 0, "c_seul::stats_concurrent"},
	{"GET", "/api/v1/stats/network/peaks", mh_h_c_seul_stats_peaks, 0, "c_seul::stats_peaks"},
	{"GET", "/api/v1/vbs/coverage/assessment", mh_h_c_seul_vbs_couverture_lecture, 0, "c_seul::vbs_couverture_lecture"},
	{"GET", "/api/v1/vbs/vigie/settings", mh_h_c_seul_vbs_vigie_reglage_lire, 0, "c_seul::vbs_vigie_reglage_lire"},
	{"PUT", "/api/v1/vbs/vigie/settings", mh_h_c_seul_vbs_vigie_reglage_regler, 0, "c_seul::vbs_vigie_reglage_regler"},
	{"GET", "/api/v1/maintenance/windows", mh_h_c_seul_maintenance_list, 0, "c_seul::maintenance_list"},
	{"POST", "/api/v1/maintenance/windows", mh_h_c_seul_maintenance_create, 0, "c_seul::maintenance_create"},
	{"POST", "/api/v1/maintenance/windows/{id}/cancel", mh_h_c_seul_maintenance_cancel, 0, "c_seul::maintenance_cancel"},
	{"GET", "/api/v1/bascule/controle", mh_h_c_seul_bascule_get, 0, "c_seul::bascule_get"},
	{"PUT", "/api/v1/bascule/controle", mh_h_c_seul_bascule_put, 0, "c_seul::bascule_put"},
	/* Débits par lien (pages Vigie), calculés de la table traffic : donnees_flux.c. */
	{"GET", "/api/v1/stats/flows", mh_h_c_seul_stats_flows, 0, "c_seul::stats_flows"},
	{"GET", "/api/v1/security/csp", mh_h_c_seul_securite_csp_lire, 0, "c_seul::securite_csp_lire"},
	{"PUT", "/api/v1/security/csp", mh_h_c_seul_securite_csp_regler, 0, "c_seul::securite_csp_regler"},
	{"POST", "/api/v1/security/csp-reports", mh_h_c_seul_securite_csp_rapport, 0, "c_seul::securite_csp_rapport"},
	{"GET", "/api/v1/conservation", mh_h_c_seul_conservation_lire, 0, "c_seul::conservation_lire"},
	{"PUT", "/api/v1/conservation", mh_h_c_seul_conservation_regler, 0, "c_seul::conservation_regler"},
	/* Positions journalières des bases (mouvement), décision du propriétaire du 16/12/2026. */
	{"GET", "/api/v1/conservation/base-positions", mh_h_c_seul_conservation_positions_lire, 0, "c_seul::conservation_positions_lire"},
	{"PUT", "/api/v1/conservation/base-positions", mh_h_c_seul_conservation_positions_regler, 0, "c_seul::conservation_positions_regler"},
	/* Durée gardée des statistiques, réglée par l'administrateur (7 à 182 jours ; remplace
	 * RETENTION_DAYS) : src/routes_conservation.c, page Vigie « Statistiques ». */
	{"GET", "/api/v1/stats/retention", mh_h_c_seul_stats_conservation_lire, 0, "c_seul::stats_conservation_lire"},
	{"PUT", "/api/v1/stats/retention", mh_h_c_seul_stats_conservation_regler, 0, "c_seul::stats_conservation_regler"},
	/* Historique des envois des notifications d'alerte (« Prévenu par » de la page Vigie « Alertes ») et
	 * sa durée gardée, 1 à 182 jours (90 par défaut) : src/routes_alertes_envois.c. */
	/* Adoption PPP d'une position de référence : fiches et état de la diffusion, minimum de
	 * solutions du serveur (src/routes_adoption.c, docs/hub-c/adoption-ppp.md). */
	{"GET", "/api/v1/ppp/bases/{mp}/adoption", mh_h_c_seul_ppp_adoption, 0, "c_seul::ppp_adoption"},
	{"GET", "/api/v1/ppp/adoption/settings", mh_h_c_seul_ppp_adoption_reglage_lire, 0, "c_seul::ppp_adoption_reglage_lire"},
	{"PUT", "/api/v1/ppp/adoption/settings", mh_h_c_seul_ppp_adoption_reglage_regler, 0, "c_seul::ppp_adoption_reglage_regler"},
	{"GET", "/api/v1/alert-deliveries", mh_h_c_seul_alertes_envois, 0, "c_seul::alertes_envois"},
	{"GET", "/api/v1/alert-deliveries/settings", mh_h_c_seul_alertes_envois_reglage_lire, 0, "c_seul::alertes_envois_reglage_lire"},
	{"PUT", "/api/v1/alert-deliveries/settings", mh_h_c_seul_alertes_envois_reglage_regler, 0, "c_seul::alertes_envois_reglage_regler"},
	/* Page Vigie « Alertes › Seuils et escalade » : seuils d'alerte réglés par l'environnement (lecture)
	 * et escalade vers une deuxième personne, éteinte d'origine (src/routes_alertes_seuils.c,
	 * docs/hub-c/alertes-escalade.md). */
	{"GET", "/api/v1/alert-thresholds", mh_h_c_seul_alertes_seuils, 0, "c_seul::alertes_seuils"},
	{"GET", "/api/v1/alert-escalation", mh_h_c_seul_alertes_escalade_lire, 0, "c_seul::alertes_escalade_lire"},
	{"PUT", "/api/v1/alert-escalation", mh_h_c_seul_alertes_escalade_regler, 0, "c_seul::alertes_escalade_regler"},
	/* Page Vigie « Alertes › À faire » : les alertes rangées en dossiers, lecture seule
	 * (src/routes_interne.c, docs/hub-c/ia-interne.md). */
	{"GET", "/api/v1/ia-interne/a-faire", mh_h_c_seul_ia_interne_a_faire, 0, "c_seul::ia_interne_a_faire"},
	/* La cause d'une panne, la même sur l'Accueil, la fiche d'une base et « À faire » (même fichier). */
	{"GET", "/api/v1/ia-interne/causes", mh_h_c_seul_ia_interne_causes, 0, "c_seul::ia_interne_causes"},
	/* Rapports de qualité journaliers des bases, éteints d'origine (src/routes_rapport_qualite.c,
	 * docs/hub-c/rapport-qualite-jour.md). */
	{"GET", "/api/v1/quality-reports", mh_h_c_seul_rapport_qualite_lire, 0, "c_seul::rapport_qualite_lire"},
	{"PUT", "/api/v1/quality-reports", mh_h_c_seul_rapport_qualite_regler, 0, "c_seul::rapport_qualite_regler"},
	{"GET", "/api/v1/quality-reports.csv", mh_h_c_seul_rapport_qualite_csv, 0, "c_seul::rapport_qualite_csv"},
	{"GET", "/api/v1/bases/{mp}/quality-reports", mh_h_c_seul_rapport_qualite_base, 0, "c_seul::rapport_qualite_base"},
	/* Météo GNSS : export SINEX-TRO des délais troposphériques des bases (src/routes_tro.c, éteint par défaut). */
	{"GET", "/api/v1/meteo/sinex-tro/settings", mh_h_c_seul_meteo_tro_reglage_lire, 0, "c_seul::meteo_tro_reglage_lire"},
	{"PUT", "/api/v1/meteo/sinex-tro/settings", mh_h_c_seul_meteo_tro_reglage_regler, 0, "c_seul::meteo_tro_reglage_regler"},
	{"GET", "/api/v1/bases/{mp}/tropo", mh_h_c_seul_bases_tropo, 0, "c_seul::bases_tropo"},
	{"GET", "/api/v1/bases/{mp}/tropo/sinex-tro", mh_h_c_seul_bases_tropo_sinex, 0, "c_seul::bases_tropo_sinex"},
	/* Météo GNSS : contrôle croisé avec une station EPN (src/routes_epn.c, éteint par défaut, sans verdict). */
	{"GET", "/api/v1/meteo/epn/settings", mh_h_c_seul_meteo_epn_reglage_lire, 0, "c_seul::meteo_epn_reglage_lire"},
	{"PUT", "/api/v1/meteo/epn/settings", mh_h_c_seul_meteo_epn_reglage_regler, 0, "c_seul::meteo_epn_reglage_regler"},
	{"GET", "/api/v1/bases/{mp}/tropo/epn", mh_h_c_seul_bases_tropo_epn, 0, "c_seul::bases_tropo_epn"},
	{"PUT", "/api/v1/bases/{mp}/tropo/epn", mh_h_c_seul_bases_tropo_epn_station, 0, "c_seul::bases_tropo_epn_station"},
	{"POST", "/api/v1/bases/{mp}/tropo/epn/check", mh_h_c_seul_bases_tropo_epn_controle, 0, "c_seul::bases_tropo_epn_controle"},
	{"GET", "/api/v1/dns/repartition/settings", mh_h_c_seul_dns_repartition_reglage_lire, 0, "c_seul::dns_repartition_reglage_lire"},
	{"PUT", "/api/v1/dns/repartition/settings", mh_h_c_seul_dns_repartition_reglage_regler, 0, "c_seul::dns_repartition_reglage_regler"},
	{"GET", "/api/v1/dns/repartition/status", mh_h_c_seul_dns_repartition_etat, 0, "c_seul::dns_repartition_etat"},
	{"POST", "/api/v1/dns/repartition/cycle", mh_h_c_seul_dns_repartition_cycle, 0, "c_seul::dns_repartition_cycle"},
	{"POST", "/api/v1/dns/repartition/groups/{id}/revert", mh_h_c_seul_dns_repartition_retour, 0, "c_seul::dns_repartition_retour"},
	{"POST", "/api/v1/dns/repartition/groups/{id}/resume", mh_h_c_seul_dns_repartition_reprise, 0, "c_seul::dns_repartition_reprise"},
	{"GET", "/api/v1/dns/repartition/journal", mh_h_c_seul_dns_repartition_journal, 0, "c_seul::dns_repartition_journal"},
	/* src/routes_vbs_actif.c : interrupteur du VBS (Vigie, Réseau › VBS ; marqueur actif.conf lu par le conteneur de vbsd). */
	{"GET", "/api/v1/vbs/settings", mh_h_c_seul_vbs_actif_lire, 0, "c_seul::vbs_actif_lire"},
	{"PUT", "/api/v1/vbs/settings", mh_h_c_seul_vbs_actif_regler, 0, "c_seul::vbs_actif_regler"},
	/* src/routes_vbs_journal.c : durée du journal de vbsd (journal.conf lu par son conteneur). */
	{"GET", "/api/v1/vbs/journal/settings", mh_h_c_seul_vbs_journal_reglage_lire, 0, "c_seul::vbs_journal_reglage_lire"},
	{"PUT", "/api/v1/vbs/journal/settings", mh_h_c_seul_vbs_journal_reglage_regler, 0, "c_seul::vbs_journal_reglage_regler"},
	{"GET", "/api/v1/demo/settings", mh_h_c_seul_demo_reglage_lire, 0, "c_seul::demo_reglage_lire"},
	{"PUT", "/api/v1/demo/settings", mh_h_c_seul_demo_reglage_regler, 0, "c_seul::demo_reglage_regler"},
	/* src/routes_grand_reseau.c : vues « grand réseau » de Vigie (tri, comptes et mailles faits par le hub). */
	{"GET", "/api/v1/rovers/browse", mh_h_c_seul_rovers_parcourir, 0, "c_seul::rovers_parcourir"},
	{"GET", "/api/v1/bases-compact", mh_h_c_seul_bases_compactes, 0, "c_seul::bases_compactes"},
	/* src/routes_demo_vbs.c : VBS fictif du mode démonstration (Réseau › VBS), sans vbsd. */
	{"GET", "/api/v1/demo/vbs", mh_h_c_seul_demo_vbs, 0, "c_seul::demo_vbs"},
	{"GET", "/api/v1/demo/vbs/decide", mh_h_c_seul_demo_vbs_decide, 0, "c_seul::demo_vbs_decide"},
	/* src/routes_demo_calculs.c : SSR, Ginan et PPP fictifs du mode démonstration (Calculs GNSS), sans Ginan. */
	{"GET", "/api/v1/demo/ssr", mh_h_c_seul_demo_ssr, 0, "c_seul::demo_ssr"},
	{"GET", "/api/v1/demo/ginan", mh_h_c_seul_demo_ginan, 0, "c_seul::demo_ginan"},
	/* src/routes_vbs_zones.c : forme et surface des tuiles de vbsd par zone (zones.txt, --zones). */
	{"GET", "/api/v1/vbs/zones/settings", mh_h_c_seul_vbs_zones_reglage_lire, 0, "c_seul::vbs_zones_reglage_lire"},
	{"PUT", "/api/v1/vbs/zones/settings", mh_h_c_seul_vbs_zones_reglage_regler, 0, "c_seul::vbs_zones_reglage_regler"},
	{"GET", "/api/v1/roles", mh_h_c_seul_roles, 0, "c_seul::roles"},
	{"POST", "/api/v1/users/{id}/remind", mh_h_c_seul_users_remind, 0, "c_seul::users_remind"},
	{"GET", "/api/v1/legal", mh_h_c_seul_legal_list, 0, "c_seul::legal_list"},
	{"PUT", "/api/v1/legal/fields", mh_h_c_seul_legal_fields, 0, "c_seul::legal_fields"},
	{"GET", "/api/v1/legal/{kind}", mh_h_c_seul_legal_get, 0, "c_seul::legal_get"},
	{"PUT", "/api/v1/legal/{kind}", mh_h_c_seul_legal_put, 0, "c_seul::legal_put"},
	{"POST", "/api/v1/legal/{kind}/publish", mh_h_c_seul_legal_publish, 0, "c_seul::legal_publish"},
	{"GET", "/api/v1/legal/{kind}/public", mh_h_c_seul_legal_public, 0, "c_seul::legal_public"},
	{"GET", "/api/v1/bascule/assistant", mh_h_c_seul_secours_lire, 0, "c_seul::secours_lire"},
	{"PUT", "/api/v1/bascule/assistant", mh_h_c_seul_secours_regler, 0, "c_seul::secours_regler"},
	/* src/routes_secours_caster.c : état du décideur de bascule du caster, en lecture seule. */
	{"GET", "/api/v1/bascule/caster", mh_h_c_seul_secours_caster, 0, "c_seul::secours_caster"},
	/* src/routes_systeme_c.c : invitations de comptes, dernière venue (sessions, arrondie au jour),
	 * coupure mesurée de la dernière mise à jour du hub (décision du propriétaire du 16/12). */
	{"GET", "/api/v1/account-invitations", mh_h_c_seul_invitations_lire, 0, "c_seul::invitations_lire"},
	{"POST", "/api/v1/account-invitations", mh_h_c_seul_invitations_creer, 0, "c_seul::invitations_creer"},
	{"POST", "/api/v1/account-invitations/accept", mh_h_c_seul_invitations_accepter, 0, "c_seul::invitations_accepter"},
	{"POST", "/api/v1/account-invitations/{id}/revoke", mh_h_c_seul_invitations_revoquer, 0, "c_seul::invitations_revoquer"},
	{"GET", "/api/v1/users/last-seen", mh_h_c_seul_users_last_seen, 0, "c_seul::users_last_seen"},
	{"GET", "/api/v1/host/technical-report", mh_h_c_seul_rapport_technique, 0, "c_seul::rapport_technique"},
	{"GET", "/api/v1/host/outage", mh_h_c_seul_host_outage, 0, "c_seul::host_outage"},
	{"GET", "/api/v1/host/backups", mh_h_c_seul_sauvegarde_etat, 0, "c_seul::sauvegarde_etat"},
	{"POST", "/api/v1/host/backups", mh_h_c_seul_sauvegarde_demande, 0, "c_seul::sauvegarde_demande"},
	{"GET", "/api/v1/host/backups/{id}", mh_h_c_seul_sauvegarde_fichier, MH_LIMIT_SAUVEGARDE, "c_seul::sauvegarde_fichier"},
	{"POST", "/api/v1/host/backups/{id}", mh_h_c_seul_sauvegarde_depot, MH_LIMIT_SAUVEGARDE, "c_seul::sauvegarde_depot"},
	{"GET", "/api/v1/host/scheduled", mh_h_c_seul_planif_lire, 0, "c_seul::planif_lire"},
	{"PUT", "/api/v1/host/scheduled", mh_h_c_seul_planif_regler, 0, "c_seul::planif_regler"},
	{"POST", "/api/v1/host/scheduled", mh_h_c_seul_planif_ajouter, 0, "c_seul::planif_ajouter"},
	{"DELETE", "/api/v1/host/scheduled/{id}", mh_h_c_seul_planif_retirer, 0, "c_seul::planif_retirer"},
	/* src/routes_versions.c : versions publiées du hub (bandeau de Vigie, Système › Mises à jour). */
	{"GET", "/api/v1/host/release", mh_h_c_seul_versions_lire, 0, "c_seul::versions_lire"},
	{"PUT", "/api/v1/host/release", mh_h_c_seul_versions_regler, 0, "c_seul::versions_regler"},
	{"POST", "/api/v1/host/release/search", mh_h_c_seul_versions_chercher, 0, "c_seul::versions_chercher"},
	{"GET", "/api/v1/host/update-progress", mh_h_c_seul_maj_suivi, 0, "c_seul::maj_suivi"},
	{"GET", "/api/v1/caster/settings", mh_h_c_seul_caster_settings, 0, "c_seul::caster_settings"},
	{"PUT", "/api/v1/caster/settings", mh_h_c_seul_caster_settings_regler, 0, "c_seul::caster_settings_regler"},
	{"POST", "/api/v1/caster/hot-reload", mh_h_c_seul_caster_hot_reload, 0, "c_seul::caster_hot_reload"},
	/* Données des bases pour les pages Vigie (src/routes_bases_live.c…). */
	{"GET", "/api/v1/bases-live", mh_h_c_seul_bases_live, 0, "c_seul::bases_live"},
	{"GET", "/api/v1/bases-settings", mh_h_c_seul_bases_reglages_lire, 0, "c_seul::bases_reglages_lire"},
	{"PUT", "/api/v1/bases-settings", mh_h_c_seul_bases_reglages_regler, 0, "c_seul::bases_reglages_regler"},
	{"GET", "/api/v1/bases/{mp}/events", mh_h_c_seul_bases_events, 0, "c_seul::bases_events"},
	{"GET", "/api/v1/bases-extras", mh_h_c_seul_bases_extras, 0, "c_seul::bases_extras"},
	/* Mouvement des bases (src/routes_bases_mouvement.c, protocole docs/hub-c/mouvement-bases-protocole.md). */
	{"GET", "/api/v1/bases-motion", mh_h_c_seul_bases_motion, 0, "c_seul::bases_motion"},
	{"GET", "/api/v1/osnma", mh_h_c_seul_osnma, 0, "c_seul::osnma"},
	{"PUT", "/api/v1/bases/{mp}/situation", mh_h_c_seul_bases_situation, 0, "c_seul::bases_situation"},
	{"POST", "/api/v1/bases/{mp}/notify-owner", mh_h_c_seul_bases_notify_owner, 0, "c_seul::bases_notify_owner"},
	{"GET", "/api/v1/bases/{mp}/receivers", mh_h_c_seul_bases_receivers, 0, "c_seul::bases_receivers"},
	/* « Proposer au propriétaire » une mise à jour de la Station (src/routes_bases_offres.c, décision D7). */
	{"GET", "/api/v1/bases/{mp}/update-offers", mh_h_c_seul_bases_offres_lire, 0, "c_seul::bases_offres_lire"},
	{"POST", "/api/v1/bases/{mp}/update-offers", mh_h_c_seul_bases_offres_proposer, 0, "c_seul::bases_offres_proposer"},
	{"GET", "/api/v1/update-offers", mh_h_c_seul_offres_lire, 0, "c_seul::offres_lire"},
	{"GET", "/api/v1/update-offers/summary", mh_h_c_seul_offres_bilan, 0, "c_seul::offres_bilan"},
	{"POST", "/api/v1/update-offers/{id}/accept", mh_h_c_seul_offres_accepter, 0, "c_seul::offres_accepter"},
	{"POST", "/api/v1/update-offers/{id}/refuse", mh_h_c_seul_offres_refuser, 0, "c_seul::offres_refuser"},
	{"POST", "/api/v1/update-offers/{id}/cancel", mh_h_c_seul_offres_retirer, 0, "c_seul::offres_retirer"},
	{"GET", "/api/v1/rovers/motion", mh_h_c_seul_rovers_mouvement, 0, "c_seul::rovers_mouvement"},
	{"GET", "/api/v1/rovers/motion/settings", mh_h_c_seul_rovers_mouvement_reglage_lire, 0, "c_seul::rovers_mouvement_reglage_lire"},
	{"PUT", "/api/v1/rovers/motion/settings", mh_h_c_seul_rovers_mouvement_reglage_regler, 0, "c_seul::rovers_mouvement_reglage_regler"},
	{"GET", "/api/v1/rovers/kinds/rules", mh_h_c_seul_rovers_types_regles_lire, 0, "c_seul::rovers_types_regles_lire"},
	{"PUT", "/api/v1/rovers/kinds/rules", mh_h_c_seul_rovers_types_regles_regler, 0, "c_seul::rovers_types_regles_regler"},
	{"GET", "/api/v1/rovers/export.csv", mh_h_c_seul_rovers_export_csv, 0, "c_seul::rovers_export_csv"},
	{"GET", "/api/v1/rovers/agl/settings", mh_h_c_seul_rovers_agl_reglage_lire, 0, "c_seul::rovers_agl_reglage_lire"},
	{"PUT", "/api/v1/rovers/agl/settings", mh_h_c_seul_rovers_agl_reglage_regler, 0, "c_seul::rovers_agl_reglage_regler"},
	{"GET", "/api/v1/altimetry/settings", mh_h_c_seul_altimetrie_lire, 0, "c_seul::altimetrie_lire"},
	{"PUT", "/api/v1/altimetry/settings", mh_h_c_seul_altimetrie_regler, 0, "c_seul::altimetrie_regler"},
	{"GET", "/api/v1/rover-messages/settings", mh_h_c_seul_rover_messages_reglage_lire, 0, "c_seul::rover_messages_reglage_lire"},
	{"PUT", "/api/v1/rover-messages/settings", mh_h_c_seul_rover_messages_reglage_regler, 0, "c_seul::rover_messages_reglage_regler"},
	{"GET", "/api/v1/rover-messages/history", mh_h_c_seul_rover_messages_historique, 0, "c_seul::rover_messages_historique"},
	{"DELETE", "/api/v1/rover-messages/{id}", mh_h_c_seul_rover_messages_retirer, 0, "c_seul::rover_messages_retirer"},
	{"GET", "/api/v1/stats/corrections-age/settings", mh_h_c_seul_age_corrections_reglage_lire, 0, "c_seul::age_corrections_reglage_lire"},
	{"PUT", "/api/v1/stats/corrections-age/settings", mh_h_c_seul_age_corrections_reglage_regler, 0, "c_seul::age_corrections_reglage_regler"},
	/* Données des pages Vigie : collectes et disponibilité des bases (src/donnees_collectes.c, donnees_dispo.c). */
	{"GET", "/api/v1/collectes", mh_h_c_seul_collectes_lire, 0, "c_seul::collectes_lire"},
	{"PUT", "/api/v1/collectes/{name}", mh_h_c_seul_collectes_regler, 0, "c_seul::collectes_regler"},
	{"GET", "/api/v1/stats/availability", mh_h_c_seul_stats_availability, 0, "c_seul::stats_availability"},
	/* Rovers distincts et heures servies (pages Vigie) : donnees_distincts.c. */
	{"GET", "/api/v1/stats/rovers/distinct", mh_h_c_seul_stats_rovers_distinct, 0, "c_seul::stats_rovers_distinct"},
	/* Messages RTCM par type (pages Vigie) : donnees_rtcm.c. */
	{"GET", "/api/v1/stats/rtcm/counts", mh_h_c_seul_stats_rtcm_counts, 0, "c_seul::stats_rtcm_counts"},
	/* Historique des écarts des sources SSR (page SSR) : donnees_ssr.c. */
	{"GET", "/api/v1/ssr/history", mh_h_c_seul_ssr_history, 0, "c_seul::ssr_history"},
	/* Âges des corrections SSR par constellation et par source, éteint par défaut (src/routes_ssr_obs.c,
	 * docs/hub-c/ssr-observe.md). */
	{"GET", "/api/v1/positions", mh_h_c_seul_positions, 0, "c_seul::positions"},
	{"GET", "/api/v1/ssr/ages", mh_h_c_seul_ssr_ages, 0, "c_seul::ssr_ages"},
	{"GET", "/api/v1/ssr/ages/settings", mh_h_c_seul_ssr_ages_reglage_lire, 0, "c_seul::ssr_ages_reglage_lire"},
	{"PUT", "/api/v1/ssr/ages/settings", mh_h_c_seul_ssr_ages_reglage_regler, 0, "c_seul::ssr_ages_reglage_regler"},
	/* Surveillance des bases : réglage « ne peut pas juger », éteint par défaut
	 * (src/routes_watch_incertain.c, watch.h, docs/hub-c/surveillance-incertaine.md). */
	{"GET", "/api/v1/watch/uncertainty", mh_h_c_seul_watch_incertain_lire, 0, "c_seul::watch_incertain_lire"},
	{"PUT", "/api/v1/watch/uncertainty", mh_h_c_seul_watch_incertain_regler, 0, "c_seul::watch_incertain_regler"},
	/* Ginan demandé et observé (lecture de son flux sur le caster du hub, éteinte par défaut ;
	 * routes_ssr_obs.c, ginan_observe.h). */
	{"GET", "/api/v1/ssr/ginan/observation", mh_h_c_seul_ginan_observation, 0, "c_seul::ginan_observation"},
	{"GET", "/api/v1/ssr/ginan/observation/settings", mh_h_c_seul_ginan_observation_reglage_lire, 0, "c_seul::ginan_observation_reglage_lire"},
	{"PUT", "/api/v1/ssr/ginan/observation/settings", mh_h_c_seul_ginan_observation_reglage_regler, 0, "c_seul::ginan_observation_reglage_regler"},
	/* Météo GNSS : surveillance de l'ionosphère, ROTI des bases et indice Kp (src/routes_iono.c, éteint par défaut). */
	{"GET", "/api/v1/meteo/iono/settings", mh_h_c_seul_meteo_iono_reglage_lire, 0, "c_seul::meteo_iono_reglage_lire"},
	{"PUT", "/api/v1/meteo/iono/settings", mh_h_c_seul_meteo_iono_reglage_regler, 0, "c_seul::meteo_iono_reglage_regler"},
	{"GET", "/api/v1/bases/{mp}/iono", mh_h_c_seul_bases_iono, 0, "c_seul::bases_iono"},
	{"GET", "/api/v1/meteo/iono/bases", mh_h_c_seul_meteo_iono_bases, 0, "c_seul::meteo_iono_bases"},
	{"GET", "/api/v1/meteo/kp", mh_h_c_seul_meteo_kp, 0, "c_seul::meteo_kp"},
	/* Météo GNSS : sources météo publiques, socle et modules (src/routes_meteo_sources.c, tout éteint par défaut). */
	{"GET", "/api/v1/meteo/sources/settings", mh_h_c_seul_meteo_sources_reglage_lire, 0, "c_seul::meteo_sources_reglage_lire"},
	{"PUT", "/api/v1/meteo/sources/settings", mh_h_c_seul_meteo_sources_reglage_regler, 0, "c_seul::meteo_sources_reglage_regler"},
	{"GET", "/api/v1/meteo/sources/status", mh_h_c_seul_meteo_sources_etat, 0, "c_seul::meteo_sources_etat"},
	{"POST", "/api/v1/meteo/sources/{id}/essai", mh_h_c_seul_meteo_sources_essai, 0, "c_seul::meteo_sources_essai"},
	{"GET", "/api/v1/bases/{mp}/meteo", mh_h_c_seul_bases_meteo, 0, "c_seul::bases_meteo"},
	{"PUT", "/api/v1/bases/{mp}/meteo/accord", mh_h_c_seul_bases_meteo_accord, 0, "c_seul::bases_meteo_accord"},
	{"GET", "/api/v1/bases/{mp}/meteo/accord", mh_h_c_seul_bases_meteo_accord_lire, 0, "c_seul::bases_meteo_accord_lire"},
	{"GET", "/api/v1/meteo/accord/mes-bases", mh_h_c_seul_meteo_accord_mes_bases, 0, "c_seul::meteo_accord_mes_bases"},
	/* « Bases couvertes » : vue d'ensemble sans aucun appel sortant, et rappel aux propriétaires (src/routes_meteo_bases.c). */
	{"GET", "/api/v1/meteo/bases", mh_h_c_seul_meteo_bases, 0, "c_seul::meteo_bases"},
	{"POST", "/api/v1/meteo/accord/rappel", mh_h_c_seul_meteo_accord_rappel, 0, "c_seul::meteo_accord_rappel"},
	/* Page d'état publique des points de montage, éteinte par défaut (src/routes_etat_public.c). */
	{"GET", "/points-de-montage", mh_h_c_seul_etat_page, 0, "c_seul::etat_page"},
	{"GET", "/api/v1/public-status/settings", mh_h_c_seul_etat_reglage_lire, 0, "c_seul::etat_reglage_lire"},
	{"PUT", "/api/v1/public-status/settings", mh_h_c_seul_etat_reglage_regler, 0, "c_seul::etat_reglage_regler"},
	{"GET", "/api/v1/public-status/consent", mh_h_c_seul_etat_accord_lire, 0, "c_seul::etat_accord_lire"},
	{"PUT", "/api/v1/public-status/consent", mh_h_c_seul_etat_accord_regler, 0, "c_seul::etat_accord_regler"},
	/* Inscription sans compte d'une base : fermée d'origine (src/routes_register.c). */
	{"GET", "/api/v1/register/settings", mh_h_c_seul_inscription_reglage_lire, 0, "c_seul::inscription_reglage_lire"},
	{"PUT", "/api/v1/register/settings", mh_h_c_seul_inscription_reglage_regler, 0, "c_seul::inscription_reglage_regler"},
	/* src/routes_rovers_comptes.c : comptes des rovers gérés par le hub (rover.auth du caster). */
	/* Pages publiques Vigie, éteintes par défaut (src/routes_publiques.c), manuel /manuel (src/routes_help.c),
	 * application web des rovers (src/routes_rover_vigie.c), réglages des pages publiques. */
	{"GET", "/etat", mh_h_c_seul_publiques, 0, "c_seul::publiques"},
	{"GET", "/couverture", mh_h_c_seul_publiques, 0, "c_seul::publiques"},
	{"GET", "/couverture.geojson", mh_h_c_seul_publiques, 0, "c_seul::publiques"},
	{"GET", "/recepteurs", mh_h_c_seul_publiques, 0, "c_seul::publiques"},
	{"GET", "/bilan", mh_h_c_seul_publiques, 0, "c_seul::publiques"},
	{"GET", "/manuel", mh_h_c_seul_manuel, 0, "c_seul::manuel"},
	{"GET", "/manuel/incidents/{fiche}", mh_h_c_seul_fiche_incident, 0, "c_seul::fiche_incident"},
	/* Code source de la version servie, lié au bas des pages (src/routes_static.c). */
	{"GET", "/source", mh_h_c_seul_code_source, 0, "c_seul::code_source"},
	{"GET", "/rover-vigie.webmanifest", mh_h_c_seul_rover_manifeste, 0, "c_seul::rover_manifeste"},
	{"GET", "/rover-vigie-icone.svg", mh_h_c_seul_rover_icone, 0, "c_seul::rover_icone"},
	{"GET", "/rover-vigie-sw.js", mh_h_c_seul_rover_sw, 0, "c_seul::rover_sw"},
	{"GET", "/api/v1/public-pages/settings", mh_h_c_seul_publiques_reglages_lire, 0, "c_seul::publiques_reglages_lire"},
	{"PUT", "/api/v1/public-pages/settings", mh_h_c_seul_publiques_reglages_regler, 0, "c_seul::publiques_reglages_regler"},
	{"GET", "/api/v1/public-pages/operator", mh_h_c_seul_publiques_exploitant_lire, 0, "c_seul::publiques_exploitant_lire"},
	{"PUT", "/api/v1/public-pages/operator", mh_h_c_seul_publiques_exploitant_regler, 0, "c_seul::publiques_exploitant_regler"},
	{"GET", "/api/v1/public-pages/receivers", mh_h_c_seul_publiques_recepteurs_lire, 0, "c_seul::publiques_recepteurs_lire"},
	{"PUT", "/api/v1/public-pages/receivers", mh_h_c_seul_publiques_recepteurs_regler, 0, "c_seul::publiques_recepteurs_regler"},
	{"GET", "/api/v1/public-pages/reports", mh_h_c_seul_publiques_bilans_lire, 0, "c_seul::publiques_bilans_lire"},
	{"POST", "/api/v1/public-pages/reports/{year}/draft", mh_h_c_seul_publiques_bilan_brouillon, 0, "c_seul::publiques_bilan_brouillon"},
	{"PUT", "/api/v1/public-pages/reports/{year}", mh_h_c_seul_publiques_bilan_publier, 0, "c_seul::publiques_bilan_publier"},
	{"DELETE", "/api/v1/public-pages/reports/{year}", mh_h_c_seul_publiques_bilan_retirer, 0, "c_seul::publiques_bilan_retirer"},
	{"GET", "/api/v1/rover-accounts", mh_h_c_seul_rover_accounts_list, 0, "c_seul::rover_accounts_list"},
	{"POST", "/api/v1/rover-accounts", mh_h_c_seul_rover_accounts_create, 0, "c_seul::rover_accounts_create"},
	{"GET", "/api/v1/rover-accounts/{id}", mh_h_c_seul_rover_accounts_get, 0, "c_seul::rover_accounts_get"},
	{"PATCH", "/api/v1/rover-accounts/{id}", mh_h_c_seul_rover_accounts_update, 0, "c_seul::rover_accounts_update"},
	{"DELETE", "/api/v1/rover-accounts/{id}", mh_h_c_seul_rover_accounts_delete, 0, "c_seul::rover_accounts_delete"},
	{"GET", "/api/v1/near", mh_h_c_seul_near_get, 0, "c_seul::near_get"},
	{"PUT", "/api/v1/near", mh_h_c_seul_near_put, 0, "c_seul::near_put"},
	{"POST", "/api/v1/near/settings/preview", mh_h_c_seul_near_settings_preview, 0, "c_seul::near_settings_preview"},
	{"POST", "/api/v1/near/preview", mh_h_c_seul_near_preview, 0, "c_seul::near_preview"},
	{"GET", "/api/v1/near/state", mh_h_c_seul_near_state, 0, "c_seul::near_state"},
	{"PUT", "/api/v1/rover-access", mh_h_c_seul_rover_access_put, 0, "c_seul::rover_access_put"},
	{"GET", "/api/v1/rover-accounts/{id}/connections", mh_h_c_seul_rover_accounts_connections, 0, "c_seul::rover_accounts_connections"},
	{"GET", "/api/v1/rover-access/journal", mh_h_c_seul_rover_journal_get, 0, "c_seul::rover_journal_get"},
	{"PUT", "/api/v1/rover-access/journal", mh_h_c_seul_rover_journal_put, 0, "c_seul::rover_journal_put"},
	{"GET", "/api/v1/rover-access/usage.csv", mh_h_c_seul_rover_usage_csv, 0, "c_seul::rover_usage_csv"},
	{"GET", "/api/v1/rover-access/usage-daily", mh_h_c_seul_rover_usage_daily_get, 0, "c_seul::rover_usage_daily_get"},
	{"PUT", "/api/v1/rover-access/usage-daily", mh_h_c_seul_rover_usage_daily_put, 0, "c_seul::rover_usage_daily_put"},
	{"GET", "/api/v1/rover-access/self-service", mh_h_c_seul_rover_self_service_get, 0, "c_seul::rover_self_service_get"},
	{"PUT", "/api/v1/rover-access/self-service", mh_h_c_seul_rover_self_service_put, 0, "c_seul::rover_self_service_put"},
	/* Espace libre-service du rover (U1) : routes publiques, identifiants NTRIP dans le corps. */
	{"POST", "/api/v1/rover-self/account", mh_h_c_seul_rover_self_account, 0, "c_seul::rover_self_account"},
	{"GET", "/api/v1/rover-access/requests", mh_h_c_seul_rover_requests_list, 0, "c_seul::rover_requests_list"},
	{"PUT", "/api/v1/rover-access/requests", mh_h_c_seul_rover_requests_set, 0, "c_seul::rover_requests_set"},
	{"POST", "/api/v1/rover-access/requests/reject", mh_h_c_seul_rover_requests_reject, 0, "c_seul::rover_requests_reject"},
	{"POST", "/api/v1/rover-self/request", mh_h_c_seul_rover_requests_submit, 0, "c_seul::rover_requests_submit"},
	{"POST", "/api/v1/rover-self/password", mh_h_c_seul_rover_self_password, 0, "c_seul::rover_self_password"},
	/* Nom du hub affiché en tête des pages Vigie (src/routes_nom_hub.c, réglage « hub:name »). */
	{"GET", "/api/v1/branding/name", mh_h_c_seul_nom_hub_lire, 0, "c_seul::nom_hub_lire"},
	{"PUT", "/api/v1/branding/name", mh_h_c_seul_nom_hub_regler, 0, "c_seul::nom_hub_regler"},
	/* Données des pages Rovers de Vigie (src/routes_rover_donnees.c, décision du 16/12/2026) :
	 * propriétaire des appareils, description des applications de flotte. */
	{"GET", "/api/v1/rover/devices/details", mh_h_c_seul_rover_devices_details, 0, "c_seul::rover_devices_details"},
	{"GET", "/api/v1/rover-apps/details", mh_h_c_seul_rover_apps_details, 0, "c_seul::rover_apps_details"},
	{"PUT", "/api/v1/rover-apps/{id}/description", mh_h_c_seul_rover_apps_description, 0, "c_seul::rover_apps_description"},
	/* Bannissements en cours du caster : vus et levés (src/routes_rovers.c), jamais enregistrés. */
	{"GET", "/api/v1/moderation/bans", mh_h_c_seul_moderation_bannissements, 0, "c_seul::moderation_bannissements"},
	{"POST", "/api/v1/moderation/bans/{id}/lift", mh_h_c_seul_moderation_bannissement_lever, 0, "c_seul::moderation_bannissement_lever"},
	/* Interrupteurs des contrôles automatiques des rovers (src/routes_rover_donnees.c, table
	 * rover_controls, migration 0159 ; décision D7 du 16/12/2026) : tous allumés par défaut. */
	{"GET", "/api/v1/moderation/controls", mh_h_c_seul_moderation_controles, 0, "c_seul::moderation_controles"},
	{"PUT", "/api/v1/moderation/controls/{code}", mh_h_c_seul_moderation_controle_regler, 0, "c_seul::moderation_controle_regler"},
	/* Règles automatiques des bases (src/routes_bases_regles.c, tables base_rules et base_rule_actions,
	 * migration 0164 ; décision D7 du 16/12/2026) : toutes allumées par défaut. */
	{"GET", "/api/v1/moderation/base-rules/history", mh_h_c_seul_moderation_historique, 0, "c_seul::moderation_historique"},
	{"PUT", "/api/v1/moderation/moved-action", mh_h_c_seul_moderation_deplacement, 0, "c_seul::moderation_deplacement"},
	{"POST", "/api/v1/moderation/bases/{mp}/motion-seen", mh_h_c_seul_moderation_mouvement_vu, 0, "c_seul::moderation_mouvement_vu"},
	{"GET", "/api/v1/moderation/base-rules", mh_h_c_seul_moderation_regles_bases, 0, "c_seul::moderation_regles_bases"},
	{"PUT", "/api/v1/moderation/base-rules/{code}", mh_h_c_seul_moderation_regle_base_regler, 0, "c_seul::moderation_regle_base_regler"},
	/* Demande de nouvelle moyenne par la Station (src/routes_demande_moyenne.c, table base_survey_requests,
	 * migration 0162 ; décision du propriétaire du 17/12/2026) : la Station demande, l'opérateur accepte ou refuse. */
	{"POST", "/api/v1/station/survey-request", mh_h_c_seul_station_demande_moyenne, 0, "c_seul::station_demande_moyenne"},
	{"GET", "/api/v1/station/survey-request", mh_h_c_seul_station_demande_moyenne_lire, 0, "c_seul::station_demande_moyenne_lire"},
	{"GET", "/api/v1/bases/{mp}/survey-requests", mh_h_c_seul_bases_demandes_moyenne, 0, "c_seul::bases_demandes_moyenne"},
	{"POST", "/api/v1/survey-requests/{id}/accept", mh_h_c_seul_demandes_moyenne_accepter, 0, "c_seul::demandes_moyenne_accepter"},
	{"POST", "/api/v1/survey-requests/{id}/refuse", mh_h_c_seul_demandes_moyenne_refuser, 0, "c_seul::demandes_moyenne_refuser"},
	/* Fond de carte OpenFreeMap des cartes de Vigie (src/routes_fond_carte.c, réglage « vigie:fond_carte »,
	 * éteint par défaut) : le hub sert le style, les tuiles et les polices depuis son cache. */
	{"GET", "/api/v1/fond-carte/settings", mh_h_c_seul_fond_carte_reglage_lire, 0, "c_seul::fond_carte_reglage_lire"},
	{"PUT", "/api/v1/fond-carte/settings", mh_h_c_seul_fond_carte_reglage_regler, 0, "c_seul::fond_carte_reglage_regler"},
	{"GET", "/carte-fond/{*name}", mh_h_c_seul_fond_carte, 0, "c_seul::fond_carte"},
	{"GET", "/vendor/maplibre/{*name}", mh_h_c_seul_vendor_maplibre, 0, "c_seul::vendor_maplibre"},
	/* Contrat des moteurs et publications locales de VBS+. */
	{"GET", "/api/v1/corrections", mh_h_c_seul_corrections, 0, "c_seul::corrections"},
	{"GET", "/api/v1/engines", mh_h_c_seul_engines, 0, "c_seul::engines"},
	{"PUT", "/api/v1/engines/recommendations", mh_h_c_seul_engine_recommend, 0, "c_seul::engine_recommend"},
	{"GET", "/api/v1/engines/mountpoints", mh_h_c_seul_engine_mounts, 0, "c_seul::engine_mounts"},
	{"GET", "/api/v1/vbs-plus/status", mh_h_c_seul_vbs_plus_status, 0, "c_seul::vbs_plus_status"},
	{"GET", "/api/v1/vbs-plus/settings", mh_h_c_seul_vbs_plus_settings, 0, "c_seul::vbs_plus_settings"},
	{"PUT", "/api/v1/vbs-plus/settings", mh_h_c_seul_vbs_plus_update, 0, "c_seul::vbs_plus_update"},
	/* Bases proxy absentes de la table des sources (src/routes_bases_absentes.c, table
	 * base_sourcetable_presence, migration 0183 ; réglage « bases:table_sources », entrées relayées
	 * non enregistrées et absence après 7 jours par défaut). */
	{"GET", "/api/v1/bases-absentes", mh_h_c_seul_bases_absentes, 0, "c_seul::bases_absentes"},
	{"PUT", "/api/v1/bases-absentes/settings", mh_h_c_seul_bases_absentes_regler, 0, "c_seul::bases_absentes_regler"},
	/* src/routes_archive.c : enregistrement des mesures des bases, éteint par défaut. */
	{"GET", "/api/v1/bases-recording", mh_h_c_seul_archive_lire, 0, "c_seul::archive_lire"},
	{"PUT", "/api/v1/bases-recording", mh_h_c_seul_archive_regler, 0, "c_seul::archive_regler"},
	{"POST", "/api/v1/bases-recording/erase", mh_h_c_seul_archive_effacer, 0, "c_seul::archive_effacer"},
	{"GET", "/api/v1/bases/{mp}/recording", mh_h_c_seul_archive_base_lire, 0, "c_seul::archive_base_lire"},
	{"PUT", "/api/v1/bases/{mp}/recording", mh_h_c_seul_archive_base_regler, 0, "c_seul::archive_base_regler"},
	/* src/routes_traces_rovers.c : traces des rovers (gga_points), aucune gardée par défaut. */
	{"GET", "/api/v1/rovers/tracks/settings", mh_h_c_seul_traces_rovers_lire, 0, "c_seul::traces_rovers_lire"},
	{"PUT", "/api/v1/rovers/tracks/settings", mh_h_c_seul_traces_rovers_regler, 0, "c_seul::traces_rovers_regler"},
	/* Aperçu de ce qui partirait chez le fournisseur d'IA, sans rien envoyer (src/routes_agent.c,
	 * src/ai_contexte.c ; docs/hub-c/assistant-ia.md). */
	{"POST", "/api/v1/ai/apercu", mh_h_c_seul_ai_apercu, 0, "c_seul::ai_apercu"},
	/* Page « Assistant IA » : fournisseur, clé, interrupteur, limites (src/routes_ai.c). */
	{"GET", "/api/v1/ai/reglages", mh_h_c_seul_ai_reglages, 0, "c_seul::ai_reglages"},
	{"PUT", "/api/v1/ai/reglages", mh_h_c_seul_ai_regler, 0, "c_seul::ai_regler"},
	{"PATCH", "/api/v1/ai/reglages", mh_h_c_seul_ai_modifier, 0, "c_seul::ai_modifier"},
	{"POST", "/api/v1/ai/reglages/essai", mh_h_c_seul_ai_essai, 0, "c_seul::ai_essai"},
	{"DELETE", "/api/v1/ai/reglages/cle", mh_h_c_seul_ai_retirer_cle, 0, "c_seul::ai_retirer_cle"},
	/* durée gardée du texte des demandes à l'assistant (conservation.h) */
	{"GET", "/api/v1/ai/requests/settings", mh_h_c_seul_ai_duree_lire, 0, "c_seul::ai_duree_lire"},
	{"PUT", "/api/v1/ai/requests/settings", mh_h_c_seul_ai_duree_regler, 0, "c_seul::ai_duree_regler"},
	{nullptr, nullptr, nullptr, 0, nullptr},
};
