#include "core/Options.h"

#include "core/Trace.h"

#include <algorithm>
#include <stdexcept>

namespace {

std::size_t number(const std::string& flag, const std::string& text) {
    const std::optional<std::uint64_t> value = parseNumber(text);
    if (!value) throw std::invalid_argument(flag + " needs a whole number, got '" + text + "'");
    if (*value > (1u << 30)) throw std::invalid_argument(flag + " value " + text + " is too large");
    return static_cast<std::size_t>(*value);
}

std::string joined(const std::vector<std::string>& words) {
    std::string text;
    for (const std::string& word : words) text += (text.empty() ? "" : ", ") + word;
    return text;
}

}  // namespace

Options parseOptions(const std::vector<std::string>& args) {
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

std::string optionsHelp() {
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
