-- Queue new decisions for the existing guild creation webhook.
ALTER TABLE guild_creation_requests
    ADD COLUMN IF NOT EXISTS discord_review_notice_pending TINYINT UNSIGNED NOT NULL DEFAULT 0,
    ADD COLUMN IF NOT EXISTS discord_pending_count INT UNSIGNED DEFAULT NULL,
    ADD COLUMN IF NOT EXISTS discord_notice_queued_at DATETIME(6) DEFAULT NULL;

CREATE INDEX IF NOT EXISTS guild_creation_discord_review_pending
    ON guild_creation_requests (discord_review_notice_pending, discord_notice_queued_at, id);
