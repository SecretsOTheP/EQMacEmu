-- Project Quarm January realm only. Apply after 2026_12_16_Guild_Leader_Protection.sql
-- and before deploying the binaries that run the guild abandonment check.

-- One row per guild inside the abandonment window (leader inactive 100+ days).
-- stage is the last warning day announced: 100, 105, 110, 115, 116, 117, 118, 119 or 120.
CREATE TABLE IF NOT EXISTS guild_abandonment_notices (
    guild_id INT UNSIGNED NOT NULL,
    leader_id INT UNSIGNED NOT NULL,
    leader_last_login INT UNSIGNED NOT NULL DEFAULT 0,
    stage TINYINT UNSIGNED NOT NULL,
    stage_at INT UNSIGNED NOT NULL,
    discord_notice_pending TINYINT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (guild_id),
    KEY discord_pending (discord_notice_pending, stage_at)
) ENGINE = InnoDB;

-- Automatic deletion at 121 days is recorded as its own action.
ALTER TABLE guild_staff_actions
    MODIFY COLUMN action ENUM('set_leader', 'disband', 'abandoned') NOT NULL;

-- Deleted guild IDs are reused after one hour (GuildIdReuseDelay); index the lookups.
ALTER TABLE guild_staff_actions ADD KEY IF NOT EXISTS reuse_delay (action, acted_at);
