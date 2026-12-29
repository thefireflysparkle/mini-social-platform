#pragma once
// Simulated leader-follower replication, for Assignment 8 B4.
//
// Two SQLite files: the leader takes every write, the follower is a copy that
// reads can come from. Every write runs on the leader straight away and is also
// added to a replication log. A background thread copies each log entry to the
// follower once it is `lag` old (1 second by default).
//
// That is how asynchronous replication works for real. The leader confirms the
// write without waiting for the follower, so for a while the follower is behind
// and a read from it returns old data. Then it catches up. Eventual consistency.
//
// The log keeps the order writes happened in, and the follower applies them in
// that order. If it applied an update before the insert it depends on, the
// follower would end up different from the leader forever, not just late.

#include "db.hpp"
#include "migrate.hpp"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <variant>
#include <vector>

using Value = std::variant<long long, std::string>;
using Clock = std::chrono::steady_clock;

class ReplicatedDb {
public:
    ReplicatedDb(const std::string& leader_path, const std::string& follower_path,
                 const std::string& migrations_dir,
                 std::chrono::milliseconds lag = std::chrono::milliseconds(1000))
        : leader_(leader_path), follower_(follower_path), lag_(lag) {
        // Schema is set up on both sides directly. Only data is replicated.
        run_migrations(leader_, migrations_dir);
        run_migrations(follower_, migrations_dir);
        worker_ = std::thread([this] { replicate_loop(); });
    }

    ~ReplicatedDb() {
        {
            std::lock_guard<std::mutex> g(log_mu_);
            stopping_ = true;
        }
        cv_.notify_all();
        worker_.join();
    }

    ReplicatedDb(const ReplicatedDb&) = delete;
    ReplicatedDb& operator=(const ReplicatedDb&) = delete;

    // Runs on the leader now, reaches the follower after `lag`.
    // writer_id is who made the write, used by read_for() below.
    void write(const std::string& sql, const std::vector<Value>& params,
               long long writer_id = 0) {
        {
            std::lock_guard<std::mutex> g(leader_mu_);
            run(leader_, sql, params);
        }
        {
            std::lock_guard<std::mutex> g(log_mu_);
            log_.push_back({sql, params, Clock::now() + lag_});
            if (writer_id) last_write_[writer_id] = Clock::now();
        }
        cv_.notify_all();
    }

    // Read straight from one side. `fn` gets the Db to run its query on.
    void read_leader(const std::function<void(Db&)>& fn) {
        std::lock_guard<std::mutex> g(leader_mu_);
        fn(leader_);
    }
    void read_follower(const std::function<void(Db&)>& fn) {
        std::lock_guard<std::mutex> g(follower_mu_);
        fn(follower_);
    }

    // Read-your-own-writes, the fix from my A3 answer. If this user wrote
    // something within the lag window, the follower might not have it yet, so
    // read from the leader. Everyone else, and this user once the window has
    // passed, reads from the follower and keeps the load off the leader.
    // Returns true if it used the leader, so the test can show which side ran.
    bool read_for(long long user_id, const std::function<void(Db&)>& fn) {
        bool recent = false;
        {
            std::lock_guard<std::mutex> g(log_mu_);
            auto it = last_write_.find(user_id);
            recent = it != last_write_.end() && Clock::now() - it->second < lag_;
        }
        if (recent) read_leader(fn); else read_follower(fn);
        return recent;
    }

    size_t pending() {
        std::lock_guard<std::mutex> g(log_mu_);
        return log_.size();
    }

private:
    struct Entry {
        std::string sql;
        std::vector<Value> params;
        Clock::time_point ready_at;
    };

    Db leader_, follower_;
    std::chrono::milliseconds lag_;

    // One mutex per thing that two threads touch. The replication thread writes
    // to the follower while the test reads from it.
    std::mutex leader_mu_, follower_mu_, log_mu_;
    std::condition_variable cv_;
    std::deque<Entry> log_;
    std::map<long long, Clock::time_point> last_write_;
    bool stopping_ = false;
    std::thread worker_;

    static void run(Db& db, const std::string& sql, const std::vector<Value>& params) {
        auto s = db.prepare(sql);
        int i = 1;
        for (auto& v : params) {
            if (std::holds_alternative<long long>(v)) s.bind(i++, std::get<long long>(v));
            else s.bind(i++, std::get<std::string>(v));
        }
        while (s.step()) {}
    }

    // Sleeps until the oldest entry is due, applies everything that is due in
    // order, repeats. On shutdown it stops without draining what is left, the
    // same as a follower that loses its leader mid-stream.
    void replicate_loop() {
        std::unique_lock<std::mutex> lk(log_mu_);
        while (!stopping_) {
            if (log_.empty()) { cv_.wait(lk); continue; }
            auto due = log_.front().ready_at;
            if (Clock::now() < due) { cv_.wait_until(lk, due); continue; }

            Entry e = log_.front();
            lk.unlock();
            {
                std::lock_guard<std::mutex> g(follower_mu_);
                run(follower_, e.sql, e.params);
            }
            lk.lock();
            log_.pop_front();   // removed only after it is applied
        }
    }
};
