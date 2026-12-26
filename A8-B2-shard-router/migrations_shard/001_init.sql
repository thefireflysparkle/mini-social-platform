-- 001_init.sql for a shard.
--
-- Same tables as migrations/001_init.sql, with three changes that sharding
-- forces on me:
--
-- 1. No AUTOINCREMENT on user_id or post_id. If every shard counted 1, 2, 3 on
--    its own, two different users on two shards would both be user 1. IDs now
--    come from one shared counter (migrations_ids/) and are inserted explicitly.
--
-- 2. Some foreign keys are gone. A foreign key can only point at a row in the
--    same database file. follows.followee_id and likes.post_id usually point at
--    rows on a different shard, so SQLite cannot check them. The app checks they
--    exist before writing instead. This is a real thing you give up by sharding.
--
-- 3. Each row lives on the shard of the user who owns it: your profile, your
--    posts, the people you follow, and the posts you liked.

PRAGMA foreign_keys = ON;

CREATE TABLE IF NOT EXISTS schema_migrations (
    version     INTEGER PRIMARY KEY,
    name        TEXT    NOT NULL,
    applied_at  INTEGER NOT NULL DEFAULT (unixepoch())
);

CREATE TABLE IF NOT EXISTS users (
    user_id      INTEGER PRIMARY KEY,           -- assigned by the id counter
    handle       TEXT    NOT NULL,
    display_name TEXT    NOT NULL,
    created_at   INTEGER NOT NULL DEFAULT (unixepoch())
);

CREATE TABLE IF NOT EXISTS posts (
    post_id    INTEGER PRIMARY KEY,             -- assigned by the id counter
    user_id    INTEGER NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
    body       TEXT    NOT NULL,
    created_at INTEGER NOT NULL DEFAULT (unixepoch())
);

-- Stored on the FOLLOWER's shard, because "who do I follow" is what the feed
-- needs and it should be a single-shard read.
CREATE TABLE IF NOT EXISTS follows (
    follower_id INTEGER NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
    followee_id INTEGER NOT NULL,               -- may live on another shard
    created_at  INTEGER NOT NULL DEFAULT (unixepoch()),
    PRIMARY KEY (follower_id, followee_id),
    CHECK (follower_id <> followee_id)
);

-- Stored on the LIKER's shard.
CREATE TABLE IF NOT EXISTS likes (
    user_id    INTEGER NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
    post_id    INTEGER NOT NULL,                -- may live on another shard
    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
    PRIMARY KEY (user_id, post_id)
);

CREATE INDEX IF NOT EXISTS idx_posts_user_created ON posts (user_id, created_at DESC);
