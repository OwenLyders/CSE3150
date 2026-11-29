#pragma once

#include "core/Types.h"

#include <memory>
#include <stdexcept>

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
