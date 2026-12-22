ALTER TABLE discord_webhooks
    ADD COLUMN IF NOT EXISTS webhook_type VARCHAR(40) DEFAULT NULL;

CREATE UNIQUE INDEX IF NOT EXISTS discord_webhooks_type
    ON discord_webhooks (webhook_type);

-- Staff configure this row with the Discord webhook URL for guild request notifications.
INSERT INTO discord_webhooks (webhook_name, webhook_type, webhook_url, created_at)
VALUES ('Guild Creation Requests', 'guild_creation_request', '', NOW())
ON DUPLICATE KEY UPDATE webhook_type = VALUES(webhook_type);

-- Leave historical requests out of the webhook queue. New requests opt in by default.
ALTER TABLE guild_creation_requests
    ADD COLUMN IF NOT EXISTS discord_notice_pending TINYINT UNSIGNED NOT NULL DEFAULT 0;

ALTER TABLE guild_creation_requests
    ALTER COLUMN discord_notice_pending SET DEFAULT 1;

CREATE INDEX IF NOT EXISTS guild_creation_discord_pending
    ON guild_creation_requests (discord_notice_pending, id);
