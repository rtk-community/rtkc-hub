-- Bilan de la résolution des ambiguïtés de la dernière solution PPP et RTK : fixée ou non,
-- raison d'un refus (« ratio 1,8 < 3,0 », « flottant incohérent… »), taux de réussite,
-- satellites écartés. JSON du type gnss_engine::ar::ArSummary.
ALTER TABLE base_ppp_state ADD COLUMN IF NOT EXISTS ar JSONB;
ALTER TABLE base_rtk_state ADD COLUMN IF NOT EXISTS ar JSONB;
