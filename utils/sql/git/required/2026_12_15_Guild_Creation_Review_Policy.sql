-- Preserve repeat-IP context for the specific request shown to GMs.
ALTER TABLE guild_creation_requests
    ADD COLUMN IF NOT EXISTS repeated_ip TINYINT UNSIGNED NOT NULL DEFAULT 0;

CREATE INDEX IF NOT EXISTS guild_creation_reviewed_at
    ON guild_creation_requests (status, reviewed_at);
