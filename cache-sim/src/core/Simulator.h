#pragma once

#include "core/Cache.h"

// Replays one trace through one cache per policy, advancing them together so every policy
// sees exactly the same requests. Each cache has its own copy of main memory. The GUI and
// the command-line runner both drive the simulation through step(), run() and reset().
class Simulator {
public:
    // Throws std::invalid_argument for an invalid config, an empty policy list, or a request
    // whose address does not fit in the address width.
    Simulator(const CacheConfig& config, std::vector<MemRequest> trace,
              std::vector<PolicyKind> policies = {PolicyKind::Fifo, PolicyKind::Lru})
        : config_(config), trace_(std::move(trace)), policies_(std::move(policies)) {
        config_.validate();
        if (policies_.empty()) throw std::invalid_argument("the simulator needs at least one policy");
        for (std::size_t i = 0; i < trace_.size(); ++i) {
            if (trace_[i].address < config_.memorySize()) continue;
            throw std::invalid_argument("request " + std::to_string(i + 1) + " (" + toString(trace_[i]) +
                                        ") is outside the " + std::to_string(config_.addressBits) +
                                        "-bit address space");
        }
        reset();
    }

    // Sends the next request to every cache and returns one result per cache, in policy order.
    // Throws std::logic_error if the trace is already finished.
    std::vector<AccessResult> step() {
        if (finished()) throw std::logic_error("Simulator::step() called after the last request");
        std::vector<AccessResult> results;
        for (Cache& cache : caches_) results.push_back(cache.access(trace_[position()]));
        history_.push_back(results);
        return results;
    }

    void run() {
        while (!finished()) step();
    }

    // Back to the first request, with empty caches and fresh memory.
    void reset() {
        caches_.clear();
        for (PolicyKind kind : policies_) caches_.emplace_back(config_, makePolicy(kind));
        history_.clear();
    }

    bool finished() const { return position() >= trace_.size(); }
    std::size_t position() const { return history_.size(); }  // requests processed so far
    const std::vector<MemRequest>& trace() const { return trace_; }
    const CacheConfig& config() const { return config_; }
    std::size_t cacheCount() const { return caches_.size(); }
    const Cache& cache(std::size_t index) const { return caches_.at(index); }

    // history()[i][c] is what request i did in cache c, for every processed request.
    const std::vector<std::vector<AccessResult>>& history() const { return history_; }

private:
    CacheConfig config_;
    std::vector<MemRequest> trace_;
    std::vector<PolicyKind> policies_;
    std::vector<Cache> caches_;
    std::vector<std::vector<AccessResult>> history_;
};
