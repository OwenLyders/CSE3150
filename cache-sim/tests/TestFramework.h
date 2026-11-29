#pragma once

// A tiny test framework, so the tests need nothing beyond the standard library.
//
//   TEST(first_access_misses) {
//       CHECK(!result.hit);
//       CHECK_EQ(cache.stats().misses, 1);
//   }
//
// A failed check is recorded and the test keeps going, so one run reports every broken
// check. Exactly one test file defines TEST_MAIN before including this, to get main():
//
//   cachesim_tests          run everything
//   cachesim_tests cache    run only tests/test_cache.cpp

#include <exception>
#include <iostream>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace testing {

struct TestCase {
    std::string name;
    std::string area;  // the file name without "test_" and ".cpp"
    void (*run)();
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

inline std::vector<std::string>& failures() {
    static std::vector<std::string> messages;  // of the test that is running
    return messages;
}

inline std::string fileName(const std::string& path) {
    return path.substr(path.find_last_of("/\\") + 1);
}

inline void fail(const char* file, int line, const std::string& message) {
    failures().push_back(fileName(file) + ":" + std::to_string(line) + ": " + message);
}

struct Registrar {
    Registrar(const char* name, const char* file, void (*run)()) {
        const std::string base = fileName(file);  // test_<area>.cpp
        registry().push_back({name, base.substr(5, base.rfind('.') - 5), run});
    }
};

// A value as text, for failure messages. A uint8_t would print as a character.
template <typename T>
std::string show(const T& value) {
    std::ostringstream out;
    if constexpr (std::is_integral_v<T>) {
        out << static_cast<long long>(value);
    } else {
        out << value;
    }
    return out.str();
}

template <typename T>
std::string show(const std::vector<T>& values) {
    std::string text = "{";
    for (const T& value : values) text += (text.size() > 1 ? ", " : "") + show(value);
    return text + "}";
}

// Integers are compared as long long, so CHECK_EQ(stats.hits, 2) can compare a size_t with
// an int without a signed/unsigned warning.
template <typename A, typename B>
void checkEqual(const A& actual, const B& expected, const char* text, const char* file, int line) {
    bool same;
    if constexpr (std::is_integral_v<A> && std::is_integral_v<B>) {
        same = static_cast<long long>(actual) == static_cast<long long>(expected);
    } else {
        same = actual == expected;
    }
    if (!same) fail(file, line, std::string(text) + ": got " + show(actual) + ", expected " + show(expected));
}

// what() of the std::exception f throws, or "" if it throws nothing.
template <typename F>
std::string thrownMessage(F&& f) {
    try {
        f();
    } catch (const std::exception& error) {
        return error.what();
    }
    return "";
}

inline bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

}  // namespace testing

#define TEST(name)                                                              \
    static void name();                                                         \
    static const ::testing::Registrar name##_registrar(#name, __FILE__, &name); \
    static void name()

#define CHECK(condition) \
    ((condition) ? void() : ::testing::fail(__FILE__, __LINE__, "CHECK(" #condition ")"))

#define CHECK_EQ(actual, expected) \
    ::testing::checkEqual((actual), (expected), "CHECK_EQ(" #actual ", " #expected ")", __FILE__, __LINE__)

#define CHECK_THROWS(expression, ExceptionType)                                                       \
    do {                                                                                              \
        bool threw_ = false;                                                                          \
        try {                                                                                         \
            (void)(expression);                                                                       \
        } catch (const ExceptionType&) {                                                              \
            threw_ = true;                                                                            \
        } catch (...) {                                                                               \
        }                                                                                             \
        if (!threw_) ::testing::fail(__FILE__, __LINE__, "CHECK_THROWS(" #expression ", " #ExceptionType ")"); \
    } while (false)

#ifdef TEST_MAIN
int main(int argc, char* argv[]) {
    const std::string area = argc > 1 ? argv[1] : "";
    int passed = 0;
    int failed = 0;
    for (const testing::TestCase& test : testing::registry()) {
        if (!area.empty() && test.area != area) continue;
        testing::failures().clear();
        try {
            test.run();
        } catch (const std::exception& error) {
            testing::failures().push_back(std::string("unexpected exception: ") + error.what());
        }
        const bool ok = testing::failures().empty();
        ++(ok ? passed : failed);
        std::cout << (ok ? "  pass  [" : "  FAIL  [") << test.area << "] " << test.name << "\n";
        for (const std::string& failure : testing::failures()) std::cout << "        " << failure << "\n";
    }
    std::cout << passed << " passed, " << failed << " failed\n";
    return failed == 0 && passed > 0 ? 0 : 1;
}
#endif
