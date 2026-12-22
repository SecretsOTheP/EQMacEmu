-- Start per-forum numbering for new submissions. Existing review IDs stay valid.
ALTER TABLE guild_creation_requests
    ADD COLUMN IF NOT EXISTS forum_request_key VARBINARY(160) DEFAULT NULL,
    ADD COLUMN IF NOT EXISTS forum_request_number INT UNSIGNED DEFAULT NULL,
    ADD UNIQUE INDEX IF NOT EXISTS guild_creation_forum_request (forum_request_key, forum_request_number);
