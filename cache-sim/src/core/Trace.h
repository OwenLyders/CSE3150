#pragma once

#include "core/Cache.h"

#include <iosfwd>
#include <stdexcept>

// Reads trace files.
class TraceReader {
public:
    static std::vector<MemRequest> load(const std::string& path, unsigned addressBits);
    static std::vector<MemRequest> parse(std::istream& in, const std::string& sourceName, unsigned addressBits);
};

struct NamedTrace {
    std::string name;
    std::string description;
    std::vector<MemRequest> requests;
};

// Builds the five built-in traces.
class TraceGenerator {
public:
    explicit TraceGenerator(const CacheConfig& config, std::uint32_t seed = 3150);

    std::vector<MemRequest> sequential() const;
    std::vector<MemRequest> smallLoop() const;
    std::vector<MemRequest> oversizedLoop() const;
    std::vector<MemRequest> hotCold() const;
    std::vector<MemRequest> random() const;

    std::vector<NamedTrace> builtins() const;
    static std::vector<std::string> builtinNames();

private:
    CacheConfig config_;
    std::uint32_t seed_;
};
