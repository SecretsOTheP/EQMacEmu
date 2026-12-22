CREATE TABLE IF NOT EXISTS guild_creation_requests (
    id INT UNSIGNED NOT NULL AUTO_INCREMENT,
    guild_name VARCHAR(24) NOT NULL,
    guild_id INT UNSIGNED DEFAULT NULL,
    character_id INT UNSIGNED NOT NULL,
    account_id INT UNSIGNED NOT NULL,
    ip INT UNSIGNED NOT NULL,
    requested_at INT UNSIGNED NOT NULL,
    status ENUM('pending', 'approved', 'rejected') NOT NULL DEFAULT 'pending',
    reviewer_character_id INT UNSIGNED DEFAULT NULL,
    reviewed_at INT UNSIGNED DEFAULT NULL,
    PRIMARY KEY (id),
    KEY requester_pending (account_id, status),
    KEY review_queue (status, id)
) ENGINE = InnoDB;
