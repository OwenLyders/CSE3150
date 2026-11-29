// cachesim_cli: replays traces through a FIFO cache and an LRU cache and prints the results.
// It uses the same Simulator class as the GUI, so the two always agree.
//
//   cachesim_cli                                   every built-in trace, default cache
//   cachesim_cli --builtin hot-cold --ways 2
//   cachesim_cli --trace traces/lru-wins.trace

#include "core/Simulator.h"
#include "core/Trace.h"

#include <iomanip>
#include <iostream>

int main(int argc, char* argv[]) {
    Options options;
    std::vector<NamedTrace> traces;
    try {
        options = parseOptions(std::vector<std::string>(argv + 1, argv + argc));
        if (options.showHelp) {
            std::cout << "usage: cachesim_cli [options]\n\n"
                         "Replays memory traces through two identical caches, one evicting with FIFO and one\n"
                         "with LRU. With neither --trace nor --builtin it runs every built-in trace.\n\n"
                      << optionsHelp();
            return 0;
        }
        if (options.traceFile) {
            traces.push_back({*options.traceFile, "trace file",
                              TraceReader::load(*options.traceFile, options.config.addressBits)});
        }
        for (NamedTrace& trace : TraceGenerator(options.config).builtins()) {
            if (options.traceFile || (options.builtin && trace.name != *options.builtin)) continue;
            traces.push_back(std::move(trace));
        }
    } catch (const std::exception& error) {
        std::cerr << "cachesim_cli: " << error.what() << "\n(run with --help for usage)\n";
        return 2;
    }

    const CacheConfig& config = options.config;
    std::cout << "Cache:   " << config.cacheSize << " B, " << config.blockSize << " B blocks, " << config.numSets()
              << " sets x " << config.associativity << " ways\n"
              << "Address: " << config.addressBits << " bits = " << config.tagBits() << " tag + "
              << config.indexBits() << " index + " << config.offsetBits() << " offset\n";

    for (const NamedTrace& trace : traces) {
        Simulator sim(config, trace.requests);
        sim.run();
        std::cout << "\n" << trace.name << ": " << trace.description << " (" << trace.requests.size()
                  << " requests)\n  " << std::left << std::setw(8) << "Policy" << std::right << std::setw(10)
                  << "Accesses" << std::setw(8) << "Hits" << std::setw(8) << "Misses" << std::setw(11)
                  << "Evictions" << std::setw(13) << "Write-backs" << std::setw(10) << "Hit rate" << "\n";
        for (std::size_t c = 0; c < sim.cacheCount(); ++c) {
            const CacheStats& stats = sim.cache(c).stats();
            std::cout << "  " << std::left << std::setw(8) << sim.cache(c).policyName() << std::right
                      << std::setw(10) << stats.accesses << std::setw(8) << stats.hits << std::setw(8)
                      << stats.misses << std::setw(11) << stats.evictions << std::setw(13) << stats.writeBacks
                      << std::setw(10) << percent(stats.hitRate()) << "\n";
        }
    }
    return 0;
}
