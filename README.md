# mini-social-platform

Social feed service built up across a system design assignment series.

## Progress

- [x] Assignment 7 B1: schema design, SQL vs NoSQL writeup, ER diagram
- [x] Assignment 7 B2: storage moved from flat files to SQLite, endpoints unchanged
- [x] Assignment 7 B3: indexes, with the feed query plan before and after
- [x] Assignment 7 B4: three optimized queries, see docs/08-queries.md
- [x] Assignment 8 B1: consistent hashing with virtual nodes, plus tests
- [x] Assignment 8 B2: ShardRouter, server now stores users across 4 shard files
- [x] Assignment 8 B3: sharding key for posts, see docs/09-sharding-decisions.md
- [x] Assignment 8 B4: simulated leader-follower replication with a 1 second lag

## Running it

Needs a C++17 compiler and the SQLite development headers.

```bash
sudo apt-get install -y build-essential libsqlite3-dev   # Debian or Ubuntu
make run                                                  # starts on :3000
```

Migrations run on boot, so the first start creates `social.db` and applies
everything in `migrations/`. Starting again applies nothing, because the runner
skips versions already recorded in `schema_migrations`.

## Endpoints

```bash
# create two users
curl -X POST localhost:3000/user -d '{"handle":"manpreet","displayName":"Manpreet Kaur"}'
curl -X POST localhost:3000/user -d '{"handle":"jai"}'

# user 1 follows user 2
curl -X POST localhost:3000/follow -d '{"followerId":1,"followeeId":2}'

# user 2 posts
curl -X POST localhost:3000/post -d '{"authorId":2,"text":"hello"}'

# user 1 reads their feed
curl localhost:3000/feed/1
curl "localhost:3000/feed/1?limit=5"

# like a post
curl -X POST localhost:3000/like -d '{"userId":1,"postId":1}'
```

`GET /feed/:userId` and `POST /post` take and return exactly what they did in
the flat file version. Only the storage behind them changed.

## Layout

```
migrations/001_init.sql   tables, foreign keys, constraints
migrations/002_indexes.sql four indexes for the hot queries
mig_only_001/             copy of 001 alone, used to capture the before plan
tools/explain.cpp         seeds data and prints EXPLAIN QUERY PLAN plus timings
tools/queries.cpp         plans and timings for the three B4 queries
src/db.hpp                RAII wrapper over the SQLite C API
src/migrate.hpp           migration runner, forward only
src/repository.hpp        every query lives here, all prepared statements
src/http.hpp              small HTTP server on POSIX sockets, no dependencies
src/json.hpp              minimal JSON building and field reading
src/server.cpp            wires the endpoints to the repository
docs/08-db-choice.md      why SQL and why SQLite
docs/er-diagram.txt       ER diagram
docs/explain_before.txt   feed query plan with no indexes
docs/explain_after.txt    same query, same data, with the indexes
docs/08-queries.md        the three queries and why each is efficient
docs/explain_queries.txt  raw output from tools/queries.cpp
```

## Indexes and the feed query

`make plans` regenerates both committed outputs from an empty database.
Dataset is 2000 users, 200000 posts, 100000 follow edges and 300000 likes,
built from a fixed random seed so the numbers reproduce.

Without indexes the plan starts with `SCAN p`, meaning every one of the 200000
post rows is read:

```
SCAN p
BLOOM FILTER ON f (follower_id=? AND followee_id=?)
SEARCH f USING INDEX sqlite_autoindex_follows_1 (follower_id=? AND followee_id=?)
SEARCH u USING INTEGER PRIMARY KEY (rowid=?)
USE TEMP B-TREE FOR ORDER BY
```

With them it becomes `SEARCH p USING INDEX`, a seek into the B-tree instead:

```
SEARCH f USING COVERING INDEX sqlite_autoindex_follows_1 (follower_id=?)
SEARCH u USING INTEGER PRIMARY KEY (rowid=?)
SEARCH p USING INDEX idx_posts_user_created (user_id=?)
USE TEMP B-TREE FOR ORDER BY
```

Mean feed latency over 200 runs went from 16.6 ms to 0.92 ms, about 18 times
faster. Repeated runs land between 0.7 and 1.2 ms, so the exact millisecond
figure moves around. The plan change is the reliable result, not the timing.

`USE TEMP B-TREE FOR ORDER BY` is still there afterwards. The composite index
returns each author's posts already in time order, but merging 50 authors into
one global ordering still needs a sort. At 50 followees that costs nothing. It
would matter at 5000, and the fix for that is not an index, it is building the
feed on write instead of on read.

## Consistent hashing (Assignment 8 B1)

`src/consistent_hash.hpp` is a hash ring with virtual nodes: `addNode(id)`,
`removeNode(id)`, `getNode(key)`. Each real node gets 150 points on the ring so
keys spread evenly. Lookup is a `lower_bound` on a sorted `std::map`, O(log V).

```bash
make test
```

The test adds a 5th shard to a 4 shard ring with 100000 keys. Consistent
hashing moved 18.5% of keys, close to the ideal 20%, and every one of them moved
to the new shard. Doing `hash % N` instead would have moved 80.2%. Full output
in `docs/consistent_hash_test.txt`.

## Sharding users (Assignment 8 B2)

`make run` now starts the server on 4 shard files in `data/`:
`shard-0.db` to `shard-3.db`, plus `ids.db`. `src/shard_router.hpp` picks the
shard for a `user_id` using the consistent hash ring from B1. Every read and
write in the server goes through `src/sharded_repository.hpp`, which asks the
router first. Request and response shapes are unchanged.

Each row lives on the shard of the user who owns it: their profile, their posts,
who they follow, and what they liked. Three things changed because of that.

IDs come from one shared counter in `ids.db`. If each shard counted on its own,
two users on two shards would both get id 1.

Some foreign keys are gone (`migrations_shard/001_init.sql`). A foreign key can
only point at a row in the same file, and `follows.followee_id` usually points at
another shard. The server checks those rows exist before writing instead.

The feed is now scatter-gather. Read my follow list from my shard, group the
people I follow by their shard, ask each of those shards for its newest posts,
and merge. Each shard returns up to 20, not 20 divided by the shard count,
because the 20 newest overall could all be on one shard.

Lookups by anything other than `user_id` have to ask every shard. Checking a
handle is free, and finding a post by `post_id`, both do that.

```bash
make test
```

The test makes 400 users on 4 shards, checks each one is stored only on the
shard the router names, and checks the sharded feed returns exactly the same 20
posts a single database would. Full output in `docs/shard_router_test.txt`.

`migrations/` and the Assignment 7 tools (`explain`, `queries`) still use the
single database, because those plans and timings were measured on it.

## Leader-follower replication (Assignment 8 B4)

`src/replication.hpp` simulates asynchronous replication with two SQLite files.
Every write runs on the leader straight away and goes into a replication log. A
background thread copies each log entry to the follower once it is one second
old, in the order the writes happened.

`tests/test_replication.cpp` shows the lag:

- straight after a write the leader has the row and the follower does not
- the follower picks it up after about 1005 ms
- an insert followed by two renames arrives in order, so the follower ends up
  identical to the leader
- read-your-own-writes: for one second after a user writes, that user's reads go
  to the leader so they always see their own change, while everyone else keeps
  reading the follower

Full output in `docs/replication_test.txt`. This is a standalone module; the
server still reads and writes the shards directly.
