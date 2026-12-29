#pragma once
// Same job as Repository, but every read and write first asks the ShardRouter
// which shard to use. The server talks to this class now.
//
// The rule for where a row lives: on the shard of the user who owns it.
//   users     -> that user's shard
//   posts     -> the author's shard
//   follows   -> the follower's shard
//   likes     -> the liker's shard
//
// Everything is still a prepared statement with bound values. The feed builds
// "IN (?, ?, ?)" with a variable number of question marks, but only the count
// of placeholders comes from code. The ids themselves are always bound.

#include "shard_router.hpp"
#include "repository.hpp"   // for the Post and User structs

#include <algorithm>
#include <map>
#include <vector>

class ShardedRepository {
public:
    explicit ShardedRepository(ShardRouter& router) : r_(router) {}

    long long create_user(const std::string& handle, const std::string& name) {
        // Handles need to be unique across ALL shards, but a UNIQUE constraint
        // only sees one shard. So check every shard first. This is the price of
        // sharding by user_id: anything looked up by something other than the
        // shard key turns into a scatter. A real system would keep a separate
        // handle -> user_id table for this.
        for (int i = 0; i < r_.count(); ++i) {
            auto s = r_.shard(i).prepare("SELECT 1 FROM users WHERE handle = ?;");
            s.bind(1, handle);
            if (s.step()) throw DbError("handle already taken");
        }
        long long id = r_.nextUserId();
        auto s = r_.shardFor(id).prepare(
            "INSERT INTO users(user_id, handle, display_name) VALUES(?, ?, ?);");
        s.bind(1, id).bind(2, handle).bind(3, name);
        s.step();
        return id;
    }

    bool user_exists(long long user_id) {
        auto s = r_.shardFor(user_id).prepare("SELECT 1 FROM users WHERE user_id = ?;");
        s.bind(1, user_id);
        return s.step();
    }

    void follow(long long follower, long long followee) {
        auto s = r_.shardFor(follower).prepare(
            "INSERT OR IGNORE INTO follows(follower_id, followee_id) VALUES(?, ?);");
        s.bind(1, follower).bind(2, followee);
        s.step();
    }

    long long create_post(long long user_id, const std::string& body) {
        long long id = r_.nextPostId();
        auto s = r_.shardFor(user_id).prepare(
            "INSERT INTO posts(post_id, user_id, body) VALUES(?, ?, ?);");
        s.bind(1, id).bind(2, user_id).bind(3, body);
        s.step();
        return id;
    }

    // A post_id alone does not say which shard the post is on, so this asks
    // all of them. Fine at 4 shards. At 400 I would encode the shard inside the
    // post id, which is what Instagram does.
    bool post_exists(long long post_id) {
        for (int i = 0; i < r_.count(); ++i) {
            auto s = r_.shard(i).prepare("SELECT 1 FROM posts WHERE post_id = ?;");
            s.bind(1, post_id);
            if (s.step()) return true;
        }
        return false;
    }

    void like(long long user_id, long long post_id) {
        auto s = r_.shardFor(user_id).prepare(
            "INSERT OR IGNORE INTO likes(user_id, post_id) VALUES(?, ?);");
        s.bind(1, user_id).bind(2, post_id);
        s.step();
    }

    // The feed used to be one JOIN. Now the people I follow are spread over
    // shards, so it takes three steps:
    //   1. read my follow list from my own shard
    //   2. group those followees by the shard they live on
    //   3. ask each of those shards for its newest posts by them, then merge
    //
    // Each shard returns up to `limit` posts, not limit / shards. The 20 newest
    // overall could all come from one shard, so each shard has to be allowed to
    // supply all 20 or the merge could miss some.
    std::vector<Post> feed(long long user_id, int limit = 20) {
        std::vector<long long> followees;
        {
            auto s = r_.shardFor(user_id).prepare(
                "SELECT followee_id FROM follows WHERE follower_id = ?;");
            s.bind(1, user_id);
            while (s.step()) followees.push_back(s.col_int(0));
        }
        if (followees.empty()) return {};

        std::map<int, std::vector<long long>> by_shard;
        for (long long f : followees) by_shard[r_.shardIndexFor(f)].push_back(f);

        std::vector<Post> all;
        for (auto& [shard_idx, ids] : by_shard) {
            std::string marks;
            for (size_t i = 0; i < ids.size(); ++i) marks += (i ? ",?" : "?");

            auto s = r_.shard(shard_idx).prepare(
                "SELECT p.post_id, p.user_id, p.body, p.created_at, u.handle "
                "FROM posts p JOIN users u ON u.user_id = p.user_id "
                "WHERE p.user_id IN (" + marks + ") "
                "ORDER BY p.created_at DESC, p.post_id DESC LIMIT ?;");
            int k = 1;
            for (long long id : ids) s.bind(k++, id);
            s.bind(k, static_cast<long long>(limit));
            while (s.step())
                all.push_back({s.col_int(0), s.col_int(1), s.col_int(3),
                               s.col_text(2), s.col_text(4)});
        }

        std::sort(all.begin(), all.end(), [](const Post& a, const Post& b) {
            if (a.created_at != b.created_at) return a.created_at > b.created_at;
            return a.post_id > b.post_id;
        });
        if (static_cast<int>(all.size()) > limit) all.resize(limit);
        return all;
    }

    // How many shards the last feed call had to touch, for the test output.
    int shards_for_feed(long long user_id) {
        std::map<int, int> seen;
        auto s = r_.shardFor(user_id).prepare(
            "SELECT followee_id FROM follows WHERE follower_id = ?;");
        s.bind(1, user_id);
        while (s.step()) seen[r_.shardIndexFor(s.col_int(0))]++;
        return static_cast<int>(seen.size());
    }

private:
    ShardRouter& r_;
};
