#pragma once

#include <algorithm>
#include <cstdint>
#include <iosfwd>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

// The cache model: the value types everything shares, the replacement policies, the cache
// settings, main memory and the cache itself.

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

// Decides which line to evict when a set is full.
//
// The cache calls onLoad() after it puts a new block in a line, onHit() when a request finds
// its block already cached, and chooseVictim() when a miss finds every line in the set valid.
//
// FIFO and LRU both stamp lines and evict the smallest stamp; they differ only in whether a
// hit refreshes the stamp. A policy that works differently can keep its own state instead.
class ReplacementPolicy {
public:
    virtual ~ReplacementPolicy() = default;

    virtual std::string name() const = 0;
    virtual void onLoad(CacheLine& line) = 0;
    virtual void onHit(CacheLine& line) = 0;

    // Const because the GUI also calls it, to outline the next victim.
    virtual std::size_t chooseVictim(const std::vector<CacheLine>& set) const = 0;

protected:
    std::uint64_t nextStamp() { return ++clock_; }  // 1, 2, 3, ...

    static std::size_t lineWithSmallestStamp(const std::vector<CacheLine>& set) {
        std::size_t oldest = 0;
        for (std::size_t way = 1; way < set.size(); ++way) {
            if (set[way].stamp < set[oldest].stamp) oldest = way;
        }
        return oldest;
    }

private:
    std::uint64_t clock_ = 0;
};

// First in, first out: evicts the block loaded earliest. Hits don't count.
class FifoPolicy : public ReplacementPolicy {
public:
    std::string name() const override { return "FIFO"; }
    void onLoad(CacheLine& line) override { line.stamp = nextStamp(); }
    void onHit(CacheLine&) override {}
    std::size_t chooseVictim(const std::vector<CacheLine>& set) const override {
        return lineWithSmallestStamp(set);
    }
};

// Least recently used: FifoPolicy, except that a hit re-stamps the line.
class LruPolicy : public ReplacementPolicy {
public:
    std::string name() const override { return "LRU"; }
    void onLoad(CacheLine& line) override { line.stamp = nextStamp(); }
    void onHit(CacheLine& line) override { line.stamp = nextStamp(); }
    std::size_t chooseVictim(const std::vector<CacheLine>& set) const override {
        return lineWithSmallestStamp(set);
    }
};

// To add a policy: write a class like FifoPolicy, add a value here and a case below.
enum class PolicyKind { Fifo, Lru };

inline std::unique_ptr<ReplacementPolicy> makePolicy(PolicyKind kind) {
    switch (kind) {
        case PolicyKind::Fifo: return std::make_unique<FifoPolicy>();
        case PolicyKind::Lru: return std::make_unique<LruPolicy>();
    }
    throw std::invalid_argument("unknown policy kind");
}

// Where an address lands in the cache:  | tag | set index | offset |
struct AddressParts {
    std::uint32_t tag = 0;
    std::size_t index = 0;   // which set
    std::size_t offset = 0;  // which byte inside the block
};

// The four settings that define a cache, and the bit widths they imply.
//
// With the defaults the cache holds 16 blocks in 4 sets of 4, so an address is 12 tag bits,
// 2 index bits and 2 offset bits. Block size, cache size and associativity must be powers of
// two, and main memory must be at least twice the cache. Cache and Simulator call validate().
struct CacheConfig {
    unsigned addressBits = 16;      // main memory is 2^addressBits bytes
    std::size_t blockSize = 4;      // bytes per block
    std::size_t cacheSize = 64;     // total bytes of data the cache holds
    std::size_t associativity = 4;  // lines (ways) per set

    // Each cache copies main memory, so memory stops at 16 MiB. The built-in traces grow
    // with the cache, so the cache stops at 64 KiB.
    static constexpr unsigned kMaxAddressBits = 24;
    static constexpr std::size_t kMaxCacheSize = 64 * 1024;

    void validate() const;  // throws std::invalid_argument naming the first problem

    std::size_t memorySize() const { return std::size_t{1} << addressBits; }
    std::size_t numBlocks() const { return cacheSize / blockSize; }
    std::size_t numSets() const { return numBlocks() / associativity; }

    unsigned offsetBits() const;  // log2(blockSize)
    unsigned indexBits() const;   // log2(numSets)
    unsigned tagBits() const { return addressBits - indexBits() - offsetBits(); }

    AddressParts split(Address address) const;
    // The first byte of the block with this tag in this set: split() in reverse.
    Address blockAddress(std::uint32_t tag, std::size_t setIndex) const;

    // For example "64 B cache, 4 B blocks, 4-way set associative (4 sets x 4 ways)".
    std::string describe() const;
};

// Byte-addressed backing store for one cache. Every byte starts as the low 8 bits of its own
// address (0x1A2E holds 0x2E), so a loaded block shows where it came from. Reading or
// writing outside memory throws std::out_of_range.
class MainMemory {
public:
    explicit MainMemory(std::size_t size) : bytes_(size) {
        for (std::size_t i = 0; i < size; ++i) bytes_[i] = static_cast<std::uint8_t>(i);
    }
    std::size_t size() const { return bytes_.size(); }
    std::uint8_t readByte(Address address) const { return bytes_.at(address); }
    std::vector<std::uint8_t> readBlock(Address start, std::size_t length) const {
        (void)bytes_.at(start + length - 1);  // range check
        return {bytes_.begin() + start, bytes_.begin() + start + static_cast<std::ptrdiff_t>(length)};
    }
    void writeBlock(Address start, const std::vector<std::uint8_t>& block) {
        (void)bytes_.at(start + block.size() - 1);  // range check
        std::copy(block.begin(), block.end(), bytes_.begin() + start);
    }

private:
    std::vector<std::uint8_t> bytes_;
};

// A set-associative cache in front of its own copy of main memory.
//
// Write-back and write-allocate: a write changes only the cached byte and marks the line
// dirty, and memory sees the change when that line is evicted. A write miss loads the block
// first, like a read miss.
class Cache {
public:
    // Throws std::invalid_argument if the config is invalid or there is no policy.
    Cache(const CacheConfig& config, std::unique_ptr<ReplacementPolicy> policy);

    // Handles one request. Throws std::out_of_range, changing nothing, if the address is
    // outside main memory.
    AccessResult access(const MemRequest& request);

    const CacheConfig& config() const { return config_; }
    const CacheStats& stats() const { return stats_; }
    std::string policyName() const { return policy_->name(); }
    const MainMemory& memory() const { return memory_; }

    std::size_t numSets() const { return sets_.size(); }
    const std::vector<CacheLine>& set(std::size_t index) const { return sets_.at(index); }

    // The line the policy would evict on the next miss in this set, or nothing while the set
    // still has a free line.
    std::optional<std::size_t> nextVictim(std::size_t setIndex) const;

private:
    CacheConfig config_;
    std::unique_ptr<ReplacementPolicy> policy_;
    MainMemory memory_;
    std::vector<std::vector<CacheLine>> sets_;  // sets_[index][way]
    CacheStats stats_;
};
