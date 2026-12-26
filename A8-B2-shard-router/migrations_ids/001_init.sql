-- The shared id counter. One small database that every shard asks for new ids,
-- so user_id and post_id are unique across all shards.
--
-- This is a single point of failure: if this file is gone, nobody can sign up
-- or post. Real systems avoid that with ids that need no coordination, like
-- Twitter's Snowflake (timestamp + machine id + sequence). A counter is simpler
-- to reason about and fine for a simulation.

CREATE TABLE IF NOT EXISTS schema_migrations (
    version     INTEGER PRIMARY KEY,
    name        TEXT    NOT NULL,
    applied_at  INTEGER NOT NULL DEFAULT (unixepoch())
);

CREATE TABLE IF NOT EXISTS sequences (
    name  TEXT    PRIMARY KEY,
    value INTEGER NOT NULL
);

INSERT OR IGNORE INTO sequences(name, value) VALUES ('user', 0), ('post', 0);
