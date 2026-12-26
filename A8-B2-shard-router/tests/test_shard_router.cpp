// Tests for ShardRouter and ShardedRepository, against real shard files in a
// throwaway folder.
//
// What I want to prove:
//   1. the same user always routes to the same shard
//   2. users spread roughly evenly over the shards
//   3. every user's row really is on the shard the router names, and nowhere else
//   4. the scatter-gather feed returns exactly what a single big database would
//      have returned, i.e. sharding did not change the answer

#include "../src/sharded_repository.hpp"
#include <cassert>
#include <iostream>
#include <iomanip>
#include <set>
#include <filesystem>

static const int SHARDS = 4;
static const int USERS = 400;
static const int FOLLOWS_EACH = 12;
static const int POSTS_EACH = 5;

int main() {
    std::string dir = "test_shard_data";
    std::filesystem::remove_all(dir);
    ShardRouter router(dir, SHARDS);
    ShardedRepository repo(router);

    // ---- 1. stable routing -------------------------------------------------
    for (long long id = 1; id <= 1000; ++id) {
        int first = router.shardIndexFor(id);
        for (int k = 0; k < 3; ++k) assert(router.shardIndexFor(id) == first);
    }
    std::cout << "[pass] same user_id always routes to the same shard\n";

    // ---- seed --------------------------------------------------------------
    std::vector<long long> ids;
    for (int i = 0; i < USERS; ++i)
        ids.push_back(repo.create_user("user" + std::to_string(i), "User " + std::to_string(i)));

    std::set<long long> unique(ids.begin(), ids.end());
    assert(unique.size() == ids.size());
    std::cout << "[pass] " << USERS << " users got " << unique.size()
              << " unique ids from the shared counter\n";

    // each user follows the next FOLLOWS_EACH users, wrapping round
    for (int i = 0; i < USERS; ++i)
        for (int k = 1; k <= FOLLOWS_EACH; ++k)
            repo.follow(ids[i], ids[(i + k) % USERS]);

    // posts, with the author and post id remembered for the brute force check
    struct Mini { long long post_id, author; };
    std::vector<Mini> all_posts;
    for (int p = 0; p < POSTS_EACH; ++p)
        for (int i = 0; i < USERS; ++i)
            all_posts.push_back({repo.create_post(ids[i], "post " + std::to_string(p)), ids[i]});

    // ---- 2. spread ---------------------------------------------------------
    std::cout << "\nusers per shard (" << USERS << " users, fair share "
              << USERS / SHARDS << ")\n";
    int total = 0;
    for (int s = 0; s < SHARDS; ++s) {
        auto st = router.shard(s).prepare("SELECT COUNT(*) FROM users;");
        st.step();
        int n = static_cast<int>(st.col_int(0));
        total += n;
        std::cout << "  shard-" << s << "  " << std::setw(4) << n << "  "
                  << std::fixed << std::setprecision(1) << 100.0 * n / USERS << "%\n";
        assert(n > USERS / SHARDS / 2);   // nobody gets less than half a fair share
    }
    assert(total == USERS);
    std::cout << "[pass] every user stored exactly once, no shard starved\n";

    // ---- 3. each user is on the shard the router says ----------------------
    for (long long id : ids) {
        int expected = router.shardIndexFor(id);
        for (int s = 0; s < SHARDS; ++s) {
            auto st = router.shard(s).prepare("SELECT 1 FROM users WHERE user_id = ?;");
            st.bind(1, id);
            assert(st.step() == (s == expected));
        }
    }
    std::cout << "[pass] each user's row is on its routed shard and no other\n";

    // ---- 4. feed matches the single-database answer ------------------------
    // Brute force: the posts by my followees, newest first. post_id grows with
    // time here (all created_at values are the same second), so "newest" means
    // the biggest post_id.
    int checked = 0, multi_shard = 0;
    for (int i = 0; i < USERS; i += 7) {
        long long me = ids[i];
        std::set<long long> followees;
        for (int k = 1; k <= FOLLOWS_EACH; ++k) followees.insert(ids[(i + k) % USERS]);

        std::vector<long long> expected;
        for (auto& p : all_posts)
            if (followees.count(p.author)) expected.push_back(p.post_id);
        std::sort(expected.rbegin(), expected.rend());
        expected.resize(20);

        auto got = repo.feed(me, 20);
        assert(got.size() == 20);
        for (size_t j = 0; j < got.size(); ++j) assert(got[j].post_id == expected[j]);

        if (repo.shards_for_feed(me) > 1) multi_shard++;
        checked++;
    }
    std::cout << "\n[pass] feed for " << checked << " users matched the single-database answer exactly\n";
    std::cout << "       " << multi_shard << " of those feeds had to read from more than one shard\n";

    std::filesystem::remove_all(dir);
    std::cout << "\nall shard router tests passed\n";
    return 0;
}
