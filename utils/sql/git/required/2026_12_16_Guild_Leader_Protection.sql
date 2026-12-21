-- Project Quarm January realm only. Apply after the 2026_12_15_Guild_* migrations.
-- Guild leaders cannot be deleted; staff resolve leadership by petition; orphaned
-- guilds keep counting against their last known leader account.

-- Last known game account of the guild leader. Kept current by DBCreateGuild,
-- DBSetGuildLeader, StaffSetGuildLeader and the world leader check.
ALTER TABLE guilds
    ADD COLUMN IF NOT EXISTS leader_account_id INT UNSIGNED NOT NULL DEFAULT 0;

UPDATE guilds g
JOIN character_data c ON c.id = g.leader
SET g.leader_account_id = c.account_id
WHERE g.id > 1;

-- Staff leadership changes and staff disbands, with the petition reference.
-- Staff-disbanded IDs are retired by the allocator like self-service disbands.
CREATE TABLE IF NOT EXISTS guild_staff_actions (
    id INT UNSIGNED NOT NULL AUTO_INCREMENT,
    guild_id INT UNSIGNED NOT NULL,
    guild_name VARCHAR(64) NOT NULL DEFAULT '',
    action ENUM('set_leader', 'disband') NOT NULL,
    old_leader_id INT UNSIGNED NOT NULL DEFAULT 0,
    new_leader_id INT UNSIGNED NOT NULL DEFAULT 0,
    reviewer_character_id INT UNSIGNED NOT NULL,
    reason VARCHAR(200) NOT NULL DEFAULT '',
    acted_at INT UNSIGNED NOT NULL,
    discord_notice_pending TINYINT UNSIGNED NOT NULL DEFAULT 1,
    PRIMARY KEY (id),
    KEY retired_guild (action, guild_id),
    KEY discord_pending (discord_notice_pending, id)
) ENGINE = InnoDB;

-- Player delete attempts refused because the character leads a guild, for the
-- one-time in-game notice. A hardcore death resets the character and is not recorded.
CREATE TABLE IF NOT EXISTS guild_leader_delete_blocks (
    id INT UNSIGNED NOT NULL AUTO_INCREMENT,
    character_id INT UNSIGNED NOT NULL,
    account_id INT UNSIGNED NOT NULL,
    guild_id INT UNSIGNED NOT NULL,
    blocked_at INT UNSIGNED NOT NULL,
    notice_pending TINYINT UNSIGNED NOT NULL DEFAULT 1,
    PRIMARY KEY (id),
    UNIQUE KEY character_guild (character_id, guild_id),
    KEY account_notice (account_id, notice_pending)
) ENGINE = InnoDB;

-- Guilds whose leader character is missing or deleted.
CREATE TABLE IF NOT EXISTS guild_orphan_warnings (
    guild_id INT UNSIGNED NOT NULL,
    leader_id INT UNSIGNED NOT NULL,
    first_seen INT UNSIGNED NOT NULL,
    resolved_at INT UNSIGNED DEFAULT NULL,
    discord_notice_pending TINYINT UNSIGNED NOT NULL DEFAULT 1,
    PRIMARY KEY (guild_id, leader_id),
    KEY discord_pending (discord_notice_pending, resolved_at)
) ENGINE = InnoDB;
