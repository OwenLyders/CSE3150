#pragma once

#include "core/Trace.h"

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

// Command-line settings shared by the GUI and the command-line runner, for example
// --cache 64 --block 4 --ways 4 --builtin hot-cold
struct Options {
    CacheConfig config;                    // already validated
    std::optional<std::string> traceFile;  // --trace FILE
    std::optional<std::string> builtin;    // --builtin NAME
    bool showHelp = false;                 // -h or --help
};

inline std::size_t number(const std::string& flag, const std::string& text) {
    const std::optional<std::uint64_t> value = parseNumber(text);
    if (!value) throw std::invalid_argument(flag + " needs a whole number, got '" + text + "'");
    if (*value > (1u << 30)) throw std::invalid_argument(flag + " value " + text + " is too large");
    return static_cast<std::size_t>(*value);
}

inline std::string joined(const std::vector<std::string>& words) {
    std::string text;
    for (const std::string& word : words) text += (text.empty() ? "" : ", ") + word;
    return text;
}

inline Options parseOptions(const std::vector<std::string>& args) {
    Options options;
    for (std::size_t i = 0; i < args.size(); i += 2) {
        const std::string& flag = args[i];
        if (flag == "-h" || flag == "--help") {
            options.showHelp = true;
            return options;
        }
        if (i + 1 >= args.size()) throw std::invalid_argument(flag + " needs a value");
        const std::string& value = args[i + 1];
        if (flag == "--cache") options.config.cacheSize = number(flag, value);
        else if (flag == "--block") options.config.blockSize = number(flag, value);
        else if (flag == "--ways") options.config.associativity = number(flag, value);
        else if (flag == "--address-bits") options.config.addressBits = static_cast<unsigned>(number(flag, value));
        else if (flag == "--trace") options.traceFile = value;
        else if (flag == "--builtin") options.builtin = value;
        else throw std::invalid_argument("unknown option '" + flag + "'");
    }
    options.config.validate();

    const std::vector<std::string> names = TraceGenerator::builtinNames();
    if (options.traceFile && options.builtin) throw std::invalid_argument("use either --trace or --builtin, not both");
    if (options.builtin && std::find(names.begin(), names.end(), *options.builtin) == names.end()) {
        throw std::invalid_argument("unknown built-in trace '" + *options.builtin + "' (choose from " + joined(names) + ")");
    }
    return options;
}

inline std::string optionsHelp() {
    return "Cache settings (block, cache and ways must be powers of two):\n"
           "  --cache BYTES         total cache size                (default 64)\n"
           "  --block BYTES         block size                      (default 4)\n"
           "  --ways N              associativity: lines per set    (default 4)\n"
           "  --address-bits N      address width, 1 to " +
           std::to_string(CacheConfig::kMaxAddressBits) +
           "             (default 16)\n"
           "\n"
           "Trace:\n"
           "  --trace FILE          read requests from a trace file\n"
           "  --builtin NAME        a built-in trace: " +
           joined(TraceGenerator::builtinNames()) +
           "\n"
           "\n"
           "  -h, --help            show this help\n";
}
