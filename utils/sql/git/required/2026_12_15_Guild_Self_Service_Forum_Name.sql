-- Preserve the linked Quarm forum username used for a guild action.
ALTER TABLE guild_self_service
    ADD COLUMN IF NOT EXISTS forum_name VARCHAR(32)
    CHARACTER SET latin1 COLLATE latin1_swedish_ci NOT NULL DEFAULT '' AFTER forum_id;
