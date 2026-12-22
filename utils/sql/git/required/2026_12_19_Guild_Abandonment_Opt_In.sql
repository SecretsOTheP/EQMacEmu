-- Apply after existing guild abandonment migrations. The timer is disabled for all default guilds.
ALTER TABLE guilds ADD COLUMN IF NOT EXISTS abandonment_started_at INT UNSIGNED NOT NULL DEFAULT 0;
DELETE n FROM guild_abandonment_notices n LEFT JOIN guilds g ON g.id = n.guild_id
WHERE g.id IS NULL OR g.abandonment_started_at = 0;
