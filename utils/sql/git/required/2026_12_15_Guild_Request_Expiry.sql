-- Apply after the guild creation Discord and disband review migrations.
ALTER TABLE guild_creation_requests
    MODIFY COLUMN status ENUM('pending', 'approved', 'rejected', 'expired') NOT NULL DEFAULT 'pending';

ALTER TABLE guild_disband_requests
    MODIFY COLUMN status ENUM('pending', 'approved', 'rejected', 'expired') NOT NULL DEFAULT 'pending',
    ADD COLUMN IF NOT EXISTS review_notice_pending TINYINT UNSIGNED NOT NULL DEFAULT 0;

CREATE INDEX IF NOT EXISTS guild_creation_expiry
    ON guild_creation_requests (status, requested_at);
CREATE INDEX IF NOT EXISTS guild_creation_expiry_notice
    ON guild_creation_requests (account_id, review_notice_pending);
CREATE INDEX IF NOT EXISTS guild_disband_expiry
    ON guild_disband_requests (status, requested_at);
CREATE INDEX IF NOT EXISTS guild_disband_expiry_notice
    ON guild_disband_requests (account_id, review_notice_pending);
