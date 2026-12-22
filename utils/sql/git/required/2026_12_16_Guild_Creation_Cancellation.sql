-- Apply before deploying the server binaries that cancel pending guild requests.
ALTER TABLE guild_creation_requests
    MODIFY COLUMN status ENUM('pending', 'approved', 'rejected', 'expired', 'cancelled') NOT NULL DEFAULT 'pending',
    ADD COLUMN IF NOT EXISTS cancelled_joined_guild_id INT UNSIGNED DEFAULT NULL;
