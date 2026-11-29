#include "core/Cache.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace {

using std::to_string;

bool isPowerOfTwo(std::size_t n) {
    return n != 0 && (n & (n - 1)) == 0;
}

unsigned log2Exact(std::size_t n) {  // n is a power of two
    unsigned bits = 0;
    for (; n > 1; n >>= 1) ++bits;
    return bits;
}

std::string bytes(std::size_t n) {
    return to_string(n) + " B";
}

const CacheConfig& validated(const CacheConfig& config) {
    config.validate();
    return config;
}

// The way of the valid line holding `tag`, if there is one.
std::optional<std::size_t> findTag(const std::vector<CacheLine>& set, std::uint32_t tag) {
    for (std::size_t way = 0; way < set.size(); ++way) {
        if (set[way].valid && set[way].tag == tag) return way;
    }
    return std::nullopt;
}

std::optional<std::size_t> findFreeLine(const std::vector<CacheLine>& set) {
    for (std::size_t way = 0; way < set.size(); ++way) {
        if (!set[way].valid) return way;
    }
    return std::nullopt;
}

}  // namespace

// ---- CacheConfig ----

void CacheConfig::validate() const {
    auto require = [](bool ok, const std::string& problem) {
        if (!ok) throw std::invalid_argument(problem);
    };
    require(addressBits >= 1 && addressBits <= kMaxAddressBits,
            "address width must be 1 to " + to_string(kMaxAddressBits) + " bits (got " + to_string(addressBits) + ")");
    require(isPowerOfTwo(blockSize), "block size must be a power of two (got " + to_string(blockSize) + ")");
    require(isPowerOfTwo(cacheSize), "cache size must be a power of two (got " + to_string(cacheSize) + ")");
    require(cacheSize <= kMaxCacheSize,
            "cache size can be at most " + bytes(kMaxCacheSize) + " (got " + bytes(cacheSize) + ")");
    require(isPowerOfTwo(associativity),
            "associativity must be a power of two (got " + to_string(associativity) + ")");
    require(blockSize <= cacheSize,
            "block size (" + bytes(blockSize) + ") is larger than the cache (" + bytes(cacheSize) + ")");
    require(associativity <= numBlocks(), "associativity (" + to_string(associativity) + " ways) is more than the " +
                                              to_string(numBlocks()) + " blocks the cache holds");
    require(2 * cacheSize <= memorySize(),
            "main memory (" + bytes(memorySize()) + " with " + to_string(addressBits) +
                "-bit addresses) must be at least twice the cache (" + bytes(cacheSize) + ")");
}

unsigned CacheConfig::offsetBits() const {
    return log2Exact(blockSize);
}

unsigned CacheConfig::indexBits() const {
    return log2Exact(numSets());
}

AddressParts CacheConfig::split(Address address) const {
    AddressParts parts;
    parts.offset = address & (blockSize - 1);
    parts.index = (address >> offsetBits()) & (numSets() - 1);
    parts.tag = address >> (offsetBits() + indexBits());
    return parts;
}

Address CacheConfig::blockAddress(std::uint32_t tag, std::size_t setIndex) const {
    return (static_cast<Address>(tag) << (indexBits() + offsetBits())) |
           (static_cast<Address>(setIndex) << offsetBits());
}

std::string CacheConfig::describe() const {
    std::string organization = to_string(associativity) + "-way set associative";
    if (associativity == 1) organization = "direct-mapped";
    else if (numSets() == 1) organization = "fully associative";
    return bytes(cacheSize) + " cache, " + bytes(blockSize) + " blocks, " + organization + " (" +
           to_string(numSets()) + " sets x " + to_string(associativity) + " ways)";
}

// ---- MainMemory ----

MainMemory::MainMemory(std::size_t sizeBytes) : bytes_(sizeBytes) {
    for (std::size_t address = 0; address < bytes_.size(); ++address) {
        bytes_[address] = static_cast<std::uint8_t>(address & 0xFF);
    }
}

std::uint8_t MainMemory::readByte(Address address) const {
    checkRange(address, 1);
    return bytes_[address];
}

