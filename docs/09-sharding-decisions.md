# Sharding decisions: posts

## The entity

I picked posts because they are the biggest table and grow forever. Users are a
few hundred bytes each and change rarely. Every user writes many posts, so posts
are what will run out of room on one machine first.

The three candidates for the shard key were `user_id` (the author), `post_id`
and `created_at`. The right one depends on which queries the app runs most, so I
started from those.

1. Feed: the newest posts from everyone I follow. By far the most common read.
2. Profile page: one user's posts, newest first.
3. Single post: open one post by its id, for a link or a like.
4. Write a new post.

## Option 1: shard by user_id (what I built)

A post lives on its author's shard, so everything one person wrote is in one
place.

**Good:** the profile page is a single-shard query. It reads one shard and walks
`idx_posts_user_created` in order. A post also sits next to its author's row, so
joining to get the handle stays inside one shard.

**Bad:** the feed has to visit several shards, because the people I follow are
spread out. In my test every feed checked touched more than one shard.

Celebrities are the other problem. Someone with a huge following puts all their
posts and most of the reads for them on one shard, which becomes a hot spot no
matter how many shards I add.

Finding a post by `post_id` alone means asking every shard, because the id does
not say who wrote it. I hit this in B2: `post_exists` loops over all shards.

## Option 2: shard by post_id

Hash the post id, so posts scatter evenly regardless of who wrote them.

**Good:** the most even spread of the three. No author can overload a shard,
because one person's posts land on all of them. Opening a single post is one
shard.

**Bad:** both of the queries that matter most get worse. A profile page now has
to ask every shard, since one user's posts are everywhere. The feed also has to
ask every shard, not just the ones holding people I follow. I would be giving up
the common queries to speed up the rare one.

## Option 3: shard by created_at

Give each shard a time range, for example one shard per month.

**Good:** "posts from the last 24 hours" reads one shard. Archiving old posts is
just retiring an old shard.

**Bad:** every new post goes to the current month's shard, so one shard takes all
the writes and the rest sit idle. Feeds are almost all about recent posts, so
reads pile onto that same shard. This throws away the main reason to shard,
which is spreading load.

## Decision

Shard by `user_id`. The profile page becomes cheap, posts stay with their
author, and it matches how B2 already stores users, follows and likes.

The feed cost is the real downside, and I would fix it by changing how the feed
is built rather than changing the key. Push each new post's id into followers'
cached feeds when it is written, so reading a feed does not need to visit other
shards. That is the fan-out work in Assignment 11.

Two fixes for the remaining problems:

**Finding a post by id.** Put the shard number inside the post id, the way
Instagram does: the top bits are the shard, the rest is a per-shard sequence.
Then any post can be found from its id alone with no scatter. It would also
replace my shared id counter, which is a single point of failure.

**Celebrity hot spots.** For the few accounts with huge followings, cache their
recent posts in memory and serve feeds from the cache, so their shard is not hit
on every feed read. If one account still overloads its shard, give it a shard of
its own.

The general rule I took from this: pick the shard key from the query you run
most, and make sure no single value of it gets most of the traffic.
