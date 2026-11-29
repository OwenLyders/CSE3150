#pragma once

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

// The small value types the whole simulator shares, and a few text helpers.

using Address = std::uint32_t;  // wide enough for any address width CacheConfig allows

enum class Op { Read, Write };

// One entry in a trace: read one byte, or write one byte.
struct MemRequest {
    Op op = Op::Read;
    Address address = 0;
    std::uint8_t value = 0;  // the byte to store; ignored for reads

    static MemRequest read(Address address) { return {Op::Read, address, 0}; }
    static MemRequest write(Address address, std::uint8_t value) { return {Op::Write, address, value}; }
};

inline bool operator==(const MemRequest& a, const MemRequest& b) {
    return a.op == b.op && a.address == b.address && a.value == b.value;
}
inline bool operator!=(const MemRequest& a, const MemRequest& b) { return !(a == b); }

// The request in trace-file syntax: "R 0x1A2E" or "W 0x1A30 0x7F".
std::string toString(const MemRequest& request);
std::ostream& operator<<(std::ostream& out, const MemRequest& request);

// One line (way) in a set.
struct CacheLine {
    bool valid = false;
    bool dirty = false;              // written since it was loaded, so eviction must write it back
    std::uint32_t tag = 0;
    std::uint64_t stamp = 0;         // set by the replacement policy; the smallest stamp is evicted
    std::vector<std::uint8_t> data;  // the block's bytes
};

// What one request did in one cache.
struct AccessResult {
    bool hit = false;
    std::size_t setIndex = 0;
    std::size_t way = 0;                      // the line that was hit or filled
    std::uint32_t tag = 0;
    std::size_t offset = 0;
    std::uint8_t value = 0;                   // the byte read, or the byte written
    std::optional<std::uint32_t> evictedTag;  // set when the miss pushed out a valid block
    bool wroteBack = false;                   // that block was dirty and went back to memory
};

// Running counters for one cache.
struct CacheStats {
    std::size_t accesses = 0;
    std::size_t hits = 0;
    std::size_t misses = 0;
    std::size_t evictions = 0;   // misses that pushed out a valid block
    std::size_t writeBacks = 0;  // evictions of dirty blocks

    double hitRate() const {
        return accesses == 0 ? 0.0 : static_cast<double>(hits) / static_cast<double>(accesses);
    }
};

// Upper-case hex, zero-padded to at least minDigits: hexDigits(0x2E, 4) == "002E".
std::string hexDigits(std::uint64_t value, int minDigits = 1);
// The same with a 0x prefix: hex(0x1A2E, 4) == "0x1A2E".
std::string hex(std::uint64_t value, int minDigits = 1);
// How many hex digits a field `bits` wide needs (at least 1): hexWidth(12) == 3.
int hexWidth(unsigned bits);
// The low `bits` bits, most significant first: binary(5, 4) == "0101".
std::string binary(std::uint64_t value, unsigned bits);
// A ratio as a percentage: percent(1.0 / 3) == "33.3%".
std::string percent(double ratio);
// Parses "0x1A2E" or "6702". Nothing for anything else: signs, spaces, empty, over 64 bits.
std::optional<std::uint64_t> parseNumber(const std::string& text);
