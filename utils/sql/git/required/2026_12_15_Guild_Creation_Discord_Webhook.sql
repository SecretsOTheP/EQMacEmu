ALTER TABLE discord_webhooks
    ADD COLUMN IF NOT EXISTS webhook_type VARCHAR(40) DEFAULT NULL;

CREATE UNIQUE INDEX IF NOT EXISTS discord_webhooks_type
    ON discord_webhooks (webhook_type);

-- Configure this row with a webhook URL created for the guild approvals channel:
-- https://discord.com/channels/1133452007412334643/1176748642296672256
-- Local test channel: https://discord.com/channels/1579171195893448767/1579171197722042380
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
