#pragma once

#include <algorithm>
#include <cstdint>
#include <iosfwd>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using Address = std::uint32_t;

enum class Op { Read, Write };

// A read or write request.
struct MemRequest {
    Op op = Op::Read;
    Address address = 0;
    std::uint8_t value = 0;

    static MemRequest read(Address address) { return {Op::Read, address, 0}; }
    static MemRequest write(Address address, std::uint8_t value) { return {Op::Write, address, value}; }
};

inline bool operator==(const MemRequest& a, const MemRequest& b) {
    return a.op == b.op && a.address == b.address && a.value == b.value;
}
inline bool operator!=(const MemRequest& a, const MemRequest& b) { return !(a == b); }

std::string toString(const MemRequest& request);
std::ostream& operator<<(std::ostream& out, const MemRequest& request);

// One line (way) in a set.
struct CacheLine {
    bool valid = false;
    bool dirty = false;
    std::uint32_t tag = 0;
    std::uint64_t stamp = 0;
    std::vector<std::uint8_t> data;
};

// What one request did in one cache.
struct AccessResult {
    bool hit = false;
    std::size_t setIndex = 0;
    std::size_t way = 0;
    std::uint32_t tag = 0;
    std::size_t offset = 0;
    std::uint8_t value = 0;
    std::optional<std::uint32_t> evictedTag;
    bool wroteBack = false;
};

// Running counters for one cache.
struct CacheStats {
    std::size_t accesses = 0;
    std::size_t hits = 0;
    std::size_t misses = 0;
    std::size_t evictions = 0;
    std::size_t writeBacks = 0;

    double hitRate() const {
        return accesses == 0 ? 0.0 : static_cast<double>(hits) / static_cast<double>(accesses);
    }
};

std::string hexDigits(std::uint64_t value, int minDigits = 1);
std::string hex(std::uint64_t value, int minDigits = 1);
int hexWidth(unsigned bits);
std::string binary(std::uint64_t value, unsigned bits);
std::string percent(double ratio);
std::optional<std::uint64_t> parseNumber(const std::string& text);

// Decides which line to evict when a set is full.
class ReplacementPolicy {
public:
    virtual ~ReplacementPolicy() = default;
    virtual std::string name() const = 0;
    virtual void onLoad(CacheLine& line) { line.stamp = ++clock_; }
    virtual void onHit(CacheLine&) {}

    virtual std::size_t chooseVictim(const std::vector<CacheLine>& set) const {
        std::size_t oldest = 0;
        for (std::size_t way = 1; way < set.size(); ++way) {
            if (set[way].stamp < set[oldest].stamp) oldest = way;
        }
        return oldest;
    }

protected:
    std::uint64_t clock_ = 0;
};

// First in, first out.
class FifoPolicy : public ReplacementPolicy {
public:
    std::string name() const override { return "FIFO"; }
};

// Least recently used: a hit re-stamps the line.
class LruPolicy : public ReplacementPolicy {
public:
    std::string name() const override { return "LRU"; }
    void onHit(CacheLine& line) override { line.stamp = ++clock_; }
};

enum class PolicyKind { Fifo, Lru };

inline std::unique_ptr<ReplacementPolicy> makePolicy(PolicyKind kind) {
    switch (kind) {
        case PolicyKind::Fifo: return std::make_unique<FifoPolicy>();
        case PolicyKind::Lru: return std::make_unique<LruPolicy>();
    }
    throw std::invalid_argument("unknown policy kind");
}

// | tag | set index | offset |
struct AddressParts {
    std::uint32_t tag = 0;
    std::size_t index = 0;
    std::size_t offset = 0;
};

// The cache settings.
struct CacheConfig {
    unsigned addressBits = 16;
    std::size_t blockSize = 4;
    std::size_t cacheSize = 64;
    std::size_t associativity = 4;

    static constexpr unsigned kMaxAddressBits = 24;
    static constexpr std::size_t kMaxCacheSize = 64 * 1024;

    void validate() const;

    std::size_t memorySize() const { return std::size_t{1} << addressBits; }
    std::size_t numBlocks() const { return cacheSize / blockSize; }
    std::size_t numSets() const { return numBlocks() / associativity; }

    unsigned offsetBits() const;
    unsigned indexBits() const;
    unsigned tagBits() const { return addressBits - indexBits() - offsetBits(); }

    AddressParts split(Address address) const;
    Address blockAddress(std::uint32_t tag, std::size_t setIndex) const;
};

// Main memory.
class MainMemory {
public:
    explicit MainMemory(std::size_t size) : bytes_(size) {
        for (std::size_t i = 0; i < size; ++i) bytes_[i] = static_cast<std::uint8_t>(i);
    }
    std::size_t size() const { return bytes_.size(); }
    std::uint8_t readByte(Address address) const { return bytes_.at(address); }
    std::vector<std::uint8_t> readBlock(Address start, std::size_t length) const {
        (void)bytes_.at(start + length - 1);
        return {bytes_.begin() + start, bytes_.begin() + start + static_cast<std::ptrdiff_t>(length)};
    }
    void writeBlock(Address start, const std::vector<std::uint8_t>& block) {
        (void)bytes_.at(start + block.size() - 1);
        std::copy(block.begin(), block.end(), bytes_.begin() + start);
    }

private:
    std::vector<std::uint8_t> bytes_;
};

// The cache.
class Cache {
public:
    Cache(const CacheConfig& config, std::unique_ptr<ReplacementPolicy> policy);

    AccessResult access(const MemRequest& request);

    const CacheConfig& config() const { return config_; }
    const CacheStats& stats() const { return stats_; }
    std::string policyName() const { return policy_->name(); }
    const MainMemory& memory() const { return memory_; }

    std::size_t numSets() const { return sets_.size(); }
    const std::vector<CacheLine>& set(std::size_t index) const { return sets_.at(index); }

    std::optional<std::size_t> nextVictim(std::size_t setIndex) const;

private:
    CacheConfig config_;
    std::unique_ptr<ReplacementPolicy> policy_;
    MainMemory memory_;
    std::vector<std::vector<CacheLine>> sets_;
    CacheStats stats_;
};
