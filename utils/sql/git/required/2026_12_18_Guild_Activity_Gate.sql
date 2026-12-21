-- Project Quarm January realm only. Apply after 2026_12_16_Guild_Abandonment.sql,
-- on release day, before deploying the binaries that read guild_activity_status.
-- Private guild instances need 6 active forum accounts (level 46+, 2 hours played and some
-- progress or qualifying gameplay in the last 7 days). Raid boss kills are logged to flag "shell" guilds for staff.

-- Daily baseline per guild character (first sample of each day). Pruned after 8 days (activity window + 1).
CREATE TABLE IF NOT EXISTS character_activity_daily (
    character_id INT UNSIGNED NOT NULL,
    day INT UNSIGNED NOT NULL,              -- UNIX_TIMESTAMP() DIV 86400
    time_played INT UNSIGNED NOT NULL,      -- minutes, copied from character_data
    exp INT UNSIGNED NOT NULL DEFAULT 0,
    aa_exp INT UNSIGNED NOT NULL DEFAULT 0,
    aa_points_spent INT UNSIGNED NOT NULL DEFAULT 0,
    level TINYINT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (character_id, day),
    KEY day (day)
) ENGINE = InnoDB;

-- Result of the daily 6 AM Central check. No row, or eligible = 0, seals the guild's private instances.
CREATE TABLE IF NOT EXISTS guild_activity_status (
    guild_id INT UNSIGNED NOT NULL,
    active_accounts INT UNSIGNED NOT NULL DEFAULT 0,
    eligible TINYINT UNSIGNED NOT NULL DEFAULT 0,
    shell_flag TINYINT UNSIGNED NOT NULL DEFAULT 0,
    boss_kills INT UNSIGNED NOT NULL DEFAULT 0,
    boss_participants INT UNSIGNED NOT NULL DEFAULT 0,
    boss_host_members INT UNSIGNED NOT NULL DEFAULT 0,
    checked_at INT UNSIGNED NOT NULL DEFAULT 0,
    changed_at INT UNSIGNED NOT NULL DEFAULT 0,
    discord_notice_pending TINYINT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (guild_id),
    KEY discord_pending (discord_notice_pending, changed_at)
) ENGINE = InnoDB;

-- STAFF ONLY - DO NOT PUBLISH: the shell-guild flag (shell_flag, guild_instance_boss_kills) is a
-- staff tool. Leave it out of player patch notes, Discord announcements and in-game text.
-- One row per raid boss killed in a private guild instance. Pruned after 30 days.
CREATE TABLE IF NOT EXISTS guild_instance_boss_kills (
    id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    guild_id INT UNSIGNED NOT NULL,
    zone_id INT UNSIGNED NOT NULL,
    npctype_id INT UNSIGNED NOT NULL,
    killed_at INT UNSIGNED NOT NULL,
    participants INT UNSIGNED NOT NULL,
    host_members INT UNSIGNED NOT NULL,
    PRIMARY KEY (id),
    KEY guild_killed (guild_id, killed_at),
    KEY killed_at (killed_at)
) ENGINE = InnoDB;

-- Existing guilds keep their instances for 14 days while activity history builds up.
-- New guilds start at 0 and must earn access. Record the launch initialization
-- once, so a repeated migration cannot grandfather guilds created after launch.
ALTER TABLE guilds ADD COLUMN IF NOT EXISTS activity_gate_floor INT UNSIGNED NOT NULL DEFAULT 0;
START TRANSACTION;
SET @activity_gate_launch_done = EXISTS (
    SELECT 1 FROM data_buckets WHERE `key` = 'guild_activity_gate_launch_epoch'
);
SET @activity_gate_launch_epoch = UNIX_TIMESTAMP();
UPDATE guilds
SET activity_gate_floor = @activity_gate_launch_epoch + 14 * 86400
WHERE id > 1 AND activity_gate_floor = 0 AND @activity_gate_launch_done = 0;
INSERT IGNORE INTO guild_activity_status (guild_id, eligible, checked_at, changed_at)
SELECT id, 1, @activity_gate_launch_epoch, @activity_gate_launch_epoch
FROM guilds WHERE id > 1 AND @activity_gate_launch_done = 0;
INSERT INTO data_buckets (`key`, `value`, expires)
SELECT 'guild_activity_gate_launch_epoch', CAST(@activity_gate_launch_epoch AS CHAR), 0
WHERE @activity_gate_launch_done = 0;
COMMIT;
