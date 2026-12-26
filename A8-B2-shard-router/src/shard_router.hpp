#pragma once
// ShardRouter: given a user_id, says which shard database to use.
//
// Shards are separate SQLite files, data/shard-0.db up to data/shard-(N-1).db.
// The choice is made by the consistent hash ring from consistent_hash.hpp,
// with one ring node per shard. So if I later go from 4 shards to 5, only about
// a fifth of users would need to move instead of nearly all of them.
//
// It also owns the shared id counter in data/ids.db.

#include "consistent_hash.hpp"
#include "db.hpp"
#include "migrate.hpp"

#include <memory>
#include <string>
#include <vector>
#include <filesystem>

class ShardRouter {
public:
    ShardRouter(const std::string& data_dir, int shard_count,
                const std::string& shard_migrations = "migrations_shard",
                const std::string& id_migrations = "migrations_ids") {
        if (shard_count <= 0) throw std::invalid_argument("need at least one shard");
        std::filesystem::create_directories(data_dir);

        for (int i = 0; i < shard_count; ++i) {
            auto db = std::make_unique<Db>(data_dir + "/shard-" + std::to_string(i) + ".db");
            run_migrations(*db, shard_migrations);
            shards_.push_back(std::move(db));
            ring_.addNode(node_name(i));
        }

        ids_ = std::make_unique<Db>(data_dir + "/ids.db");
        run_migrations(*ids_, id_migrations);
    }

    // The one decision this class exists for.
    int shardIndexFor(long long user_id) const {
        std::string node = ring_.getNode(std::to_string(user_id));
        return std::stoi(node.substr(node.find('-') + 1));   // "shard-3" -> 3
    }

    Db& shardFor(long long user_id) { return *shards_[shardIndexFor(user_id)]; }
    Db& shard(int i) { return *shards_.at(i); }
    int count() const { return static_cast<int>(shards_.size()); }

    long long nextUserId() { return next("user"); }
    long long nextPostId() { return next("post"); }

private:
    ConsistentHash ring_;
    std::vector<std::unique_ptr<Db>> shards_;   // unique_ptr because Db can't be copied
    std::unique_ptr<Db> ids_;

    static std::string node_name(int i) { return "shard-" + std::to_string(i); }

    // RETURNING gives back the new value in the same statement, so two callers
    // can never be handed the same id.
    long long next(const std::string& name) {
        auto s = ids_->prepare(
            "UPDATE sequences SET value = value + 1 WHERE name = ? RETURNING value;");
        s.bind(1, name);
        if (!s.step()) throw DbError("unknown sequence " + name);
        return s.col_int(0);
    }
};
