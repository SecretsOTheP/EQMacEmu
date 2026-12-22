-- Rank writes must roll back with the guild row and its roster.
ALTER TABLE guild_ranks ENGINE = InnoDB;

CREATE TABLE IF NOT EXISTS guild_self_service (
    id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    guild_id INT UNSIGNED NOT NULL,
    character_id INT UNSIGNED NOT NULL,
    account_id INT UNSIGNED NOT NULL,
    forum_id INT UNSIGNED NOT NULL DEFAULT 0,
    ip INT UNSIGNED NOT NULL,
    action ENUM('create', 'disband') NOT NULL,
    changed_at INT UNSIGNED NOT NULL,
    PRIMARY KEY (id),
    KEY changed_at (changed_at),
    KEY retired_guild (action, guild_id)
) ENGINE = InnoDB;
