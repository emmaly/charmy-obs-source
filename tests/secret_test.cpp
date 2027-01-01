// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/secret.h"
#include "tests/check.h"
#include "tests/platform.h"

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>

#ifndef _WIN32
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using namespace charmy;

static const std::string secret = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
static const Secret full{"https://ch.army", "123", "emmaly", "cobs_123_" + secret};

struct Folder {
    fs::path path = platform::makeFolder();
    Folder() = default;
    Folder(const Folder &) = delete;
    Folder &operator=(const Folder &) = delete;
    ~Folder() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

static void put(const fs::path &p, const std::string &bytes) {
    std::ofstream(p, std::ios::binary) << bytes;
    fs::permissions(p, fs::perms::owner_read | fs::perms::owner_write);
}

static std::string slurp(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

static bool refused(const fs::path &p) {
    const SecretLoad l = loadSecret(p);
    return !l.error.empty() && l.error.find(secret) == std::string::npos && !l.secret.linked() &&
           l.secret.origin == kDefaultServer && l.secret.channelId.empty() && l.secret.login.empty();
}

TEST(none_is_the_default_server) {
    Folder f;
    const SecretLoad l = loadSecret(f.path / "c.json");
    CHECK(l.error.empty() && !l.secret.linked() && l.secret.origin == "https://ch.army");
}

TEST(saves_and_loads) {
    Folder f;
    const fs::path p = f.path / "c.json";
    CHECK(saveSecret(p, full).empty());
#ifdef _WIN32
    const std::string bytes = slurp(p); // encrypted, every part of it
    CHECK(!bytes.empty() && bytes.find(secret) == std::string::npos && bytes.find("emmaly") == std::string::npos);
#else
    struct stat st{};
    CHECK(::stat(p.c_str(), &st) == 0 && (st.st_mode & 07777u) == 0600u);
#endif
    const SecretLoad l = loadSecret(p);
    CHECK(l.error.empty() && l.secret.linked());
    CHECK(l.secret.origin == full.origin && l.secret.channelId == "123" && l.secret.login == "emmaly");
    CHECK(l.secret.token == full.token);
}

TEST(a_server_alone_is_kept) {
    Folder f;
    Secret s = full;
    s.origin = "http://localhost:8080";
    s.forget();
    CHECK(!s.linked() && s.channelId.empty() && s.login.empty());
    CHECK(saveSecret(f.path / "c.json", s).empty());
    const SecretLoad l = loadSecret(f.path / "c.json");
    CHECK(l.error.empty() && l.secret.origin == "http://localhost:8080" && !l.secret.linked());
}

#ifndef _WIN32
TEST(others_must_not_read_it) {
    Folder f;
    const fs::path p = f.path / "c.json";
    CHECK(saveSecret(p, full).empty());
    for (const unsigned mode : {0640u, 0604u, 0620u, 0601u, 0644u, 0666u}) {
        ::chmod(p.c_str(), static_cast<mode_t>(mode));
        CHECK(refused(p));
    }
    ::chmod(p.c_str(), 0400);
    CHECK(loadSecret(p).error.empty());
}
#endif

TEST(only_a_plain_file) {
    Folder f;
    fs::create_directory(f.path / "dir");
    CHECK(refused(f.path / "dir"));
#ifndef _WIN32
    CHECK(saveSecret(f.path / "real", full).empty());
    fs::create_symlink(f.path / "real", f.path / "link");
    CHECK(refused(f.path / "link"));
    CHECK(::mkfifo((f.path / "fifo").c_str(), 0600) == 0);
    CHECK(refused(f.path / "fifo"));
#endif
}

TEST(damage_is_refused) {
    Folder f;
    const fs::path p = f.path / "c.json";
    CHECK(saveSecret(p, full).empty());
    const std::string good = slurp(p);
    for (std::size_t n = 0; n + 2 < good.size(); ++n) {
        put(p, good.substr(0, n));
        CHECK(refused(p));
    }
#ifdef _WIN32
    for (std::size_t n = 0; n < good.size(); ++n) {
        std::string bad = good;
        bad[n] = static_cast<char>(bad[n] ^ 1);
        put(p, bad);
        // Windows does not check every byte of a blob's head. What it opens is
        // whole all the same.
        const SecretLoad l = loadSecret(p);
        CHECK(l.error.empty() ? l.secret.token == full.token && l.secret.origin == full.origin : refused(p));
    }
    put(p, "{\"version\":1}");
    CHECK(refused(p));
#else
    const auto with = [&](std::string from, std::string to) {
        std::string s = good;
        s.replace(s.find(from), from.size(), to);
        return s;
    };
    for (const std::string &bad : {with("https://ch.army", "http://ch.army"), with("https://ch.army", "HTTPS://ch.army"),
                                   with("https://ch.army", "https://ch.army/x"), with("\"123\"", "\"124\""),
                                   with("\"123\"", "\"\""), with("\"emmaly\"", "\"\""), with("cobs_", "xobs_"),
                                   with("\"version\":1", "\"version\":2"), with("\"cobs_123_" + secret + "\"", "\"\""),
                                   good + std::string(20'000, ' ')}) {
        put(p, bad);
        CHECK(refused(p));
    }
#endif
}

#ifndef _WIN32
// This program's own fsync, which can fail for folders.
static bool folderSyncFails = false;
extern "C" int fsync(int fd) {
    struct stat st{};
    if (folderSyncFails && ::fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) {
        errno = EIO;
        return -1;
    }
    return static_cast<int>(::syscall(SYS_fsync, fd));
}

// And its own ftruncate, which can fail.
static bool truncateFails = false;
extern "C" int ftruncate(int fd, off_t length) noexcept {
    if (truncateFails) {
        errno = EIO;
        return -1;
    }
    return static_cast<int>(::syscall(SYS_ftruncate, fd, length));
}

TEST(an_erase_that_cannot_truncate_keeps_the_server_and_no_token) {
    Folder f;
    const fs::path p = f.path / "c.json";
    Secret s = full;
    s.origin = "https://next.ch.army";
    CHECK(saveSecret(p, s).empty());
    s.forget();
    ::chmod(f.path.c_str(), 0500);
    truncateFails = true;
    CHECK(eraseSecret(p, s).empty());
    truncateFails = false;
    ::chmod(f.path.c_str(), 0700);
    const SecretLoad l = loadSecret(p);
    CHECK(l.error.empty() && !l.secret.linked() && l.secret.origin == "https://next.ch.army");
    std::ifstream in(p, std::ios::binary);
    CHECK(std::string((std::istreambuf_iterator<char>(in)), {}).find(secret) == std::string::npos);
}

TEST(a_folder_that_cannot_be_synced_counts_as_saved) {
    Folder f;
    const fs::path p = f.path / "c.json";
    folderSyncFails = true;
    const std::string error = saveSecret(p, full);
    folderSyncFails = false;
    CHECK(error.empty());
    CHECK(loadSecret(p).secret.token == full.token);
}
#endif

TEST(erase_works_in_a_folder_that_cannot_be_written) {
    Folder f;
    const fs::path p = f.path / "c.json";
    CHECK(saveSecret(p, full).empty());
    Secret none = full;
    none.forget();
    platform::lockFolder(f.path);
    CHECK(!saveSecret(p, none).empty());
    CHECK(loadSecret(p).secret.linked());
    CHECK(eraseSecret(p, none).empty());
    const SecretLoad l = loadSecret(p);
    CHECK(l.error.empty() && !l.secret.linked() && l.secret.origin == full.origin);
    platform::lockFolder(f.path, false);
    CHECK(saveSecret(p, full).empty());
    fs::permissions(p, fs::perms::owner_read);
    platform::lockFolder(f.path);
    CHECK(!eraseSecret(p, none).empty());
    CHECK(loadSecret(p).secret.linked());
    CHECK(eraseSecret(f.path / "none.json", none).empty()); // nothing is there to erase
    platform::lockFolder(f.path, false);
    fs::permissions(p, fs::perms::owner_all);
}

TEST(a_save_that_fails_says_so) {
    Folder f;
    const std::string error = saveSecret(f.path / "none" / "c.json", full);
    CHECK(!error.empty() && error.find(secret) == std::string::npos);
}
