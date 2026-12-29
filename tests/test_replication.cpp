// Shows eventual consistency on the simulated leader-follower setup.
//
//   1. write a user, read it back straight away: leader has it, follower does not
//   2. poll the follower until the row appears and measure how long it took
//   3. several writes in a row arrive on the follower in the same order
//   4. read-your-own-writes: the writer is sent to the leader during the lag

#include "../src/replication.hpp"
#include <cassert>
#include <filesystem>
#include <iostream>
#include <iomanip>

using namespace std::chrono;

static bool has_user(Db& db, long long id) {
    auto s = db.prepare("SELECT 1 FROM users WHERE user_id = ?;");
    s.bind(1, id);
    return s.step();
}

static std::string handle_of(Db& db, long long id) {
    auto s = db.prepare("SELECT handle FROM users WHERE user_id = ?;");
    s.bind(1, id);
    return s.step() ? s.col_text(0) : "(missing)";
}

static const char* INSERT_USER =
    "INSERT INTO users(user_id, handle, display_name) VALUES(?, ?, ?);";

int main() {
    std::string dir = "test_repl_data";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    ReplicatedDb db(dir + "/leader.db", dir + "/follower.db", "migrations_shard",
                    milliseconds(1000));

    // ---- 1. stale read right after a write ---------------------------------
    db.write(INSERT_USER, {1LL, std::string("manpreet"), std::string("Manpreet Kaur")});

    bool on_leader = false, on_follower = true;
    db.read_leader([&](Db& d) { on_leader = has_user(d, 1); });
    db.read_follower([&](Db& d) { on_follower = has_user(d, 1); });
    std::cout << "right after writing user 1\n";
    std::cout << "  leader has it:   " << (on_leader ? "yes" : "no") << "\n";
    std::cout << "  follower has it: " << (on_follower ? "yes" : "no") << "\n";
    assert(on_leader && !on_follower);
    std::cout << "[pass] follower is behind straight after the write\n";

    // ---- 2. measure the lag ------------------------------------------------
    auto start = steady_clock::now();
    long long waited = 0;
    while (true) {
        bool seen = false;
        db.read_follower([&](Db& d) { seen = has_user(d, 1); });
        waited = duration_cast<milliseconds>(steady_clock::now() - start).count();
        if (seen) break;
        if (waited > 3000) break;
        std::this_thread::sleep_for(milliseconds(50));
    }
    std::cout << "\nfollower caught up after about " << waited << " ms (lag is set to 1000 ms)\n";
    assert(waited >= 900 && waited < 1500);
    std::cout << "[pass] the write showed up on the follower after roughly one second\n";

    // ---- 3. order is kept --------------------------------------------------
    // Insert, then rename, then rename again, all in quick succession. If the
    // follower applied them out of order it would end with the wrong handle.
    db.write(INSERT_USER, {2LL, std::string("jai"), std::string("Jai")});
    db.write("UPDATE users SET handle = ? WHERE user_id = ?;", {std::string("jai_2"), 2LL});
    db.write("UPDATE users SET handle = ? WHERE user_id = ?;", {std::string("jai_final"), 2LL});

    std::string mid;
    db.read_follower([&](Db& d) { mid = handle_of(d, 2); });
    std::this_thread::sleep_for(milliseconds(1300));
    std::string leader_h, follower_h;
    db.read_leader([&](Db& d) { leader_h = handle_of(d, 2); });
    db.read_follower([&](Db& d) { follower_h = handle_of(d, 2); });
    std::cout << "\ninsert then two renames of user 2\n";
    std::cout << "  follower straight away: " << mid << "\n";
    std::cout << "  leader after 1.3 s:     " << leader_h << "\n";
    std::cout << "  follower after 1.3 s:   " << follower_h << "\n";
    assert(mid == "(missing)");
    assert(follower_h == "jai_final" && follower_h == leader_h);
    std::cout << "[pass] follower applied the writes in order and ended up equal to the leader\n";

    // ---- 4. read-your-own-writes -------------------------------------------
    // User 3 writes. Their own read goes to the leader and sees it. Someone
    // else reading at the same moment goes to the follower and does not.
    db.write(INSERT_USER, {3LL, std::string("riya"), std::string("Riya")}, /*writer*/ 3);

    bool writer_sees = false, other_sees = true;
    bool writer_used_leader = db.read_for(3, [&](Db& d) { writer_sees = has_user(d, 3); });
    bool other_used_leader  = db.read_for(99, [&](Db& d) { other_sees = has_user(d, 3); });
    std::cout << "\nuser 3 writes, then reads straight away\n";
    std::cout << "  user 3's own read:  " << (writer_used_leader ? "leader" : "follower")
              << ", sees the row: " << (writer_sees ? "yes" : "no") << "\n";
    std::cout << "  another user's read: " << (other_used_leader ? "leader" : "follower")
              << ", sees the row: " << (other_sees ? "yes" : "no") << "\n";
    assert(writer_used_leader && writer_sees);
    assert(!other_used_leader && !other_sees);

    std::this_thread::sleep_for(milliseconds(1200));
    bool later_used_leader = db.read_for(3, [&](Db& d) { writer_sees = has_user(d, 3); });
    std::cout << "  user 3 again after 1.2 s: " << (later_used_leader ? "leader" : "follower")
              << ", sees the row: " << (writer_sees ? "yes" : "no") << "\n";
    assert(!later_used_leader && writer_sees);
    std::cout << "[pass] the writer always sees their own write, everyone else reads the follower\n";

    std::cout << "\nall replication tests passed\n";
    return 0;
}
