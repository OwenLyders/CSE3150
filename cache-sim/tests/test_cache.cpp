// Types, CacheConfig, MainMemory, the policies and Cache.
#define TEST_MAIN
#include "TestFramework.h"

#include "core/Cache.h"

#include <stdexcept>

using testing::contains;

namespace {

CacheConfig configWith(std::size_t cacheSize, std::size_t blockSize, std::size_t ways, unsigned addressBits = 16) {
    CacheConfig config;
    config.cacheSize = cacheSize;
    config.blockSize = blockSize;
    config.associativity = ways;
    config.addressBits = addressBits;
    return config;
}

Cache makeCache(PolicyKind kind, const CacheConfig& config = CacheConfig{}) {
    return Cache(config, makePolicy(kind));
}

// With the default config, blocks 16 bytes apart share a set, so these all land in set 0.
const Address A = 0x000, B = 0x010, C = 0x020, D = 0x030, E = 0x040;

// Reads each address in turn; returns 'h' or 'm' for each.
std::string readAll(Cache& cache, const std::vector<Address>& addresses) {
    std::string outcomes;
    for (Address address : addresses) outcomes += cache.access(MemRequest::read(address)).hit ? 'h' : 'm';
    return outcomes;
}

// What happened when a string of block names went through one set.
struct SetRun {
    std::string outcomes;  // one letter per request: h = hit, m = miss
    std::string evicted;   // the evicted blocks, in order
};

// Sends the blocks (one letter each) through a single set of `lines` lines using only the
// policy, following the same steps as Cache::access. This lets us check the design plan's
// 3-line example, which no power-of-two cache size can express.
SetRun runOneSet(ReplacementPolicy& policy, std::size_t lines, const std::string& blocks) {
    std::vector<CacheLine> set(lines);
    SetRun run;
    for (char block : blocks) {
        const auto tag = static_cast<std::uint32_t>(block);
        CacheLine* line = nullptr;
        for (CacheLine& candidate : set) {
            if (candidate.valid && candidate.tag == tag) line = &candidate;
        }
        if (line) {
            policy.onHit(*line);
            run.outcomes += 'h';
            continue;
        }
        for (CacheLine& candidate : set) {
            if (!line && !candidate.valid) line = &candidate;
        }
        if (!line) {
            line = &set[policy.chooseVictim(set)];
            run.evicted += static_cast<char>(line->tag);
        }
        line->valid = true;
        line->tag = tag;
        policy.onLoad(*line);
        run.outcomes += 'm';
    }
    return run;
}

}  // namespace

// ---- Types ----

TEST(hex_binary_and_percent_formatting) {
    CHECK_EQ(hex(0x2E, 4), "0x002E");
    CHECK_EQ(hexDigits(0x7F, 2), "7F");
    CHECK_EQ(hexDigits(0xABCDE, 2), "ABCDE");  // never truncates
    CHECK_EQ(hexWidth(12), 3);
    CHECK_EQ(hexWidth(13), 4);
    CHECK_EQ(hexWidth(0), 1);
    CHECK_EQ(binary(0x1A2E, 16), "0001101000101110");
    CHECK_EQ(binary(0xFF, 0), "");
    CHECK_EQ(percent(1.0 / 3.0), "33.3%");
    CHECK_EQ(percent(1.0), "100.0%");
}

TEST(parse_number_reads_hex_and_decimal_only) {
    CHECK_EQ(parseNumber("0x1a2E").value_or(0), 0x1A2E);
    CHECK_EQ(parseNumber("0X7F").value_or(0), 0x7F);
    CHECK_EQ(parseNumber("6702").value_or(0), 6702);
    CHECK_EQ(parseNumber("0").value_or(1), 0);
    for (const char* bad : {"", "0x", "-5", "+5", "12abc", "0xZZ", " 12", "99999999999999999999999"}) {
        CHECK(!parseNumber(bad));
    }
}

TEST(requests_compare_and_print_in_trace_syntax) {
    CHECK(MemRequest::read(0x10) == MemRequest::read(0x10));
    CHECK(MemRequest::read(0x10) != MemRequest::read(0x11));
    CHECK(MemRequest::read(0x10) != MemRequest::write(0x10, 0));
    CHECK(MemRequest::write(0x10, 1) != MemRequest::write(0x10, 2));
    CHECK_EQ(toString(MemRequest::read(0x10)), "R 0x0010");
    CHECK_EQ(toString(MemRequest::write(0x1A30, 0x7F)), "W 0x1A30 0x7F");
}

