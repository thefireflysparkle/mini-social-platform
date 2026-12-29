#pragma once
// Consistent hashing with virtual nodes, written from scratch.
//
// The problem it solves: if I pick a shard with hash(key) % N, then going from
// 4 shards to 5 changes N, and almost every key now maps somewhere else. That
// would mean moving nearly all the data just to add one machine.
//
// The idea: put both nodes and keys on the same circle of hash values (0 up to
// 2^64 - 1, wrapping around). A key belongs to the first node you hit walking
// clockwise from the key's position. Adding a node only takes over the arc
// just before it, so only the keys on that arc move. Everything else stays.
//
// Virtual nodes: with one point per node the arcs come out very uneven, so one
// node can end up owning half the circle. Instead each real node gets many
// points (vnodes) scattered around the circle. With enough of them every node
// ends up owning roughly the same total length of arc.

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <stdexcept>

class ConsistentHash {
public:
    explicit ConsistentHash(int vnodes_per_node = 150) : vnodes_(vnodes_per_node) {
        if (vnodes_per_node <= 0) throw std::invalid_argument("vnodes must be positive");
    }

    void addNode(const std::string& id) {
        if (!nodes_.insert(id).second) return;     // already on the ring
        for (int i = 0; i < vnodes_; ++i)
            ring_[hash(id + "#" + std::to_string(i))] = id;
    }

    void removeNode(const std::string& id) {
        if (!nodes_.erase(id)) return;
        for (int i = 0; i < vnodes_; ++i)
            ring_.erase(hash(id + "#" + std::to_string(i)));
    }

    // Walk clockwise to the first vnode at or after the key's position.
    // lower_bound does that walk in O(log V) since std::map is sorted.
    // Falling off the end means wrapping back round to the first vnode.
    std::string getNode(const std::string& key) const {
        if (ring_.empty()) throw std::runtime_error("no nodes on the ring");
        auto it = ring_.lower_bound(hash(key));
        if (it == ring_.end()) it = ring_.begin();
        return it->second;
    }

    size_t nodeCount() const { return nodes_.size(); }
    size_t ringSize() const { return ring_.size(); }

    // FNV-1a, 64 bit. I picked it because it is about ten lines and has no
    // dependencies. std::hash would also work, but its output is allowed to
    // differ between compilers, and then the same key could land on different
    // shards depending on how the program was built.
    //
    // The final mixing step matters. Raw FNV-1a on strings that only differ in
    // the last character ("node-A#1", "node-A#2") gives values that sit close
    // together, so a node's vnodes cluster instead of spreading out.
    static uint64_t hash(const std::string& s) {
        uint64_t h = 1469598103934665603ULL;
        for (unsigned char c : s) {
            h ^= c;
            h *= 1099511628211ULL;
        }
        h ^= h >> 33;
        h *= 0xff51afd7ed558ccdULL;
        h ^= h >> 33;
        h *= 0xc4ceb9fe1a85ec53ULL;
        h ^= h >> 33;
        return h;
    }

private:
    int vnodes_;
    std::map<uint64_t, std::string> ring_;   // position on circle -> node id
    std::set<std::string> nodes_;
};
