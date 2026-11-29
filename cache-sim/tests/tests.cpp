// Unit tests for the core, with a tiny test framework so they need only the standard library.
//
//   TEST(first_access_misses) {
//       CHECK(!result.hit);
//       CHECK_EQ(cache.stats().misses, 1);
//   }
//
// A failed check is recorded and the test keeps going, so one run reports every broken check.

#include "core/Simulator.h"

#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <type_traits>

namespace testing {

struct TestCase {
    const char* name;
    void (*run)();
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

inline std::vector<std::string>& failures() {
    static std::vector<std::string> messages;  // of the test that is running
    return messages;
}

inline void fail(int line, const std::string& message) {
    failures().push_back("line " + std::to_string(line) + ": " + message);
}

struct Registrar {
    Registrar(const char* name, void (*run)()) { registry().push_back({name, run}); }
};

// A value as text, for failure messages. A uint8_t would otherwise print as a character.
template <typename T>
std::string show(const T& value) {
    std::ostringstream out;
    if constexpr (std::is_integral_v<T>) out << static_cast<long long>(value);
    else out << value;
    return out.str();
}

template <typename T>
std::string show(const std::vector<T>& values) {
    std::string text = "{";
    for (const T& value : values) text += (text.size() > 1 ? ", " : "") + show(value);
    return text + "}";
}

// Integers are compared as long long, so CHECK_EQ(stats.hits, 2) can compare a size_t with
// an int without a signed/unsigned warning.
template <typename A, typename B>
void checkEqual(const A& actual, const B& expected, const char* text, int line) {
    bool same;
    if constexpr (std::is_integral_v<A> && std::is_integral_v<B>) {
        same = static_cast<long long>(actual) == static_cast<long long>(expected);
    } else {
        same = actual == expected;
    }
    if (!same) fail(line, std::string(text) + ": got " + show(actual) + ", expected " + show(expected));
}

// what() of the std::exception f throws, or "" if it throws nothing.
template <typename F>
std::string thrownMessage(F&& f) {
    try {
        f();
    } catch (const std::exception& error) {
        return error.what();
    }
    return "";
}

inline bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

}  // namespace testing

#define TEST(name)                                                    \
    static void name();                                               \
    static const ::testing::Registrar name##_registrar(#name, &name); \
    static void name()

#define CHECK(condition) ((condition) ? void() : ::testing::fail(__LINE__, "CHECK(" #condition ")"))

#define CHECK_EQ(actual, expected) \
    ::testing::checkEqual((actual), (expected), "CHECK_EQ(" #actual ", " #expected ")", __LINE__)

// Any other exception type escapes and is reported by main().
#define CHECK_THROWS(expression, ExceptionType)                                              \
    try {                                                                                    \
        (void)(expression);                                                                  \
        ::testing::fail(__LINE__, "CHECK_THROWS(" #expression ", " #ExceptionType ")");       \
    } catch (const ExceptionType&) {                                                         \
    }

using testing::contains;

// ======== Cache ========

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

TEST(text_helpers) {
    CHECK_EQ(hex(0x2E, 4), "0x002E");
    CHECK_EQ(hexDigits(0xABCDE, 2), "ABCDE");  // never truncates
    CHECK_EQ(hexWidth(13), 4);
    CHECK_EQ(binary(0x1A2E, 16), "0001101000101110");
    CHECK_EQ(percent(1.0 / 3.0), "33.3%");
    CHECK_EQ(toString(MemRequest::read(0x10)), "R 0x0010");
    CHECK_EQ(toString(MemRequest::write(0x1A30, 0x7F)), "W 0x1A30 0x7F");
    CHECK(MemRequest::read(0x10) != MemRequest::write(0x10, 0));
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

// Memory must be at least twice the cache, or the loop traces can't cause evictions.
TEST(rejects_address_width_cache_size_and_memory_out_of_range) {
    CHECK_THROWS(configWith(64, 4, 4, 0).validate(), std::invalid_argument);
    CHECK_THROWS(configWith(64, 4, 4, 25).validate(), std::invalid_argument);
    CHECK_THROWS(configWith(131072, 4, 4, 24).validate(), std::invalid_argument);
    CHECK_THROWS(configWith(64, 4, 4, 6).validate(), std::invalid_argument);  // 64-byte memory
    configWith(64, 4, 4, 7).validate();      // 128 bytes is enough
    configWith(65536, 4, 4, 17).validate();  // the largest cache allowed
}

TEST(memory_starts_as_low_byte_of_each_address_and_checks_its_range) {
    MainMemory memory(256);
    CHECK_EQ(memory.readBlock(0x2C, 4), (std::vector<std::uint8_t>{0x2C, 0x2D, 0x2E, 0x2F}));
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

// ---- Cache ----

TEST(first_access_misses_second_hits) {
    Cache cache = makeCache(PolicyKind::Fifo);
    const AccessResult first = cache.access(MemRequest::read(0x1A2E));
    CHECK(!first.hit);
    CHECK_EQ(first.setIndex, 3);
    CHECK_EQ(first.tag, 0x1A2);
    CHECK_EQ(first.offset, 2);
    CHECK(!first.evictedTag);
    CHECK_EQ(first.value, 0x2E);
    CHECK_EQ(cache.set(3)[first.way].data, (std::vector<std::uint8_t>{0x2C, 0x2D, 0x2E, 0x2F}));  // the whole block

    const AccessResult second = cache.access(MemRequest::read(0x1A2E));
    CHECK(second.hit);
    CHECK_EQ(second.way, first.way);
    CHECK(cache.access(MemRequest::read(0x1A2C)).hit);  // a neighbor in the same block

    CHECK_EQ(cache.stats().accesses, 3);
    CHECK_EQ(cache.stats().hits, 2);
    CHECK_EQ(cache.stats().misses, 1);
    CHECK_EQ(cache.policyName(), "FIFO");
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
    CHECK(cache.nextVictim(0).has_value());  // only once the set is full
    CHECK(!cache.nextVictim(1));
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

// ======== Traces ========

namespace {

std::vector<MemRequest> parseText(const std::string& text, unsigned addressBits = 32) {
    std::istringstream in(text);
    return TraceReader::parse(in, "test.trace", addressBits);
}

// The line number a malformed trace reports, or 0 if it parses.
int errorLine(const std::string& text, unsigned addressBits = 32) {
    const std::string message = testing::thrownMessage([&] { parseText(text, addressBits); });
    return message.empty() ? 0 : std::stoi(message.substr(message.find(':') + 1));
}

CacheStats runThrough(PolicyKind kind, const CacheConfig& config, const std::vector<MemRequest>& trace) {
    Cache cache(config, makePolicy(kind));
    for (const MemRequest& request : trace) cache.access(request);
    return cache.stats();
}

const PolicyKind kBothPolicies[] = {PolicyKind::Fifo, PolicyKind::Lru};

}  // namespace

// ---- TraceReader ----

TEST(parses_the_design_plan_example) {
    const std::vector<MemRequest> expected{MemRequest::read(0x1A2E), MemRequest::write(0x1A30, 0x7F),
                                           MemRequest::read(0x1A2E)};
    CHECK_EQ(parseText("# R <address>   or   W <address> <byte>\nR 0x1A2E\nW 0x1A30 0x7F\nR 0x1A2E\n"), expected);
}

TEST(skips_blank_lines_and_comments) {
    const std::vector<MemRequest> expected{MemRequest::read(0x10), MemRequest::write(0x20, 5)};
    CHECK_EQ(parseText("\n   \n# a comment\n   # indented\nR 0x10   # after a request\n\t\nW 0x20 5\n"), expected);
    CHECK(parseText("").empty());
    CHECK(parseText("# only comments\n\n").empty());
}

TEST(accepts_lowercase_decimal_and_windows_line_endings) {
    const std::vector<MemRequest> expected{MemRequest::read(16), MemRequest::write(0x1A, 255)};
    CHECK_EQ(parseText("r 16\r\nw 0x1a 255"), expected);  // and no final newline
}

TEST(bad_line_reports_its_line_number) {
    const std::string text = "R 0x10\n# comment\n\nX 0x20\nR 0x30\n";
    CHECK(contains(testing::thrownMessage([&] { parseText(text); }), "test.trace:4: expected R or W"));
}

TEST(rejects_missing_and_extra_fields) {
    CHECK_EQ(errorLine("R\n"), 1);
    CHECK_EQ(errorLine("W 0x10\n"), 1);
    CHECK_EQ(errorLine("R 0x10 0x20\n"), 1);
    CHECK_EQ(errorLine("R 0x10\nW 0x10 0x20 0x30\n"), 2);
}

TEST(rejects_bad_numbers) {
    CHECK_EQ(errorLine("R 0xZZ\n"), 1);
    CHECK_EQ(errorLine("R -5\n"), 1);
    CHECK_EQ(errorLine("W 0x10 256\n"), 1);                // a byte is at most 0xFF
    CHECK_EQ(errorLine("R 0x100000000\n"), 1);             // more than 32 bits
    CHECK_EQ(errorLine("R 0xFFFF\nR 0x10000\n", 16), 2);   // wider than the address width
}

TEST(loads_every_sample_trace) {
    const std::string dir = CACHESIM_TRACE_DIR;
    CHECK_EQ(TraceReader::load(dir + "/lru-wins.trace", 16).size(), 7);
    CHECK_EQ(TraceReader::load(dir + "/fifo-wins.trace", 16).size(), 9);
    CHECK_EQ(TraceReader::load(dir + "/write-back.trace", 16).size(), 7);
    CHECK_THROWS(TraceReader::load("no/such/file.trace", 16), std::runtime_error);
}

// ---- TraceGenerator ----

TEST(sequential_misses_once_per_block) {
    const CacheConfig config;
    const std::vector<MemRequest> trace = TraceGenerator(config).sequential();
    CHECK_EQ(trace.size(), 2 * config.cacheSize);
    for (std::size_t i = 0; i < trace.size(); ++i) CHECK(trace[i] == MemRequest::read(static_cast<Address>(i)));
    for (PolicyKind kind : kBothPolicies) {
        CHECK_EQ(runThrough(kind, config, trace).misses, trace.size() / config.blockSize);
    }
}

TEST(small_loop_misses_only_while_warming_up) {
    const CacheConfig config;
    for (PolicyKind kind : kBothPolicies) {
        const CacheStats stats = runThrough(kind, config, TraceGenerator(config).smallLoop());
        CHECK_EQ(stats.misses, config.numBlocks());
        CHECK_EQ(stats.evictions, 0);
    }
}

TEST(oversized_loop_uses_one_more_block_than_a_set_holds) {
    for (std::size_t ways : {1u, 2u, 4u}) {
        CacheConfig config;
        config.associativity = ways;
        const std::vector<MemRequest> trace = TraceGenerator(config).oversizedLoop();
        std::set<std::size_t> blocks, sets;
        for (const MemRequest& request : trace) {
            blocks.insert(request.address / config.blockSize);
            sets.insert(config.split(request.address).index);
        }
        CHECK_EQ(blocks.size(), ways + 1);
        CHECK_EQ(sets.size(), 1);
        for (PolicyKind kind : kBothPolicies) CHECK_EQ(runThrough(kind, config, trace).hits, 0);
    }
}

TEST(hot_cold_reuses_hot_blocks_and_reads_cold_blocks_once) {
    const CacheConfig config;
    const std::vector<MemRequest> trace = TraceGenerator(config).hotCold();
    const std::size_t hotBlocks = config.numSets() * (config.associativity / 2);
    std::map<std::size_t, std::size_t> usesPerBlock;
    std::size_t writes = 0;
    for (const MemRequest& request : trace) {
        ++usesPerBlock[request.address / config.blockSize];
        if (request.op == Op::Write) ++writes;
    }
    std::size_t hotRequests = 0;
    for (const auto& [block, uses] : usesPerBlock) {
        if (block < hotBlocks) hotRequests += uses;
        else CHECK_EQ(uses, 1);
    }
    CHECK(hotRequests > trace.size() / 2);
    CHECK(writes > 0);
}

TEST(random_stays_within_four_times_the_cache_and_writes) {
    const CacheConfig config;
    std::size_t writes = 0;
    for (const MemRequest& request : TraceGenerator(config).random()) {
        CHECK(request.address < 4 * config.cacheSize);
        if (request.op == Op::Write) ++writes;
    }
    CHECK(writes > 0);
}

TEST(same_seed_gives_the_same_trace) {
    const CacheConfig config;
    CHECK(TraceGenerator(config, 7).random() == TraceGenerator(config, 7).random());
    CHECK(TraceGenerator(config, 7).hotCold() == TraceGenerator(config, 7).hotCold());
    CHECK(TraceGenerator(config, 7).random() != TraceGenerator(config, 8).random());
}

// The smallest memory allowed (twice the cache) must not change what the traces do.
TEST(builtins_keep_their_shape_in_the_smallest_memory) {
    CacheConfig config;
    config.addressBits = 7;  // 128 bytes of memory behind a 64-byte cache
    const TraceGenerator generator(config);
    for (const NamedTrace& trace : generator.builtins()) {
        for (const MemRequest& request : trace.requests) CHECK(request.address < config.memorySize());
    }
    for (PolicyKind kind : kBothPolicies) {
        CHECK_EQ(runThrough(kind, config, generator.oversizedLoop()).hits, 0);
        CHECK_EQ(runThrough(kind, config, generator.sequential()).misses, 2 * config.numBlocks());
    }

    // Cold blocks never land on hot blocks, even when memory is too small to use each one
    // only once. The same seed makes the same hot/cold choices whatever the memory size, so
    // a roomy memory shows which requests are the cold ones.
    CacheConfig roomy = config;
    roomy.addressBits = 16;
    const std::size_t hotBlocks = config.numSets() * (config.associativity / 2);
    const std::vector<MemRequest> small = generator.hotCold();
    const std::vector<MemRequest> large = TraceGenerator(roomy).hotCold();
    CHECK_EQ(small.size(), large.size());
    for (std::size_t i = 0; i < small.size() && i < large.size(); ++i) {
        const bool cold = large[i].address / config.blockSize >= hotBlocks;
        if (cold) CHECK(small[i].address / config.blockSize >= hotBlocks);
    }
}

// 25 requests per hot block and 12 per cache block, at least 200 and at most 20,000.
TEST(hot_cold_and_random_grow_with_the_cache) {
    CacheConfig config;
    CHECK_EQ(TraceGenerator(config).hotCold().size(), 200);
    CHECK_EQ(TraceGenerator(config).random().size(), 200);

    config.cacheSize = 1024;  // 256 blocks, 128 of them hot
    CHECK_EQ(TraceGenerator(config).hotCold().size(), 25 * 128);
    CHECK_EQ(TraceGenerator(config).random().size(), 12 * 256);

    config.cacheSize = 65536;
    config.addressBits = 17;  // memory must be at least twice the cache
    CHECK_EQ(TraceGenerator(config).hotCold().size(), 20000);
    CHECK_EQ(TraceGenerator(config).random().size(), 20000);
}

TEST(builtins_are_the_five_from_the_design_plan) {
    const std::vector<std::string> expected{"sequential", "small-loop", "oversized-loop", "hot-cold", "random"};
    CHECK_EQ(TraceGenerator::builtinNames(), expected);
    const TraceGenerator generator{CacheConfig{}};
    const std::vector<NamedTrace> traces = generator.builtins();
    CHECK_EQ(traces.size(), 5);
    CHECK(traces[3].requests == generator.hotCold());
    for (const NamedTrace& trace : traces) CHECK(!trace.description.empty() && !trace.requests.empty());
}

// ======== Simulator and options ========

namespace {

std::vector<MemRequest> reads(const std::vector<Address>& addresses) {
    std::vector<MemRequest> trace;
    for (Address address : addresses) trace.push_back(MemRequest::read(address));
    return trace;
}

std::vector<MemRequest> sampleTrace(const std::string& name) {
    return TraceReader::load(std::string(CACHESIM_TRACE_DIR) + "/" + name, 16);
}

std::string errorFor(const std::vector<std::string>& args) {
    return testing::thrownMessage([&] { parseOptions(args); });
}

}  // namespace

// ---- Simulator ----

TEST(runs_fifo_then_lru_by_default) {
    const Simulator sim(CacheConfig{}, reads({0x10}));
    CHECK_EQ(sim.cacheCount(), 2);
    CHECK_EQ(sim.cache(0).policyName(), "FIFO");
    CHECK_EQ(sim.cache(1).policyName(), "LRU");

    Simulator lruOnly(CacheConfig{}, reads({0x10}), {PolicyKind::Lru});
    CHECK_EQ(lruOnly.step().size(), 1);
}

TEST(step_sends_the_same_request_to_every_cache) {
    Simulator sim(CacheConfig{}, reads({0x1A2E, 0x1A2E}));
    const std::vector<AccessResult> first = sim.step();
    CHECK_EQ(first.size(), 2);
    CHECK(!first[0].hit);
    CHECK(!first[1].hit);
    CHECK_EQ(first[0].setIndex, 3);
    CHECK_EQ(first[1].setIndex, 3);
    CHECK_EQ(sim.position(), 1);
    CHECK(!sim.finished());

    const std::vector<AccessResult> second = sim.step();
    CHECK(second[0].hit);
    CHECK(second[1].hit);
    CHECK(sim.finished());
    CHECK_EQ(sim.history().size(), 2);  // history keeps every step
    CHECK(!sim.history()[0][1].hit);
    CHECK(sim.history()[1][1].hit);
}

// The sample traces state their expected results in comments; check that those are true.
TEST(lru_wins_sample_trace) {
    Simulator sim(CacheConfig{}, sampleTrace("lru-wins.trace"));
    sim.run();
    CHECK_EQ(sim.cache(0).stats().hits, 1);  // FIFO
    CHECK_EQ(sim.cache(1).stats().hits, 2);  // LRU
}

TEST(fifo_wins_sample_trace) {
    Simulator sim(CacheConfig{}, sampleTrace("fifo-wins.trace"));
    sim.run();
    CHECK_EQ(sim.cache(0).stats().hits, 4);  // FIFO
    CHECK_EQ(sim.cache(1).stats().hits, 1);  // LRU
}

TEST(write_back_sample_trace) {
    Simulator sim(CacheConfig{}, sampleTrace("write-back.trace"));
    sim.run();
    for (std::size_t c = 0; c < sim.cacheCount(); ++c) {
        CHECK_EQ(sim.cache(c).stats().writeBacks, 1);
        CHECK_EQ(sim.cache(c).memory().readByte(0x0001), 0x7F);
        CHECK_EQ(sim.history().back()[c].value, 0x7F);
    }
}

// From the design plan: hits plus misses equals accesses after every trace.
TEST(counters_add_up_on_every_builtin_trace) {
    const CacheConfig config;
    for (const NamedTrace& trace : TraceGenerator(config).builtins()) {
        Simulator sim(config, trace.requests);
        sim.run();
        for (std::size_t c = 0; c < sim.cacheCount(); ++c) {
            const CacheStats& stats = sim.cache(c).stats();
            CHECK_EQ(stats.accesses, trace.requests.size());
            CHECK_EQ(stats.hits + stats.misses, stats.accesses);
            CHECK(stats.evictions <= stats.misses);
            CHECK(stats.writeBacks <= stats.evictions);
        }
    }
}

// With 1 way a block has only one possible line, so the policy never gets a choice.
TEST(direct_mapped_fifo_and_lru_are_identical) {
    CacheConfig config;
    config.associativity = 1;
    Simulator sim(config, TraceGenerator(config).random());
    sim.run();
    for (const std::vector<AccessResult>& step : sim.history()) {
        CHECK_EQ(step[0].hit, step[1].hit);
        CHECK_EQ(step[0].way, step[1].way);
        CHECK(step[0].evictedTag == step[1].evictedTag);
    }
    CHECK_EQ(sim.cache(0).stats().hits, sim.cache(1).stats().hits);
    CHECK_EQ(sim.cache(0).stats().writeBacks, sim.cache(1).stats().writeBacks);
}

// One policy's write-backs must never change what the other policy loads.
TEST(each_cache_has_its_own_memory) {
    CacheConfig config;  // a single set of 2 lines
    config.cacheSize = 8;
    config.associativity = 2;
    // A B A C: FIFO evicts the dirty A, LRU evicts the clean B.
    const std::vector<MemRequest> trace{MemRequest::write(0x00, 0x7F), MemRequest::read(0x04),
                                        MemRequest::read(0x00), MemRequest::read(0x08)};
    Simulator sim(config, trace);
    sim.run();
    CHECK(sim.history()[3][0].wroteBack);
    CHECK(!sim.history()[3][1].wroteBack);
    CHECK_EQ(sim.cache(0).memory().readByte(0x00), 0x7F);
    CHECK_EQ(sim.cache(1).memory().readByte(0x00), 0x00);
}

TEST(reset_starts_over_and_replays_identically) {
    const CacheConfig config;
    Simulator sim(config, TraceGenerator(config).hotCold());
    sim.run();
    const CacheStats fifoBefore = sim.cache(0).stats();
    const CacheStats lruBefore = sim.cache(1).stats();

    sim.reset();
    CHECK_EQ(sim.position(), 0);
    CHECK(sim.history().empty());
    CHECK_EQ(sim.cache(0).stats().accesses, 0);
    for (std::size_t s = 0; s < sim.cache(0).numSets(); ++s) {
        for (const CacheLine& line : sim.cache(0).set(s)) CHECK(!line.valid);
    }

    sim.run();
    CHECK_EQ(sim.cache(0).stats().hits, fifoBefore.hits);
    CHECK_EQ(sim.cache(1).stats().hits, lruBefore.hits);
    CHECK_EQ(sim.cache(0).stats().writeBacks, fifoBefore.writeBacks);
    CHECK_EQ(sim.cache(1).stats().writeBacks, lruBefore.writeBacks);
}

TEST(step_after_the_end_throws) {
    Simulator sim(CacheConfig{}, reads({0x10}));
    sim.step();
    CHECK(sim.finished());
    CHECK_THROWS(sim.step(), std::logic_error);
    CHECK(Simulator(CacheConfig{}, {}).finished());  // an empty trace
}

TEST(rejects_bad_requests_configs_and_policy_lists) {
    const std::string message =
        testing::thrownMessage([] { (void)Simulator(CacheConfig{}, reads({0x10, 0x10000})); });
    CHECK(contains(message, "request 2"));

    CacheConfig bad;
    bad.associativity = 3;
    CHECK_THROWS(Simulator(bad, reads({0x10})), std::invalid_argument);
    CHECK_THROWS(Simulator(CacheConfig{}, reads({0x10}), {}), std::invalid_argument);
}

// ---- Options ----

TEST(no_flags_gives_design_plan_defaults) {
    const Options options = parseOptions({});
    CHECK_EQ(options.config.cacheSize, 64);
    CHECK_EQ(options.config.blockSize, 4);
    CHECK_EQ(options.config.associativity, 4);
    CHECK_EQ(options.config.addressBits, 16);
    CHECK(!options.traceFile && !options.builtin && !options.showHelp);
}

TEST(reads_cache_settings_and_the_trace_choice) {
    const Options options =
        parseOptions({"--cache", "128", "--block", "8", "--ways", "0x2", "--address-bits", "12"});
    CHECK_EQ(options.config.cacheSize, 128);
    CHECK_EQ(options.config.blockSize, 8);
    CHECK_EQ(options.config.associativity, 2);
    CHECK_EQ(options.config.addressBits, 12);
    CHECK_EQ(parseOptions({"--trace", "traces/lru-wins.trace"}).traceFile.value_or(""), "traces/lru-wins.trace");
    CHECK_EQ(parseOptions({"--builtin", "hot-cold"}).builtin.value_or(""), "hot-cold");
}

TEST(help_flag) {
    CHECK(parseOptions({"--help"}).showHelp);
    CHECK(parseOptions({"-h"}).showHelp);
    CHECK(contains(optionsHelp(), "--ways"));
}

TEST(rejects_unknown_flags_and_bad_values) {
    CHECK(contains(errorFor({"--cahce", "64"}), "--cahce"));
    CHECK(contains(errorFor({"--cache"}), "--cache"));  // no value
    CHECK(contains(errorFor({"--ways", "four"}), "four"));
    CHECK(contains(errorFor({"--cache", "-64"}), "-64"));
    CHECK(!errorFor({"--address-bits", "4294967312"}).empty());  // must not wrap around to 16
}

TEST(rejects_invalid_cache_settings) {
    CHECK(contains(errorFor({"--ways", "3"}), "power of two"));
    CHECK(contains(errorFor({"--block", "128"}), "larger than the cache"));
}

TEST(rejects_a_bad_trace_choice) {
    const std::string message = errorFor({"--builtin", "nope"});
    CHECK(contains(message, "nope"));
    CHECK(contains(message, "hot-cold"));  // lists the choices
    CHECK(!errorFor({"--trace", "a.trace", "--builtin", "random"}).empty());
}

int main() {
    int failed = 0;
    for (const testing::TestCase& test : testing::registry()) {
        testing::failures().clear();
        try {
            test.run();
        } catch (const std::exception& error) {
            testing::fail(0, std::string("unexpected exception: ") + error.what());
        }
        if (!testing::failures().empty()) ++failed;
        std::cout << (testing::failures().empty() ? "  pass  " : "  FAIL  ") << test.name << "\n";
        for (const std::string& failure : testing::failures()) std::cout << "        " << failure << "\n";
    }
    std::cout << testing::registry().size() - static_cast<std::size_t>(failed) << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
