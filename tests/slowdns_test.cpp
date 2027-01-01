// SPDX-License-Identifier: GPL-2.0-or-later
// Stopping while a name lookup hangs. This program's own getaddrinfo takes the
// place of the C library's, in libcurl too.
#include "plugin/connection.h"
#include "plugin/secret.h"
#include "tests/check.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <netdb.h>
#include <string>
#include <thread>

using namespace charmy;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

static std::atomic<int> lookups{0};
static std::atomic<int> ended{0};

extern "C" int getaddrinfo(const char *, const char *, const addrinfo *, addrinfo **) {
    ++lookups;
    std::this_thread::sleep_for(6s);
    ++ended;
    return EAI_FAIL;
}

template <class F> static bool within(std::chrono::milliseconds most, F done) {
    const auto ends = Clock::now() + most;
    while (!done()) {
        if (Clock::now() > ends) return false;
        std::this_thread::sleep_for(5ms);
    }
    return true;
}

TEST(stop_does_not_wait_for_a_lookup) {
    std::string folder = (std::filesystem::temp_directory_path() / "charmy-obs-XXXXXX").string();
    if (!mkdtemp(folder.data())) std::abort();
    Secret s{"https://slow.example", "123", "emmaly", "cobs_123_ABCDEFGHIJKLMNOPQRSTUVWXYZ"};
    Connection::Config config;
    config.secretFile = std::filesystem::path(folder) / "c.json";
    CHECK(saveSecret(config.secretFile, s).empty());
    {
        Connection c(config, {});
        CHECK(c.start().empty());
        CHECK(c.startLink() != 0); // a request that looks the name up too
        CHECK(within(3s, [] { return lookups.load() >= 1; }));
        std::this_thread::sleep_for(100ms);
        const auto began = Clock::now();
        c.stop();
        const auto took = Clock::now() - began;
        CHECK(took < 2s);
        std::printf("stop took %lld ms\n", static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(took).count()));
    }
    CHECK(ended.load() < lookups.load()); // it was still looking
    // curl lets the lookup go on alone, so it is waited for before the end.
    CHECK(within(10s, [] { return ended.load() == lookups.load(); }));
    std::this_thread::sleep_for(300ms);
    std::filesystem::remove_all(folder);
}
