#pragma once

#include "core/Policy.h"
#include "core/Types.h"

#include <memory>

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
// address (0x1A2E holds 0x2E), so a loaded block shows where it came from.
class MainMemory {
public:
    explicit MainMemory(std::size_t sizeBytes);

    std::size_t size() const { return bytes_.size(); }

    // All three throw std::out_of_range if any byte is outside memory.
    std::uint8_t readByte(Address address) const;
    std::vector<std::uint8_t> readBlock(Address start, std::size_t length) const;
    void writeBlock(Address start, const std::vector<std::uint8_t>& bytes);

private:
    void checkRange(Address start, std::size_t length) const;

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