// ---- CacheConfig ----

TEST(defaults_match_design_plan) {
    const CacheConfig config;
    config.validate();
    CHECK_EQ(config.memorySize(), 65536);
    CHECK_EQ(config.numBlocks(), 16);
    CHECK_EQ(config.numSets(), 4);
    CHECK_EQ(config.offsetBits(), 2);
    CHECK_EQ(config.indexBits(), 2);
    CHECK_EQ(config.tagBits(), 12);
}

TEST(address_split_matches_design_plan) {
    const CacheConfig config;
    const AddressParts parts = config.split(0x1A2E);
    CHECK_EQ(parts.tag, 0x1A2);
    CHECK_EQ(parts.index, 3);
    CHECK_EQ(parts.offset, 2);
    for (Address address : {0x0000u, 0x1A2Eu, 0x0013u, 0xFFFFu}) {
        const AddressParts p = config.split(address);
        CHECK_EQ(config.blockAddress(p.tag, p.index), address & ~Address{3});  // split in reverse
    }
}

TEST(direct_mapped_and_fully_associative_shapes) {
    const CacheConfig direct = configWith(64, 4, 1);
    CHECK_EQ(direct.numSets(), 16);
    CHECK_EQ(direct.indexBits(), 4);
    CHECK_EQ(direct.tagBits(), 10);
    CHECK(contains(direct.describe(), "direct-mapped"));

    const CacheConfig full = configWith(64, 4, 16);
    CHECK_EQ(full.numSets(), 1);
    CHECK_EQ(full.indexBits(), 0);
    CHECK_EQ(full.split(0x1A2E).tag, 0x1A2E >> 2);
    CHECK(contains(full.describe(), "fully associative"));
    CHECK(contains(CacheConfig{}.describe(), "4-way"));
}

TEST(rejects_impossible_sizes) {
    for (const CacheConfig& bad : {configWith(64, 3, 4), configWith(100, 4, 4), configWith(64, 4, 3),
                                   configWith(64, 0, 4), configWith(0, 4, 4), configWith(64, 4, 0),
                                   configWith(64, 128, 1),    // block larger than the cache
                                   configWith(64, 4, 32)}) {  // more ways than blocks
        CHECK_THROWS(bad.validate(), std::invalid_argument);
    }
    const std::string message = testing::thrownMessage([] { configWith(64, 3, 4).validate(); });
    CHECK(contains(message, "block size"));
    CHECK(contains(message, "3"));
}

TEST(rejects_address_width_and_cache_size_out_of_range) {
    CHECK_THROWS(configWith(64, 4, 4, 0).validate(), std::invalid_argument);
    CHECK_THROWS(configWith(64, 4, 4, 25).validate(), std::invalid_argument);
    configWith(64, 4, 4, 24).validate();     // the widest allowed
    configWith(65536, 4, 4, 17).validate();  // the largest cache allowed
    CHECK_THROWS(configWith(131072, 4, 4, 24).validate(), std::invalid_argument);
}

// Otherwise the built-in traces can't reach enough distinct blocks to cause evictions.
TEST(rejects_memory_smaller_than_twice_the_cache) {
    CHECK_THROWS(configWith(64, 4, 4, 6).validate(), std::invalid_argument);  // 64-byte memory
    configWith(64, 4, 4, 7).validate();                                       // 128 bytes is enough
}

// ---- MainMemory ----

TEST(memory_starts_as_low_byte_of_each_address) {
    const MainMemory memory(65536);
    CHECK_EQ(memory.size(), 65536);
    CHECK_EQ(memory.readByte(0x1A2E), 0x2E);
    CHECK_EQ(memory.readByte(0x0100), 0x00);
    CHECK_EQ(memory.readBlock(0x1A2C, 4), (std::vector<std::uint8_t>{0x2C, 0x2D, 0x2E, 0x2F}));
}

TEST(memory_writes_a_block_and_checks_its_range) {
    MainMemory memory(256);
    memory.writeBlock(0x10, {0xAA, 0xBB});
    CHECK_EQ(memory.readBlock(0x0F, 4), (std::vector<std::uint8_t>{0x0F, 0xAA, 0xBB, 0x12}));
    CHECK_THROWS(memory.readByte(256), std::out_of_range);
    CHECK_THROWS(memory.readBlock(254, 4), std::out_of_range);
    CHECK_THROWS(memory.writeBlock(255, {1, 2}), std::out_of_range);
    CHECK_EQ(memory.readBlock(252, 4).size(), 4);  // the last whole block is fine
}

