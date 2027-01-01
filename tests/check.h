// SPDX-License-Identifier: GPL-2.0-or-later
// A test runner small enough to read in one sitting.
#pragma once

#include <cstdio>
#include <cstring>
#include <exception>
#include <vector>

namespace check {

struct Test {
    const char *name;
    void (*run)();
};

inline std::vector<Test> &tests() {
    static std::vector<Test> all;
    return all;
}

inline int failures = 0;

struct Register {
    Register(const char *name, void (*run)()) { tests().push_back({name, run}); }
};

} // namespace check

#define TEST(name)                                                    \
    static void test_##name();                                        \
    static const check::Register register_##name(#name, test_##name); \
    static void test_##name()

#define CHECK(...)                                                                 \
    do {                                                                           \
        if (!(__VA_ARGS__)) {                                                      \
            ++check::failures;                                                     \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); \
        }                                                                          \
    } while (false)

// With an argument, only the tests with that in their names run.
int main(int argc, char **argv) {
    for (const auto &test : check::tests()) {
        if (argc > 1 && !std::strstr(test.name, argv[1])) continue;
        const int before = check::failures;
        try {
            test.run();
        } catch (const std::exception &e) {
            ++check::failures;
            std::fprintf(stderr, "%s: threw %s\n", test.name, e.what());
        }
        std::printf("%s %s\n", check::failures == before ? "ok  " : "FAIL", test.name);
    }
    std::printf("%zu tests, %d failed checks\n", check::tests().size(), check::failures);
    return check::failures == 0 && !check::tests().empty() ? 0 : 1;
}
