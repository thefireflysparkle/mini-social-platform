// Tests for ConsistentHash. No framework, just asserts and printed numbers,
// so it builds with the same single g++ call as everything else.
//
// The main one is the redistribution test: with 4 nodes, adding a 5th should
// move about 1/5 of the keys (the new node's fair share), and every key that
// moves should move TO the new node. Compared against hash % N, which moves
// most of them.

#include "../src/consistent_hash.hpp"
#include <cassert>
#include <iostream>
#include <map>
#include <vector>
#include <string>
#include <iomanip>

static const int KEYS = 100000;

static std::string key(int i) { return "user:" + std::to_string(i); }

static void test_basic() {
    ConsistentHash ring;
    ring.addNode("shard-1");
    assert(ring.getNode("anything") == "shard-1");   // one node owns everything

    ring.addNode("shard-2");
    // same key, same answer, every time
    std::string first = ring.getNode("user:42");
    for (int i = 0; i < 10; ++i) assert(ring.getNode("user:42") == first);

    ring.addNode("shard-2");                          // adding twice is a no-op
    assert(ring.nodeCount() == 2);
    assert(ring.ringSize() == 300);                   // 2 nodes x 150 vnodes

    ring.removeNode("shard-2");
    assert(ring.nodeCount() == 1);
    assert(ring.getNode("user:42") == "shard-1");

    ring.removeNode("shard-1");
    bool threw = false;
    try { ring.getNode("x"); } catch (const std::runtime_error&) { threw = true; }
    assert(threw);                                    // empty ring is an error
    std::cout << "[pass] basic add / remove / lookup\n";
}

static void test_balance() {
    ConsistentHash ring;
    for (int n = 1; n <= 4; ++n) ring.addNode("shard-" + std::to_string(n));

    std::map<std::string, int> count;
    for (int i = 0; i < KEYS; ++i) count[ring.getNode(key(i))]++;

    std::cout << "\nkey spread across 4 shards (" << KEYS << " keys, 150 vnodes each)\n";
    for (auto& [node, c] : count) {
        double pct = 100.0 * c / KEYS;
        std::cout << "  " << node << "  " << std::setw(6) << c
                  << "  " << std::fixed << std::setprecision(1) << pct << "%\n";
        assert(pct > 20.0 && pct < 30.0);             // fair share is 25%
    }
    std::cout << "[pass] every shard within 20-30% (fair share 25%)\n";
}

static void test_add_node_moves_few_keys() {
    ConsistentHash ring;
    for (int n = 1; n <= 4; ++n) ring.addNode("shard-" + std::to_string(n));

    std::vector<std::string> before(KEYS);
    for (int i = 0; i < KEYS; ++i) before[i] = ring.getNode(key(i));

    ring.addNode("shard-5");

    int moved = 0, moved_elsewhere = 0;
    for (int i = 0; i < KEYS; ++i) {
        std::string now = ring.getNode(key(i));
        if (now != before[i]) {
            moved++;
            if (now != "shard-5") moved_elsewhere++;
        }
    }

    // Baseline: what hash % N would have done going from 4 to 5 shards.
    int modulo_moved = 0;
    for (int i = 0; i < KEYS; ++i) {
        uint64_t h = ConsistentHash::hash(key(i));
        if (h % 4 != h % 5) modulo_moved++;
    }

    double pct = 100.0 * moved / KEYS;
    double mod_pct = 100.0 * modulo_moved / KEYS;
    std::cout << "\nadding shard-5 to a 4 shard ring (" << KEYS << " keys)\n";
    std::cout << "  consistent hashing moved  " << std::setw(6) << moved
              << " keys  " << std::setprecision(1) << pct << "%\n";
    std::cout << "  ideal (1/5 of keys)       " << std::setw(6) << KEYS / 5
              << " keys  20.0%\n";
    std::cout << "  hash % N would move       " << std::setw(6) << modulo_moved
              << " keys  " << mod_pct << "%\n";
    std::cout << "  keys that moved somewhere other than shard-5: "
              << moved_elsewhere << "\n";

    assert(moved_elsewhere == 0);   // keys only ever move to the new node
    assert(pct < 25.0);             // close to the ideal 20%
    assert(mod_pct > 70.0);         // and the naive way really is much worse
    std::cout << "[pass] only ~1/5 of keys moved, all of them to shard-5\n";
}

static void test_remove_node_moves_only_its_keys() {
    ConsistentHash ring;
    for (int n = 1; n <= 5; ++n) ring.addNode("shard-" + std::to_string(n));

    std::vector<std::string> before(KEYS);
    for (int i = 0; i < KEYS; ++i) before[i] = ring.getNode(key(i));

    ring.removeNode("shard-3");

    int wrongly_moved = 0;
    for (int i = 0; i < KEYS; ++i) {
        std::string now = ring.getNode(key(i));
        assert(now != "shard-3");
        // a key that was NOT on shard-3 must stay exactly where it was
        if (before[i] != "shard-3" && now != before[i]) wrongly_moved++;
    }
    assert(wrongly_moved == 0);
    std::cout << "\n[pass] removing shard-3 only moved shard-3's own keys\n";
}

int main() {
    test_basic();
    test_balance();
    test_add_node_moves_few_keys();
    test_remove_node_moves_only_its_keys();
    std::cout << "\nall consistent hashing tests passed\n";
    return 0;
}
