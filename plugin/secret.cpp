// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/secret.h"

#include "core/file.h"
#include "core/json.h"
#include "core/linkflow.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>

#ifdef _WIN32
#include <windows.h>

#include <dpapi.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace charmy {

namespace {

constexpr std::int64_t kVersion = 1;
constexpr std::size_t kMost = std::size_t{16} << 10;

bool field(const json::Value &v, std::string_view key, std::string &out) {
    const json::Value *f = v.find(key);
    const std::string *s = f ? f->string() : nullptr;
    if (s) out = *s;
    return s != nullptr;
}

std::optional<Secret> read(std::string_view bytes) {
    const json::ParseResult parsed = json::parse(bytes, {kMost, 4});
    const json::Value *version = parsed.value.find("version");
    if (!version || version->integer() != kVersion) return std::nullopt;
    Secret s;
    if (!field(parsed.value, "server", s.origin) || !field(parsed.value, "channel_id", s.channelId) ||
        !field(parsed.value, "channel", s.login) || !field(parsed.value, "token", s.token))
        return std::nullopt;
    const ServerResult server = parseServer(s.origin);
    if (!server.server || server.server->origin() != s.origin) return std::nullopt;
    if (s.token.empty()) {
        if (!s.channelId.empty() || !s.login.empty()) return std::nullopt;
    } else if (tokenChannel(s.token) != s.channelId || s.channelId.empty() || !usableLogin(s.login)) {
        return std::nullopt;
    }
    return s;
}

std::string encode(const Secret &secret) {
    json::Object o;
    o.push_back({"version", kVersion});
    o.push_back({"server", secret.origin});
    o.push_back({"channel_id", secret.channelId});
    o.push_back({"channel", secret.login});
    o.push_back({"token", secret.token});
    return json::write(o) + "\n";
}

SecretLoad refused(const char *why) { return {Secret{}, why}; }

#ifdef _WIN32

// protect and unprotect give nothing on a failure.
std::optional<std::string> protect(std::string_view bytes) {
    DATA_BLOB in{static_cast<DWORD>(bytes.size()), reinterpret_cast<BYTE *>(const_cast<char *>(bytes.data()))}, out{};
    if (!::CryptProtectData(&in, L"Charmy for OBS", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return std::nullopt;
    const std::unique_ptr<BYTE, decltype(&::LocalFree)> owned(out.pbData, ::LocalFree);
    return std::string(reinterpret_cast<const char *>(out.pbData), out.cbData);
}

std::optional<std::string> unprotect(std::string_view bytes) {
    DATA_BLOB in{static_cast<DWORD>(bytes.size()), reinterpret_cast<BYTE *>(const_cast<char *>(bytes.data()))}, out{};
    if (!::CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return std::nullopt;
    const std::unique_ptr<BYTE, decltype(&::LocalFree)> owned(out.pbData, ::LocalFree);
    std::string plain(reinterpret_cast<const char *>(out.pbData), out.cbData);
    ::SecureZeroMemory(out.pbData, out.cbData);
    return plain;
}

#else

struct Fd {
    int fd;
    explicit Fd(int f) : fd(f) {}
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    ~Fd() {
        if (fd >= 0) ::close(fd);
    }
};

// readAll returns false on an error, or past the most a file may hold.
bool readAll(int fd, std::string &into) {
    char buf[4096];
    for (;;) {
        const ssize_t n = ::read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return n == 0;
        into.append(buf, static_cast<std::size_t>(n));
        if (into.size() > kMost) return false;
    }
}

#endif

} // namespace

#ifdef _WIN32

SecretLoad loadSecret(const std::filesystem::path &path) {
    const FileRead file = readFile(path, kMost);
    if (file.missing) return {};
    if (!file.error.empty()) return refused("The saved connection could not be read. Connect again.");
    // Another user's file, another computer's, and a changed one all fail here.
    const std::optional<std::string> plain = unprotect(file.bytes);
    std::optional<Secret> s = plain ? read(*plain) : std::nullopt;
    if (!s) return refused("The saved connection is damaged, or another user's. Connect again.");
    return {std::move(*s), {}};
}

std::string saveSecret(const std::filesystem::path &path, const Secret &secret) {
    const std::optional<std::string> bytes = protect(encode(secret));
    if (!bytes) return "Windows could not encrypt it";
    return writeFileAtomic(path, *bytes);
}

std::string eraseSecret(const std::filesystem::path &path, const Secret &secret) {
    const std::string error = saveSecret(path, secret);
    if (error.empty()) return {};
    const HANDLE file = ::CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD why = ::GetLastError();
        return why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND ? std::string() : error; // no file, so no token
    }
    std::unique_ptr<void, decltype(&::CloseHandle)> owned(file, ::CloseHandle);
    LARGE_INTEGER size{};
    if (!::GetFileSizeEx(file, &size) || size.QuadPart > static_cast<LONGLONG>(kMost)) return error;
    // Written over to the old end first, so the token is gone even when the file
    // cannot then be cut.
    const std::string bytes = protect(encode(secret)).value_or(std::string());
    std::string over = bytes;
    over.resize(std::max(over.size(), static_cast<std::size_t>(size.QuadPart)), '\0');
    DWORD n = 0;
    const bool whole = ::WriteFile(file, over.data(), static_cast<DWORD>(over.size()), &n, nullptr) && n == over.size();
    LARGE_INTEGER end{};
    if (whole) end.QuadPart = static_cast<LONGLONG>(bytes.size());
    const bool cut = ::SetFilePointerEx(file, end, nullptr, FILE_BEGIN) && ::SetEndOfFile(file);
    (void)::FlushFileBuffers(file);
    if (bytes.empty()) { // Windows could not encrypt: an empty file would read as a damaged one
        owned.reset();
        (void)::DeleteFileW(path.c_str());
    }
    return whole || cut ? std::string() : error;
}

#else

SecretLoad loadSecret(const std::filesystem::path &path) {
    const Fd file(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    if (file.fd < 0) {
        if (errno == ENOENT) return {};
        return refused("The saved connection could not be opened. Connect again.");
    }
    struct stat st{};
    if (::fstat(file.fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid())
        return refused("The saved connection is not a file of yours. Connect again.");
    if ((st.st_mode & (S_IRWXG | S_IRWXO)) != 0)
        return refused("The saved connection could be read by other users, so it was not used. Connect again.");
    std::string bytes;
    if (!readAll(file.fd, bytes)) return refused("The saved connection could not be read. Connect again.");
    std::optional<Secret> s = read(bytes);
    if (!s) return refused("The saved connection is damaged. Connect again.");
    return {std::move(*s), {}};
}

std::string saveSecret(const std::filesystem::path &path, const Secret &secret) {
    const std::string bytes = encode(secret);
    std::string error = writeFileAtomic(path, bytes);
    if (error.empty()) return {};
    // Only the last sync may have failed, and then the new file is in place.
    const Fd file(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    std::string now;
    if (file.fd >= 0 && readAll(file.fd, now) && now == bytes) return {};
    return error;
}

std::string eraseSecret(const std::filesystem::path &path, const Secret &secret) {
    const std::string error = saveSecret(path, secret);
    if (error.empty()) return {};
    const Fd file(::open(path.c_str(), O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    if (file.fd < 0) return errno == ENOENT ? std::string() : error; // no file, so no token
    struct stat st{};
    if (::fstat(file.fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > static_cast<off_t>(kMost)) return error;
    // Written over first, with spaces to the old end, so the server is kept and
    // the token is gone even when the file cannot then be cut. Where the write
    // is cut short, the whole file is emptied.
    const std::string bytes = encode(secret);
    std::string over = bytes;
    over.resize(std::max(over.size(), static_cast<std::size_t>(st.st_size)), ' ');
    std::string_view rest = over;
    while (!rest.empty()) {
        const ssize_t n = ::write(file.fd, rest.data(), rest.size());
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        rest.remove_prefix(static_cast<std::size_t>(n));
    }
    const int cut = ::ftruncate(file.fd, rest.empty() ? static_cast<off_t>(bytes.size()) : 0);
    (void)::fsync(file.fd);
    return rest.empty() || cut == 0 ? std::string() : error;
}

#endif

} // namespace charmy
