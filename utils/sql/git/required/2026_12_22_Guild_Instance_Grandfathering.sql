-- Preserve instance access for guilds already raid-enabled when this feature ships.
ALTER TABLE guilds ADD COLUMN IF NOT EXISTS raid_unlock_grandfathered TINYINT UNSIGNED NOT NULL DEFAULT 0;

START TRANSACTION;
SET @guild_grandfathering_done = EXISTS (
    SELECT 1 FROM data_buckets WHERE `key` = 'guild_raid_unlock_grandfathering_initialized'
);
UPDATE guilds
SET raid_unlock_grandfathered = 1
WHERE id > 1 AND raid_enabled <> 0 AND @guild_grandfathering_done = 0;
INSERT INTO data_buckets (`key`, `value`, expires)
SELECT 'guild_raid_unlock_grandfathering_initialized', '1', 0
WHERE @guild_grandfathering_done = 0;
COMMIT;
