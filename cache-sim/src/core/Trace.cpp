#include "core/Trace.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

namespace {

// The whitespace-separated words of a line, ignoring everything from '#' on.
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

// A number in [0, n). std::mt19937 gives the same sequence on every platform but
// std::uniform_int_distribution does not, so take the remainder ourselves. Draw into named
// variables, one per statement, to keep the order of draws fixed.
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

// Long enough to get past warm-up, without letting huge caches make huge traces.
std::size_t traceLength(std::size_t perUnit, std::size_t units) {
    return std::clamp<std::size_t>(perUnit * units, 200, 20000);
}

}  // namespace

// ---- TraceReader ----

TraceError::TraceError(const std::string& source, std::size_t line, const std::string& problem)
    : std::runtime_error(source + ":" + std::to_string(line) + ": " + problem), line_(line) {}

std::vector<MemRequest> TraceReader::load(const std::string& path, unsigned addressBits) {
    std::error_code ignored;
    if (std::filesystem::is_directory(path, ignored)) {
        throw std::runtime_error("'" + path + "' is a folder, not a trace file");
    }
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
        auto error = [&](const std::string& problem) { return TraceError(sourceName, lineNumber, problem); };

        // Windows editors may add a UTF-8 byte order mark; PowerShell's > writes UTF-16.
        if (lineNumber == 1) {
            if (line.rfind("\xEF\xBB\xBF", 0) == 0) line.erase(0, 3);
            if (line.rfind("\xFF\xFE", 0) == 0 || line.rfind("\xFE\xFF", 0) == 0) {
                throw error("this file is UTF-16; save it as UTF-8 or plain ASCII");
            }
        }

        const std::vector<std::string> words = wordsOf(line);
        if (words.empty()) continue;

        const std::string& op = words[0];
        const bool isRead = (op == "R" || op == "r");
        const bool isWrite = (op == "W" || op == "w");
        if (!isRead && !isWrite) throw error("expected R or W, got '" + op + "'");
        if (isRead && words.size() != 2) throw error("expected 'R <address>'");
        if (isWrite && words.size() != 3) throw error("expected 'W <address> <byte>'");

        const std::optional<std::uint64_t> address = parseNumber(words[1]);
        if (!address) throw error("'" + words[1] + "' is not an address (write it like 0x1A2E or 6702)");
        if ((*address >> widthLimit) != 0) {
            throw error("address " + words[1] + " does not fit in " + std::to_string(widthLimit) + " bits");
        }
        if (isRead) {
            requests.push_back(MemRequest::read(static_cast<Address>(*address)));
            continue;
        }

        const std::optional<std::uint64_t> value = parseNumber(words[2]);
        if (!value) throw error("'" + words[2] + "' is not a byte value (write it like 0x7F or 127)");
        if (*value > 0xFF) throw error("byte value " + words[2] + " is larger than 0xFF");
        requests.push_back(MemRequest::write(static_cast<Address>(*address), static_cast<std::uint8_t>(*value)));
    }
    if (in.bad()) throw std::runtime_error(sourceName + ": read error after line " + std::to_string(lineNumber));
    return requests;
}

// ---- TraceGenerator ----

// validate() guarantees memory is at least twice the cache, which keeps every address below
// inside main memory.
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
            // Each pass reads a different byte of the block, which still hits.
            const std::size_t offset = pass % config_.blockSize;
            trace.push_back(MemRequest::read(static_cast<Address>(block * config_.blockSize + offset)));
        }
    }
    return trace;
}

std::vector<MemRequest> TraceGenerator::oversizedLoop() const {
    const std::size_t stride = config_.numSets() * config_.blockSize;  // blocks this far apart share a set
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
    const std::size_t hotBlocks = config_.numSets() * hotPerSet;  // blocks 0 .. hotBlocks-1 are hot
    const std::size_t coldBlocks = config_.memorySize() / config_.blockSize - hotBlocks;  // all the rest
    const std::size_t count = traceLength(25, hotBlocks);

    std::vector<MemRequest> trace;
    std::size_t coldReads = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const bool hot = below(rng, 4) != 0;  // 3 in 4 requests
        if (!hot) {
            // The next cold block. Only a tiny memory runs out and starts reusing them.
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