std::vector<std::uint8_t> MainMemory::readBlock(Address start, std::size_t length) const {
    checkRange(start, length);
    const auto first = bytes_.begin() + static_cast<std::ptrdiff_t>(start);
    return std::vector<std::uint8_t>(first, first + static_cast<std::ptrdiff_t>(length));
}

void MainMemory::writeBlock(Address start, const std::vector<std::uint8_t>& bytes) {
    checkRange(start, bytes.size());
    std::copy(bytes.begin(), bytes.end(), bytes_.begin() + static_cast<std::ptrdiff_t>(start));
}

void MainMemory::checkRange(Address start, std::size_t length) const {
    if (start > bytes_.size() || length > bytes_.size() - start) {
        throw std::out_of_range("memory access at " + hex(start) + " (" + to_string(length) +
                                " bytes) is outside the " + to_string(bytes_.size()) + "-byte memory");
    }
}

// ---- Cache ----

Cache::Cache(const CacheConfig& config, std::unique_ptr<ReplacementPolicy> policy)
    : config_(validated(config)),
      policy_(std::move(policy)),
      memory_(config_.memorySize()),
      sets_(config_.numSets(), std::vector<CacheLine>(config_.associativity)) {
    if (!policy_) throw std::invalid_argument("a cache needs a replacement policy");
    for (std::vector<CacheLine>& set : sets_) {
        for (CacheLine& line : set) line.data.assign(config_.blockSize, 0);
    }
}

AccessResult Cache::access(const MemRequest& request) {
    if (request.address >= config_.memorySize()) {
        throw std::out_of_range("address " + hex(request.address) + " is outside the " +
                                to_string(config_.addressBits) + "-bit address space");
    }

    // 1. Split the address into tag, set index and offset.
    const AddressParts parts = config_.split(request.address);
    std::vector<CacheLine>& set = sets_[parts.index];

    AccessResult result;
    result.setIndex = parts.index;
    result.tag = parts.tag;
    result.offset = parts.offset;

    // 2. Search that set for a valid line with a matching tag.
    std::optional<std::size_t> way = findTag(set, parts.tag);
    result.hit = way.has_value();

    if (result.hit) {
        // 3. A hit: tell the policy (LRU re-stamps the line, FIFO does nothing).
        policy_->onHit(set[*way]);
    } else {
        // 4. A miss: use a free line if the set has one...
        way = findFreeLine(set);

        // 5. ...otherwise the policy picks a victim, written back to memory first if dirty.
        if (!way) {
            way = policy_->chooseVictim(set);
            if (*way >= set.size()) {
                throw std::logic_error(policy_->name() + " chose line " + to_string(*way) + " of a " +
                                       to_string(set.size()) + "-line set");
            }
            const CacheLine& victim = set[*way];
            result.evictedTag = victim.tag;
            ++stats_.evictions;
            if (victim.dirty) {
                memory_.writeBlock(config_.blockAddress(victim.tag, parts.index), victim.data);
                result.wroteBack = true;
                ++stats_.writeBacks;
            }
        }

        // Load the new block from main memory into the chosen line.
        CacheLine& line = set[*way];
        line.valid = true;
        line.dirty = false;
        line.tag = parts.tag;
        line.data = memory_.readBlock(config_.blockAddress(parts.tag, parts.index), config_.blockSize);
        policy_->onLoad(line);
    }

    // The block is in the line now: read or write the byte at the offset.
    CacheLine& line = set[*way];
    if (request.op == Op::Write) {
        line.data[parts.offset] = request.value;
        line.dirty = true;
    }
    result.way = *way;
    result.value = line.data[parts.offset];

    // 6. Update the counters.
    ++stats_.accesses;
    ++(result.hit ? stats_.hits : stats_.misses);
    return result;
}

std::optional<std::size_t> Cache::nextVictim(std::size_t setIndex) const {
    const std::vector<CacheLine>& set = sets_.at(setIndex);
    if (findFreeLine(set)) return std::nullopt;
    return policy_->chooseVictim(set);
}
