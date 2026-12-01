#include "core/Trace.h"

#include <algorithm>
#include <fstream>
#include <random>
#include <sstream>

namespace {
std::vector<std::string> wordsOf(const std::string& line) {
    std::istringstream stream(line.substr(0, line.find('#')));
    std::vector<std::string> words;
    for (std::string word; stream >> word;) words.push_back(word);
    return words;
}

struct Builtin {
    const char* name;
    const char* description;
    std::vector<MemRequest> (TraceGenerator::*make)() const;
};

const Builtin kBuiltins[] = {
    {"sequential", "Reads addresses 0, 1, 2, ... in order", &TraceGenerator::sequential},
    {"small-loop", "Repeats a set of blocks that fits in the cache", &TraceGenerator::smallLoop},
    {"oversized-loop", "Repeats one more block than a set can hold", &TraceGenerator::oversizedLoop},
    {"hot-cold", "A few blocks reused often, mixed with blocks used once", &TraceGenerator::hotCold},
    {"random", "Uniform random addresses over 4x the cache size, fixed seed", &TraceGenerator::random},
};

// A random number in [0, n), the same on every platform.
std::size_t below(std::mt19937& rng, std::size_t n) {
    return static_cast<std::size_t>(rng()) % n;
}

// A read, or one time in four a write of a random byte.
MemRequest readOrWrite(std::mt19937& rng, Address address) {
    const bool isWrite = below(rng, 4) == 0;
    if (!isWrite) return MemRequest::read(address);
    const std::uint8_t value = static_cast<std::uint8_t>(rng() & 0xFF);
    return MemRequest::write(address, value);
}

std::size_t traceLength(std::size_t perUnit, std::size_t units) {
    return std::clamp<std::size_t>(perUnit * units, 200, 20000);
}

}

// ---- TraceReader ----

std::vector<MemRequest> TraceReader::load(const std::string& path, unsigned addressBits) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open trace file '" + path + "'");
    return parse(file, path, addressBits);
}

std::vector<MemRequest> TraceReader::parse(std::istream& in, const std::string& sourceName,
                                           unsigned addressBits) {
    const unsigned widthLimit = std::min(addressBits, 32u);
    std::vector<MemRequest> requests;
    std::string line;
    std::size_t lineNumber = 0;

    while (std::getline(in, line)) {
        ++lineNumber;
        auto error = [&](const std::string& problem) {
            return std::runtime_error(sourceName + ":" + std::to_string(lineNumber) + ": " + problem);
        };

        const std::vector<std::string> words = wordsOf(line);
        if (words.empty()) continue;

        const std::string& op = words[0];
        const bool isWrite = op == "W" || op == "w";
        if (!isWrite && op != "R" && op != "r") throw error("expected R or W, got '" + op + "'");
        if (words.size() != (isWrite ? 3u : 2u)) {
            throw error(isWrite ? "expected 'W <address> <byte>'" : "expected 'R <address>'");
        }
        const std::optional<std::uint64_t> address = parseNumber(words[1]);
        if (!address || (*address >> widthLimit) != 0) {
            throw error("'" + words[1] + "' is not an address of at most " + std::to_string(widthLimit) + " bits");
        }
        const std::optional<std::uint64_t> value = isWrite ? parseNumber(words[2]) : 0;
        if (!value || *value > 0xFF) throw error("'" + words[2] + "' is not a byte value (0 to 0xFF)");
        requests.push_back({isWrite ? Op::Write : Op::Read, static_cast<Address>(*address),
                            static_cast<std::uint8_t>(*value)});
    }
    return requests;
}

// ---- TraceGenerator ----

TraceGenerator::TraceGenerator(const CacheConfig& config, std::uint32_t seed) : config_(config), seed_(seed) {
    config_.validate();
}

std::vector<MemRequest> TraceGenerator::sequential() const {
    std::vector<MemRequest> trace;
    for (std::size_t byte = 0; byte < 2 * config_.cacheSize; ++byte) {
        trace.push_back(MemRequest::read(static_cast<Address>(byte)));
    }
    return trace;
}

std::vector<MemRequest> TraceGenerator::smallLoop() const {
    std::vector<MemRequest> trace;
    for (std::size_t pass = 0; pass < 8; ++pass) {
        for (std::size_t block = 0; block < config_.numBlocks(); ++block) {
            const std::size_t offset = pass % config_.blockSize;
            trace.push_back(MemRequest::read(static_cast<Address>(block * config_.blockSize + offset)));
        }
    }
    return trace;
}

std::vector<MemRequest> TraceGenerator::oversizedLoop() const {
    const std::size_t stride = config_.numSets() * config_.blockSize;
    std::vector<MemRequest> trace;
    for (std::size_t pass = 0; pass < 16; ++pass) {
        for (std::size_t block = 0; block <= config_.associativity; ++block) {
            trace.push_back(MemRequest::read(static_cast<Address>(block * stride)));
        }
    }
    return trace;
}

std::vector<MemRequest> TraceGenerator::hotCold() const {
    std::mt19937 rng(seed_);
    const std::size_t hotPerSet = std::max<std::size_t>(1, config_.associativity / 2);
    const std::size_t hotBlocks = config_.numSets() * hotPerSet;
    const std::size_t coldBlocks = config_.memorySize() / config_.blockSize - hotBlocks;
    const std::size_t count = traceLength(25, hotBlocks);

    std::vector<MemRequest> trace;
    std::size_t coldReads = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const bool hot = below(rng, 4) != 0;
        if (!hot) {
            const std::size_t block = hotBlocks + coldReads % coldBlocks;
            trace.push_back(MemRequest::read(static_cast<Address>(block * config_.blockSize)));
            ++coldReads;
            continue;
        }
        const std::size_t block = below(rng, hotBlocks);
        const std::size_t offset = below(rng, config_.blockSize);
        trace.push_back(readOrWrite(rng, static_cast<Address>(block * config_.blockSize + offset)));
    }
    return trace;
}

std::vector<MemRequest> TraceGenerator::random() const {
    std::mt19937 rng(seed_);
    const std::size_t range = std::min(config_.memorySize(), 4 * config_.cacheSize);
    const std::size_t count = traceLength(12, config_.numBlocks());

    std::vector<MemRequest> trace;
    for (std::size_t i = 0; i < count; ++i) {
        const Address address = static_cast<Address>(below(rng, range));
        trace.push_back(readOrWrite(rng, address));
    }
    return trace;
}

std::vector<NamedTrace> TraceGenerator::builtins() const {
    std::vector<NamedTrace> traces;
    for (const Builtin& builtin : kBuiltins) {
        traces.push_back({builtin.name, builtin.description, (this->*builtin.make)()});
    }
    return traces;
}

std::vector<std::string> TraceGenerator::builtinNames() {
    std::vector<std::string> names;
    for (const Builtin& builtin : kBuiltins) names.push_back(builtin.name);
    return names;
}
