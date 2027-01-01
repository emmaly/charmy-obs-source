// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/file.h"
#include "tests/check.h"
#include "tests/platform.h"

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#ifdef _WIN32
#include <thread>

#include <windows.h>
#else
#include <csignal>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using charmy::keepBadFileAside;
using charmy::writeFileAtomic;

struct Folder {
    fs::path path = platform::makeFolder();
    Folder() = default;
    Folder(const Folder &) = delete;
    Folder &operator=(const Folder &) = delete;
    ~Folder() {
        std::error_code ignored;
        platform::lockFolder(path, false);
        fs::remove_all(path, ignored);
    }
    std::ptrdiff_t count() const { return std::distance(fs::directory_iterator(path), fs::directory_iterator()); }
};

static std::string slurp(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// root may write anywhere.
static bool locksHold() {
#ifdef _WIN32
    return true;
#else
    return geteuid() != 0;
#endif
}

#ifndef _WIN32
static unsigned mode(const fs::path &p) {
    struct stat st{};
    return ::stat(p.c_str(), &st) == 0 ? st.st_mode & 07777u : 0u;
}
#endif

TEST(writes_and_replaces) {
    Folder f;
    const std::string bytes("a\0b\n", 4);
    CHECK(writeFileAtomic(f.path / "p", "old").empty());
    CHECK(writeFileAtomic(f.path / "p", bytes).empty());
    CHECK(slurp(f.path / "p") == bytes);
    CHECK(writeFileAtomic(f.path / "p", "").empty());
    CHECK(slurp(f.path / "p").empty());
    CHECK(f.count() == 1);
}

#ifndef _WIN32
TEST(saved_file_is_0600) {
    Folder f;
    const auto old = umask(0);
    CHECK(writeFileAtomic(f.path / "p", "x").empty());
    CHECK(mode(f.path / "p") == 0600);
    std::ofstream(f.path / "q") << "old";
    CHECK(mode(f.path / "q") == 0666);
    CHECK(writeFileAtomic(f.path / "q", "x").empty());
    CHECK(mode(f.path / "q") == 0600);
    umask(old);
}
#endif

TEST(failed_save_leaves_old_file) {
    Folder f;
    CHECK(writeFileAtomic(f.path / "p", "old").empty());

#ifndef _WIN32
    // A write that stops partway, as on a full disk.
    struct rlimit before{};
    getrlimit(RLIMIT_FSIZE, &before);
    auto handler = std::signal(SIGXFSZ, SIG_IGN);
    struct rlimit small = before;
    small.rlim_cur = 4;
    setrlimit(RLIMIT_FSIZE, &small);
    const std::string error = writeFileAtomic(f.path / "p", "much longer than four");
    setrlimit(RLIMIT_FSIZE, &before);
    std::signal(SIGXFSZ, handler);
    CHECK(!error.empty());
    CHECK(slurp(f.path / "p") == "old");
    CHECK(f.count() == 1);
#endif

    if (locksHold()) {
        platform::lockFolder(f.path);
        CHECK(!writeFileAtomic(f.path / "p", "new").empty());
        CHECK(slurp(f.path / "p") == "old");
        platform::lockFolder(f.path, false);
    }
}

TEST(failed_rename_leaves_no_temp) {
    Folder f;
    fs::create_directory(f.path / "p");
    std::ofstream(f.path / "p" / "keep") << "x";
    CHECK(!writeFileAtomic(f.path / "p", "new").empty());
    CHECK(slurp(f.path / "p" / "keep") == "x");
    CHECK(f.count() == 1);
}

TEST(a_file_only_to_be_read_is_not_replaced_on_windows) {
    Folder f;
    CHECK(writeFileAtomic(f.path / "p", "old").empty());
    fs::permissions(f.path / "p", fs::perms::owner_read);
#ifdef _WIN32
    CHECK(!writeFileAtomic(f.path / "p", "new").empty());
    CHECK(slurp(f.path / "p") == "old");
#else
    CHECK(writeFileAtomic(f.path / "p", "new").empty()); // the folder decides
#endif
    CHECK(f.count() == 1);
    fs::permissions(f.path / "p", fs::perms::owner_all);
}

#ifdef _WIN32
TEST(a_file_another_program_holds) {
    Folder f;
    CHECK(writeFileAtomic(f.path / "p", "good").empty());
    const auto hold = [&f] { return ::CreateFileW((f.path / "p").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr); };
    HANDLE held = hold();
    CHECK(held != INVALID_HANDLE_VALUE);
    const charmy::FileRead busy = charmy::readFile(f.path / "p", 9);
    CHECK(busy.busy && !busy.missing && !busy.error.empty() && busy.bytes.empty());
    std::thread letsGo([held] {
        ::Sleep(200);
        ::CloseHandle(held);
    });
    const charmy::FileRead waited = charmy::readFile(f.path / "p", 9);
    letsGo.join();
    CHECK(waited.error.empty() && !waited.busy && waited.bytes == "good");
}
#endif

TEST(names_beyond_ascii) {
    Folder f;
    const fs::path folder = f.path / fs::path(u8"Zoë 猫");
    fs::create_directory(folder);
    CHECK(writeFileAtomic(folder / "p", "x").empty());
    CHECK(charmy::readFile(folder / "p", 9).bytes == "x");
    CHECK(keepBadFileAside(folder / "p").empty());
    CHECK(charmy::readFile(folder / "p", 9).missing);
}

TEST(missing_folder_fails) {
    Folder f;
    CHECK(!writeFileAtomic(f.path / "none" / "p", "x").empty());
    CHECK(!writeFileAtomic({}, "x").empty());
}

TEST(reads_whole_or_says_why) {
    Folder f;
    const std::string bytes("a\0b", 3);
    CHECK(writeFileAtomic(f.path / "p", bytes).empty());
    const auto read = charmy::readFile(f.path / "p", 3);
    CHECK(read.bytes == bytes && !read.missing && read.error.empty());
    const auto big = charmy::readFile(f.path / "p", 2);
    CHECK(big.bytes.empty() && !big.error.empty());
    const auto none = charmy::readFile(f.path / "none", 9);
    CHECK(none.missing && none.error.empty());
    CHECK(!charmy::readFile(f.path, 9).error.empty());
#ifndef _WIN32
    CHECK(mkfifo((f.path / "pipe").c_str(), 0600) == 0);
    CHECK(!charmy::readFile(f.path / "pipe", 9).error.empty());
#endif
}

TEST(bad_file_kept_aside) {
    Folder f;
    std::ofstream(f.path / "p") << "bad";
    const auto before = std::time(nullptr);
    CHECK(keepBadFileAside((f.path / "p").string()).empty());
    const auto after = std::time(nullptr);
    CHECK(!fs::exists(f.path / "p"));
    CHECK(f.count() == 1);
    const std::string kept = fs::directory_iterator(f.path)->path().filename().string();
    CHECK(kept.starts_with("p.bad-"));
    CHECK(kept.size() > 6 && std::all_of(kept.begin() + 6, kept.end(), [](char c) { return c >= '0' && c <= '9'; }));
    const auto at = std::strtoll(kept.c_str() + 6, nullptr, 10);
    CHECK(at >= before && at <= after);
    CHECK(slurp(f.path / kept) == "bad");
}

TEST(keeping_aside_never_overwrites) {
    Folder f;
    std::ofstream(f.path / "p") << "new bad";
    const auto now = std::time(nullptr);
    for (int i = 0; i < 5; ++i) std::ofstream(f.path / ("p.bad-" + std::to_string(now + i))) << "old bad";
    CHECK(!keepBadFileAside((f.path / "p").string()).empty());
    CHECK(slurp(f.path / "p") == "new bad");
    for (int i = 0; i < 5; ++i) CHECK(slurp(f.path / ("p.bad-" + std::to_string(now + i))) == "old bad");
    CHECK(f.count() == 6);
}

TEST(missing_file_is_not_damage) {
    Folder f;
    CHECK(keepBadFileAside((f.path / "p").string()).empty());
    CHECK(f.count() == 0);
}

TEST(failed_keeping_aside_is_reported) {
    Folder f;
    fs::create_directory(f.path / "p"); // a folder cannot be renamed onto a file
    CHECK(!keepBadFileAside((f.path / "p").string()).empty());
    CHECK(fs::is_directory(f.path / "p"));
    CHECK(f.count() == 1);
    if (locksHold()) {
        std::ofstream(f.path / "q") << "bad";
        platform::lockFolder(f.path);
        CHECK(!keepBadFileAside((f.path / "q").string()).empty());
        CHECK(slurp(f.path / "q") == "bad");
    }
}
