-- Record player guild creation attempts for staff and their existing Discord webhook.
CREATE TABLE IF NOT EXISTS guild_creation_attempts (
    id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    character_id INT UNSIGNED NOT NULL,
    account_id INT UNSIGNED NOT NULL,
    ip INT UNSIGNED NOT NULL,
    guild_name VARCHAR(24) NOT NULL,
    attempted_at INT UNSIGNED NOT NULL,
    blocked_name TINYINT UNSIGNED NOT NULL DEFAULT 0,
    warn_blocked_name TINYINT UNSIGNED NOT NULL DEFAULT 0,
    warn_repeated_ip TINYINT UNSIGNED NOT NULL DEFAULT 0,
    discord_notice_pending TINYINT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (id),
    KEY ip_attempts (ip, attempted_at),
    KEY account_attempts (account_id, attempted_at),
    KEY pending_warnings (discord_notice_pending, id)
) ENGINE = InnoDB;

-- Block the demonstrated name through the shared character and guild word list.
INSERT IGNORE INTO name_filter (name) VALUES ('pussy'), ('shit');
