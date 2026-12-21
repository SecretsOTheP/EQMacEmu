-- Keep unsent guild capacity warnings until Discord accepts them.
CREATE TABLE IF NOT EXISTS guild_slot_warnings (
    id INT UNSIGNED NOT NULL AUTO_INCREMENT,
    available_slots INT UNSIGNED NOT NULL,
    PRIMARY KEY (id)
) ENGINE = InnoDB;
