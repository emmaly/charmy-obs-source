// SPDX-License-Identifier: GPL-2.0-or-later
// file.h for Windows.
#include "core/file.h"

#include <algorithm>
#include <ctime>
#include <random>
#include <utility>

#include <windows.h>

namespace charmy {

namespace {

std::string failed(const char *what, DWORD error) { return std::string(what) + ": Windows error " + std::to_string(error); }
std::string failed(const char *what) { return failed(what, ::GetLastError()); }

bool isMissing(DWORD error) { return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND; }

class Handle {
public:
    explicit Handle(HANDLE handle) : handle_(handle) {}
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    ~Handle() { close(); }
    bool good() const { return handle_ != INVALID_HANDLE_VALUE; }
    HANDLE get() const { return handle_; }
    bool close() {
        const HANDLE handle = std::exchange(handle_, INVALID_HANDLE_VALUE);
        return handle == INVALID_HANDLE_VALUE || ::CloseHandle(handle) != 0;
    }

private:
    HANDLE handle_;
};

// Temp removes a file unless it was kept.
class Temp {
public:
    explicit Temp(std::filesystem::path path) : path_(std::move(path)) {}
    Temp(const Temp &) = delete;
    Temp &operator=(const Temp &) = delete;
    ~Temp() {
        if (!kept_) ::DeleteFileW(path_.c_str());
    }
    void keep() { kept_ = true; }
    const wchar_t *c_str() const { return path_.c_str(); }

private:
    std::filesystem::path path_;
    bool kept_ = false;
};

std::string writeAll(HANDLE file, std::string_view bytes) {
    while (!bytes.empty()) {
        DWORD n = 0;
        const auto some = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 1u << 20));
        if (!::WriteFile(file, bytes.data(), some, &n, nullptr)) return failed("write");
        if (n == 0) return "write: nothing written";
        bytes.remove_prefix(n);
    }
    return {};
}

// moveOver replaces to with from. A virus scanner or an indexer may hold either
// one open for a moment, so it is tried again for at most 100 ms.
DWORD moveOver(const wchar_t *from, const wchar_t *to) {
    for (int tries = 0;; ++tries) {
        if (::MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return ERROR_SUCCESS;
        const DWORD error = ::GetLastError();
        if (tries == 5 || (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED)) return error;
        const DWORD at = ::GetFileAttributesW(to);
        if (at != INVALID_FILE_ATTRIBUTES && (at & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY)) != 0) return error;
        ::Sleep(20);
    }
}

} // namespace

std::string writeFileAtomic(const std::filesystem::path &path, std::string_view bytes) {
    if (path.filename().empty()) return "no file name";
    // CREATE_NEW makes a new file, never an existing one.
    std::random_device random;
    std::filesystem::path name = path.parent_path() / ("." + std::to_string(random()) + std::to_string(random()) + ".tmp");
    Handle file(::CreateFileW(name.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file.good()) return failed("make temporary file");
    Temp temp(std::move(name));
    std::string error = writeAll(file.get(), bytes);
    if (error.empty() && !::FlushFileBuffers(file.get())) error = failed("sync");
    // An open file cannot be deleted, so it is closed before temp goes.
    if (!file.close() && error.empty()) error = failed("close");
    if (!error.empty()) return error;
    if (const DWORD moved = moveOver(temp.c_str(), path.c_str()); moved != ERROR_SUCCESS) return failed("rename", moved);
    temp.keep();
    return {};
}

FileRead readFile(const std::filesystem::path &path, std::size_t most) {
    // With backup semantics a folder opens too, and is then told apart.
    const auto open = [&path] {
        return ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    };
    HANDLE opened = open();
    DWORD error = opened == INVALID_HANDLE_VALUE ? ::GetLastError() : ERROR_SUCCESS;
    for (int tries = 0; error == ERROR_SHARING_VIOLATION && tries < 50; ++tries) {
        ::Sleep(20);
        opened = open();
        error = opened == INVALID_HANDLE_VALUE ? ::GetLastError() : ERROR_SUCCESS;
    }
    if (error != ERROR_SUCCESS) {
        if (isMissing(error)) return {{}, true, {}};
        return {{}, false, failed("open", error), error == ERROR_SHARING_VIOLATION};
    }
    const Handle file(opened);
    BY_HANDLE_FILE_INFORMATION info{};
    if (::GetFileType(file.get()) != FILE_TYPE_DISK) return {{}, false, "not a plain file"};
    if (!::GetFileInformationByHandle(file.get(), &info)) return {{}, false, failed("look at file")};
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) return {{}, false, "not a plain file"};
    FileRead out;
    char buf[16384];
    for (;;) {
        DWORD n = 0;
        if (!::ReadFile(file.get(), buf, sizeof buf, &n, nullptr)) {
            const DWORD why = ::GetLastError();
            return {{}, false, failed("read", why), why == ERROR_LOCK_VIOLATION};
        }
        if (n == 0) return out;
        if (out.bytes.size() + n > most) return {{}, false, "too large"};
        out.bytes.append(buf, n);
    }
}

std::string keepBadFileAside(const std::filesystem::path &path) {
    const DWORD at = ::GetFileAttributesW(path.c_str());
    if (at == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = ::GetLastError();
        return isMissing(error) ? std::string() : failed("look at bad file", error);
    }
    if ((at & FILE_ATTRIBUTE_DIRECTORY) != 0) return "rename bad file: it is a folder";
    std::filesystem::path name = path;
    name += ".bad-" + std::to_string(static_cast<long long>(std::time(nullptr)));
    // Without MOVEFILE_REPLACE_EXISTING it never replaces another file.
    if (!::MoveFileExW(path.c_str(), name.c_str(), MOVEFILE_WRITE_THROUGH)) {
        const DWORD error = ::GetLastError();
        return isMissing(error) ? std::string() : failed("rename bad file", error);
    }
    return {};
}

} // namespace charmy
