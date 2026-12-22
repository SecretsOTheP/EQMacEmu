-- Apply after the guild creation review and Discord webhook migrations.
ALTER TABLE guild_creation_requests
    ADD COLUMN IF NOT EXISTS pending_guild_id INT UNSIGNED
        GENERATED ALWAYS AS (CASE WHEN status = 'pending' THEN guild_id ELSE NULL END) VIRTUAL,
    ADD COLUMN IF NOT EXISTS review_notice_pending TINYINT UNSIGNED NOT NULL DEFAULT 0;

CREATE UNIQUE INDEX IF NOT EXISTS guild_creation_reserved_id
    ON guild_creation_requests (pending_guild_id);

CREATE INDEX IF NOT EXISTS guild_creation_review_notice
    ON guild_creation_requests (character_id, review_notice_pending);

-- Preserve the old endorsement command and its existing permissions under its new name.
SET @split_guild_approval_command = NOT EXISTS (
    SELECT 1 FROM command_settings WHERE command = 'guildendorse'
);
INSERT IGNORE INTO command_settings (command, access, aliases)
SELECT 'guildendorse', access, aliases FROM command_settings WHERE command = 'guildapprove' AND @split_guild_approval_command;

UPDATE command_settings
SET access = 100, aliases = ''
WHERE command = 'guildapprove' AND @split_guild_approval_command;
