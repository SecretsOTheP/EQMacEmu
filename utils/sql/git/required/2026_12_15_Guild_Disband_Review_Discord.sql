-- Queue new disband requests for the existing guild request webhook.
ALTER TABLE guild_disband_requests
    ADD COLUMN IF NOT EXISTS discord_notice_pending TINYINT UNSIGNED NOT NULL DEFAULT 0;

CREATE INDEX IF NOT EXISTS guild_disband_discord_pending
    ON guild_disband_requests (discord_notice_pending, status, id);
