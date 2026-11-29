// TraceReader and TraceGenerator.
#include "TestFramework.h"

#include "core/Trace.h"

#include <map>
#include <set>
#include <sstream>

using testing::contains;

namespace {

std::vector<MemRequest> parseText(const std::string& text, unsigned addressBits = 32) {
    std::istringstream in(text);
    return TraceReader::parse(in, "test.trace", addressBits);
}

// The line number a malformed trace reports, or 0 if it parses.
std::size_t errorLine(const std::string& text, unsigned addressBits = 32) {
    try {
        parseText(text, addressBits);
    } catch (const TraceError& error) {
        return error.line();
    }
    return 0;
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
    CHECK_EQ(errorLine(text), 4);
    CHECK(contains(testing::thrownMessage([&] { parseText(text); }), "test.trace:4:"));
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
    CHECK_EQ(TraceReader::load(dir + "/example.trace", 16).size(), 3);
    CHECK_EQ(TraceReader::load(dir + "/lru-wins.trace", 16).size(), 7);
    CHECK_EQ(TraceReader::load(dir + "/fifo-wins.trace", 16).size(), 9);
    CHECK_EQ(TraceReader::load(dir + "/write-back.trace", 16).size(), 7);
    CHECK_THROWS(TraceReader::load("no/such/file.trace", 16), std::runtime_error);
    CHECK_THROWS(TraceReader::load(dir, 16), std::runtime_error);  // a folder
}

// Some Windows editors add a byte order mark; Windows PowerShell's > writes UTF-16.
TEST(handles_windows_text_encodings) {
    CHECK_EQ(parseText("\xEF\xBB\xBFR 0x10\nR 0x20\n").size(), 2);
    const std::string utf16("\xFF\xFER\0 \0001\0\n\0", 10);
    CHECK_EQ(errorLine(utf16), 1);
    CHECK(contains(testing::thrownMessage([&] { parseText(utf16); }), "UTF-8"));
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
