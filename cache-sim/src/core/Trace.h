#pragma once

#include "core/Cache.h"
#include "core/Types.h"

#include <iosfwd>
#include <stdexcept>

// A malformed trace line. what() reads "<file>:<line>: <problem>".
class TraceError : public std::runtime_error {
public:
    TraceError(const std::string& source, std::size_t line, const std::string& problem);
    std::size_t line() const { return line_; }

private:
    std::size_t line_;
};

// Reads trace files: one request per line, "R <address>" or "W <address> <byte>". Numbers
// are hex with a 0x prefix, or decimal. Blank lines are skipped and # starts a comment.
// The file must be ASCII or UTF-8.
class TraceReader {
public:
    // Throws std::runtime_error if the file cannot be read, and TraceError for the first
    // malformed line, including an address wider than `addressBits` bits.
    static std::vector<MemRequest> load(const std::string& path, unsigned addressBits);
    static std::vector<MemRequest> parse(std::istream& in, const std::string& sourceName, unsigned addressBits);
};

// A trace plus the name and one-line description that menus and reports show.
struct NamedTrace {
    std::string name;  // what --builtin takes, e.g. "hot-cold"
    std::string description;
    std::vector<MemRequest> requests;
};

// Builds the five synthetic traces from the design plan. Each is sized from the cache config,
// so it behaves the same whatever settings are chosen, and stays inside main memory. The
// random ones use a fixed seed, so every run and every platform gets the same trace.
class TraceGenerator {
public:
    explicit TraceGenerator(const CacheConfig& config, std::uint32_t seed = 3150);

    // Reads addresses 0, 1, 2, ... for twice the cache size.
    std::vector<MemRequest> sequential() const;
    // Loops 8 times over exactly as many blocks as the cache holds.
    std::vector<MemRequest> smallLoop() const;
    // Loops 16 times over associativity + 1 blocks that all map to set 0.
    std::vector<MemRequest> oversizedLoop() const;
    // Hot blocks (half the cache) get 3 of every 4 requests, a quarter of those writes. The
    // rest read cold blocks, each used once. 25 requests per hot block, 200 to 20,000 in all.
    std::vector<MemRequest> hotCold() const;
    // Uniform random addresses over 4x the cache size, a quarter of them writes.
    // 12 requests per cache block, 200 to 20,000 in all.
    std::vector<MemRequest> random() const;

    // All five, in the order the GUI's T key cycles through them.
    std::vector<NamedTrace> builtins() const;
    static std::vector<std::string> builtinNames();

private:
    CacheConfig config_;
    std::uint32_t seed_;
};