// ---- Policies ----

// The worked example from the design plan: one set of 3 lines, requests A B C A D A.
TEST(worked_example_on_three_lines) {
    FifoPolicy fifo;
    LruPolicy lru;
    const SetRun fifoRun = runOneSet(fifo, 3, "ABCADA");
    const SetRun lruRun = runOneSet(lru, 3, "ABCADA");
    CHECK_EQ(fifoRun.outcomes, "mmmhmm");
    CHECK_EQ(fifoRun.evicted, "AB");
    CHECK_EQ(lruRun.outcomes, "mmmhmh");
    CHECK_EQ(lruRun.evicted, "B");
}

// LRU does not always win: A B A C B on 2 lines.
TEST(fifo_beats_lru_on_two_lines) {
    FifoPolicy fifo;
    LruPolicy lru;
    const SetRun fifoRun = runOneSet(fifo, 2, "ABACB");
    const SetRun lruRun = runOneSet(lru, 2, "ABACB");
    CHECK_EQ(fifoRun.outcomes, "mmhmh");
    CHECK_EQ(lruRun.outcomes, "mmhmm");
    CHECK_EQ(fifoRun.evicted, "A");
    CHECK_EQ(lruRun.evicted, "BA");
}

TEST(only_lru_restamps_on_a_hit) {
    FifoPolicy fifo;
    LruPolicy lru;
    std::vector<CacheLine> fifoSet(2), lruSet(2);
    for (CacheLine& line : fifoSet) fifo.onLoad(line);
    for (CacheLine& line : lruSet) lru.onLoad(line);
    fifo.onHit(fifoSet[0]);
    lru.onHit(lruSet[0]);
    CHECK_EQ(fifo.chooseVictim(fifoSet), 0);  // loaded first
    CHECK_EQ(lru.chooseVictim(lruSet), 1);    // used least recently
    CHECK_EQ(lru.chooseVictim(lruSet), 1);    // asking again does not change the answer
}

// ---- Cache ----

TEST(first_access_misses_second_hits) {
    Cache cache = makeCache(PolicyKind::Fifo);
    const AccessResult first = cache.access(MemRequest::read(0x1A2E));
    CHECK(!first.hit);
    CHECK_EQ(first.setIndex, 3);
    CHECK_EQ(first.tag, 0x1A2);
    CHECK_EQ(first.offset, 2);
    CHECK(!first.evictedTag);

    const AccessResult second = cache.access(MemRequest::read(0x1A2E));
    CHECK(second.hit);
    CHECK_EQ(second.way, first.way);
    CHECK(cache.access(MemRequest::read(0x1A2C)).hit);  // a neighbor in the same block

    CHECK_EQ(cache.stats().accesses, 3);
    CHECK_EQ(cache.stats().hits, 2);
    CHECK_EQ(cache.stats().misses, 1);
    CHECK_EQ(cache.policyName(), "FIFO");
}

TEST(miss_loads_the_whole_block_from_memory) {
    Cache cache = makeCache(PolicyKind::Fifo);
    const AccessResult result = cache.access(MemRequest::read(0x1A2E));
    CHECK_EQ(result.value, 0x2E);
    const CacheLine& line = cache.set(3)[result.way];
    CHECK(line.valid);
    CHECK(!line.dirty);
    CHECK_EQ(line.tag, 0x1A2);
    CHECK_EQ(line.data, (std::vector<std::uint8_t>{0x2C, 0x2D, 0x2E, 0x2F}));
}

TEST(write_changes_cached_byte_and_marks_line_dirty) {
    Cache cache = makeCache(PolicyKind::Fifo);
    const AccessResult write = cache.access(MemRequest::write(0x1A2E, 0x7F));
    CHECK(!write.hit);  // write-allocate: the miss loads the block, then writes into it
    CHECK_EQ(write.value, 0x7F);
    CHECK(cache.set(3)[write.way].dirty);
    CHECK_EQ(cache.access(MemRequest::read(0x1A2E)).value, 0x7F);
    CHECK_EQ(cache.memory().readByte(0x1A2E), 0x2E);  // write-back: memory waits for the eviction
}

