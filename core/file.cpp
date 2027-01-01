// SPDX-License-Identifier: GPL-2.0-or-later
// file.h for POSIX. Windows has file_windows.cpp.
#include "core/file.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace charmy {

namespace {

std::string failed(const char *what) { return std::string(what) + ": " + std::strerror(errno); }

class Fd {
public:
    explicit Fd(int fd) : fd_(fd) {}
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    ~Fd() { close(); }
    int get() const { return fd_; }
    bool close() {
        const int fd = fd_;
        fd_ = -1;
        return fd < 0 || ::close(fd) == 0;
    }

private:
    int fd_;
};

// Temp removes a file unless it was kept.
class Temp {
public:
    explicit Temp(std::string path) : path_(std::move(path)) {}
    Temp(const Temp &) = delete;
    Temp &operator=(const Temp &) = delete;
    ~Temp() {
        if (!kept_) ::unlink(path_.c_str());
    }
    void keep() { kept_ = true; }
    const char *c_str() const { return path_.c_str(); }

private:
    std::string path_;
    bool kept_ = false;
};

std::string writeAll(int fd, std::string_view bytes) {
    while (!bytes.empty()) {
        const ssize_t n = ::write(fd, bytes.data(), bytes.size());
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return failed("write");
        if (n == 0) return "write: nothing written";
        bytes.remove_prefix(static_cast<std::size_t>(n));
    }
    return {};
}

int sync(int fd) {
    int r;
    do r = ::fsync(fd);
    while (r != 0 && errno == EINTR);
    return r;
}

} // namespace

std::string writeFileAtomic(const std::filesystem::path &path, std::string_view bytes) {
    if (path.filename().empty()) return "no file name";
    const std::filesystem::path folder = path.has_parent_path() ? path.parent_path() : ".";

    // Opened first, so that only the last sync can fail after the rename.
    const Fd dir(::open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (dir.get() < 0) return failed("open folder");

    // mkostemp makes a new file, never an existing one, with mode 0600.
    std::string name = (folder / ("." + path.filename().string() + ".XXXXXX")).string();
    Fd file(::mkostemp(name.data(), O_CLOEXEC));
    if (file.get() < 0) return failed("make temporary file");
    Temp temp(std::move(name));

    // Old C libraries made it 0666 less the umask.
    if (::fchmod(file.get(), S_IRUSR | S_IWUSR) != 0) return failed("set mode");
    if (std::string error = writeAll(file.get(), bytes); !error.empty()) return error;
    if (sync(file.get()) != 0) return failed("sync");
    if (!file.close()) return failed("close");
    if (::rename(temp.c_str(), path.c_str()) != 0) return failed("rename");
    temp.keep();
    // Some filesystems cannot sync a folder and say EINVAL.
    if (sync(dir.get()) != 0 && errno != EINVAL) return failed("sync folder");
    return {};
}

FileRead readFile(const std::filesystem::path &path, std::size_t most) {
    // Not a pipe, which would wait for a writer.
    const Fd file(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
    if (file.get() < 0) {
        if (errno == ENOENT) return {{}, true, {}};
        return {{}, false, failed("open")};
    }
    struct stat st{};
    if (::fstat(file.get(), &st) != 0) return {{}, false, failed("look at file")};
    if (!S_ISREG(st.st_mode)) return {{}, false, "not a plain file"};
    FileRead out;
    char buf[16384];
    for (;;) {
        const ssize_t n = ::read(file.get(), buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return {{}, false, failed("read")};
        if (n == 0) return out;
        if (out.bytes.size() + static_cast<std::size_t>(n) > most) return {{}, false, "too large"};
        out.bytes.append(buf, static_cast<std::size_t>(n));
    }
}

std::string keepBadFileAside(const std::filesystem::path &path) {
    struct stat st{};
    if (::lstat(path.c_str(), &st) != 0) return errno == ENOENT ? std::string() : failed("look at bad file");

    // rename would replace a file, so the name is taken first, and refused
    // when something has it. Then rename replaces only the empty file here.
    std::string name = path.string() + ".bad-" + std::to_string(static_cast<long long>(std::time(nullptr)));
    Fd mine(::open(name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR));
    if (mine.get() < 0) return failed("make name for bad file");
    Temp kept(std::move(name));
    if (::rename(path.c_str(), kept.c_str()) != 0) return errno == ENOENT ? std::string() : failed("rename bad file");
    kept.keep();
    return {};
}

} // namespace charmy
