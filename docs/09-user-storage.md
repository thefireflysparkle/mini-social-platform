# Scalable User Storage for 100M Users

## 1. Sizing first

A user row (id, handle, name, avatar URL, settings) is about 1 KB, so 100M users
is about 100 GB. That fits on one large machine. The follow graph is the real
problem: at an average of 200 follows each it is 20 billion edges, around 600 GB
with indexes, plus all the posts and likes that hang off each user. Reads are
also heavy, since every feed and profile view looks users up. So the design is
sized around the follow graph and read traffic, not the users table alone.

## 2. Sharding strategy

Shard key: `user_id`. A user's profile, the list of people they follow and their
posts all live on the same shard, which is how my repo already works. The
requests that happen most, "load my profile" and "who do I follow", then hit
exactly one shard.

Shard choice: consistent hashing with virtual nodes, not `user_id % N`. With
modulo, going from 64 shards to 65 moves almost every user. With a hash ring it
moves about a sixty-fifth of them, which my B1 test showed (18.5% moved going
from 4 shards to 5, against an ideal 20%).

I would start with 64 shards, each holding about 1.5M users, so there is room to
grow without resharding for a long time.

IDs: Snowflake-style, a timestamp plus a machine id plus a sequence. No shared
counter to become a bottleneck, and ids still sort by creation time.

Handle lookups: logging in by handle would otherwise ask all 64 shards. A small
separate table maps `handle` to `user_id`, sharded by handle.

## 3. Replication topology

Each shard is a leader with two followers, spread over three availability zones,
so losing a zone loses no shard.

One follower is synchronous and one is asynchronous (semi-sync). Every confirmed
write exists on two machines, so a leader crash loses nothing, but writes do not
wait for the slowest replica.

Reads go to followers. Writes go to the leader. If a leader dies, the synced
follower is promoted. The old leader is fenced with an epoch number so it cannot
come back and accept writes alongside the new one.

## 4. Consistency choice

Mostly eventual, with strong consistency in the two places it matters.

**Strong:** passwords, email, account deletion and blocks. These read from the
leader. A blocked user must never be able to see the blocker's posts because a
follower was a second behind.

**Read-your-own-writes:** for a few seconds after a user changes their own
profile or follows someone, their reads go to the leader. My B4 simulation does
exactly this. Without it, users see their own change vanish and assume it failed.

**Eventual:** everything other users see. Someone else seeing my new bio two
seconds late does no harm, and serving those reads from followers keeps the
leaders free for writes.

## 5. Hot-shard mitigation

Hashing spreads users evenly, but it does not spread traffic evenly, because a
few users get far more reads than everyone else.

- Put a cache in front of the shards for profile reads. A profile changes rarely
  and is read constantly, so most reads never reach the database.
- Add more followers to a shard that is read-heavy. Reads scale with followers.
- Watch load per shard. If one shard runs hot, give it fewer virtual nodes on
  the ring or split it in two. Only the keys on the affected arcs move.
- For a single key that is too hot even for one shard, copy it under several
  keys (`user:42#1` to `user:42#8`) and read from a random one.

## 6. A celebrity with 50M followers

The celebrity's own row is not the problem: it is one small row, easily cached.
The problems are the follower list and the fan-out.

**Follower list.** 50M rows of "who follows me" cannot sit as one list on one
shard. Store follower edges sharded by the follower's id, so the 50M edges are
spread across every shard. "How many followers" is kept as a counter on the
celebrity's row and incremented, never computed with a COUNT.

**Posting.** If a celebrity post were pushed into 50M feeds, one post would mean
50M writes. Instead, celebrities are pull: their posts are never pushed. When a
normal user loads their feed, the system merges their pushed feed with a live
read of the few celebrities they follow. Anyone over roughly a million followers
switches to pull.

**Reads.** The celebrity's recent posts and profile sit in cache, replicated on
several cache nodes, so millions of readers never touch their shard.

The rule underneath all of this: shard on the key you read by most, and give
special treatment to the few keys that get far more traffic than the rest.