TEST(fills_free_lines_before_evicting) {
    Cache cache = makeCache(PolicyKind::Fifo);
    std::vector<std::size_t> ways;
    for (Address address : {A, B, C, D}) ways.push_back(cache.access(MemRequest::read(address)).way);
    CHECK_EQ(ways, (std::vector<std::size_t>{0, 1, 2, 3}));
    CHECK_EQ(cache.stats().evictions, 0);
}

// The design plan's worked example, grown by one block to fit a real 4-way set: A B C D A E A.
TEST(fifo_evicts_the_block_loaded_first) {
    Cache cache = makeCache(PolicyKind::Fifo);
    CHECK_EQ(readAll(cache, {A, B, C, D, A}), "mmmmh");
    CHECK_EQ(cache.nextVictim(0).value_or(99), 0);  // A's line
    CHECK_EQ(cache.access(MemRequest::read(E)).evictedTag.value_or(999), cache.config().split(A).tag);

    const AccessResult a = cache.access(MemRequest::read(A));
    CHECK(!a.hit);
    CHECK_EQ(a.evictedTag.value_or(999), cache.config().split(B).tag);
}

TEST(lru_evicts_the_block_used_least_recently) {
    Cache cache = makeCache(PolicyKind::Lru);
    CHECK_EQ(readAll(cache, {A, B, C, D, A}), "mmmmh");
    CHECK_EQ(cache.nextVictim(0).value_or(99), 1);  // B's line
    CHECK_EQ(cache.access(MemRequest::read(E)).evictedTag.value_or(999), cache.config().split(B).tag);
    CHECK(cache.access(MemRequest::read(A)).hit);
}

TEST(next_victim_is_empty_until_the_set_is_full) {
    Cache cache = makeCache(PolicyKind::Fifo);
    readAll(cache, {A, B, C});
    CHECK(!cache.nextVictim(0));
    cache.access(MemRequest::read(D));
    CHECK(cache.nextVictim(0).has_value());
}

TEST(evicting_a_dirty_block_writes_it_back) {
    Cache cache = makeCache(PolicyKind::Fifo, configWith(8, 4, 2));  // one set of 2 lines
    cache.access(MemRequest::write(0x01, 0x7F));  // block 0x00 is now dirty
    cache.access(MemRequest::read(0x04));

    const AccessResult eviction = cache.access(MemRequest::read(0x08));  // set full: block 0x00 goes
    CHECK(eviction.evictedTag.has_value());
    CHECK(eviction.wroteBack);
    CHECK_EQ(cache.memory().readByte(0x01), 0x7F);

    const AccessResult clean = cache.access(MemRequest::read(0x0C));  // block 0x04 was never written
    CHECK(clean.evictedTag.has_value());
    CHECK(!clean.wroteBack);
    CHECK_EQ(cache.stats().evictions, 2);
    CHECK_EQ(cache.stats().writeBacks, 1);

    const AccessResult reload = cache.access(MemRequest::read(0x01));  // comes back from memory
    CHECK(!reload.hit);
    CHECK_EQ(reload.value, 0x7F);
}

TEST(rejects_bad_addresses_configs_and_policies) {
    Cache cache = makeCache(PolicyKind::Fifo);
    CHECK_THROWS(cache.access(MemRequest::read(0x10000)), std::out_of_range);
    CHECK_EQ(cache.stats().accesses, 0);
    CHECK_THROWS(makeCache(PolicyKind::Fifo, configWith(64, 3, 4)), std::invalid_argument);
    CHECK_THROWS(Cache(CacheConfig{}, nullptr), std::invalid_argument);
}

// A policy that names a line outside the set must be caught, not allowed to write past it.
TEST(rejects_a_victim_outside_the_set) {
    class BrokenPolicy : public ReplacementPolicy {
    public:
        std::string name() const override { return "BROKEN"; }
        void onLoad(CacheLine&) override {}
        void onHit(CacheLine&) override {}
        std::size_t chooseVictim(const std::vector<CacheLine>& set) const override { return set.size(); }
    };
    Cache cache(configWith(8, 4, 2), std::make_unique<BrokenPolicy>());
    readAll(cache, {0x00, 0x04});
    CHECK_THROWS(cache.access(MemRequest::read(0x08)), std::logic_error);
    CHECK_EQ(cache.stats().evictions, 0);
}
