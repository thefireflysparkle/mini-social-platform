CXX      := g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra
LDLIBS   := -lsqlite3
DB       := social.db
PORT     := 3000

HEADERS  := src/db.hpp src/migrate.hpp src/repository.hpp

.PHONY: all run plans queries-report test clean

all: server explain queries test_consistent_hash test_shard_router test_replication

server: src/server.cpp $(HEADERS) src/http.hpp src/json.hpp src/shard_router.hpp src/sharded_repository.hpp src/consistent_hash.hpp
	$(CXX) $(CXXFLAGS) src/server.cpp $(LDLIBS) -o server

explain: tools/explain.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) tools/explain.cpp $(LDLIBS) -o explain

queries: tools/queries.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) tools/queries.cpp $(LDLIBS) -o queries

# Needs a seeded database, so run `make plans` first.
queries-report: queries
	./queries $(DB) migrations > docs/explain_queries.txt
	@echo "wrote docs/explain_queries.txt"

test_consistent_hash: tests/test_consistent_hash.cpp src/consistent_hash.hpp
	$(CXX) $(CXXFLAGS) tests/test_consistent_hash.cpp -o test_consistent_hash

test_shard_router: tests/test_shard_router.cpp $(HEADERS) src/shard_router.hpp src/sharded_repository.hpp src/consistent_hash.hpp
	$(CXX) $(CXXFLAGS) tests/test_shard_router.cpp $(LDLIBS) -o test_shard_router

test_replication: tests/test_replication.cpp src/replication.hpp src/db.hpp src/migrate.hpp
	$(CXX) $(CXXFLAGS) -pthread tests/test_replication.cpp $(LDLIBS) -o test_replication

test: test_consistent_hash test_shard_router test_replication
	./test_consistent_hash
	./test_shard_router
	./test_replication

# Starts the sharded server: 4 shard files plus the id counter in data/.
# Migrations run on boot, so the files are created if they are missing.
run: server
	./server data 4 $(PORT)

# Regenerates both committed query plans from scratch.
# First pass applies 001 only and seeds, so the plan has no indexes to use.
# Second pass applies 002 to the same database, so the data is identical and
# only the indexes differ.
plans: explain
	rm -f $(DB) $(DB)-wal $(DB)-shm
	./explain $(DB) mig_only_001 --seed > docs/explain_before.txt
	./explain $(DB) migrations            > docs/explain_after.txt
	@echo "wrote docs/explain_before.txt and docs/explain_after.txt"

clean:
	rm -rf data test_shard_data test_repl_data
	rm -f server explain queries test_consistent_hash test_shard_router test_replication $(DB) $(DB)-wal $(DB)-shm
