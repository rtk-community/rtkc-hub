-- Document 3 : dernière réception de chaque type de message (ms Unix), photographiée avec la
-- fenêtre QC pour que deux lectures de la même fenêtre restent identiques.
ALTER TABLE stream_qc ADD COLUMN last_by_type JSONB;
