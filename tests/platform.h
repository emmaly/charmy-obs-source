// SPDX-License-Identifier: GPL-2.0-or-later
// What the tests need of the system: folders of their own, a folder nothing can
// be made in, and a program to talk to.
#pragma once

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <string>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace platform {

inline std::filesystem::path unusedPath() {
    std::random_device random;
    return std::filesystem::temp_directory_path() / ("charmy-obs-" + std::to_string(random()) + std::to_string(random()));
}

inline std::filesystem::path makeFolder() {
    const std::filesystem::path path = unusedPath();
    if (!std::filesystem::create_directory(path)) std::abort();
    std::filesystem::permissions(path, std::filesystem::perms::owner_all);
    return path;
}

// lockFolder lets no file be made in or taken out of a folder. What is there
// can still be written.
inline void lockFolder(const std::filesystem::path &path, bool locked = true) {
#ifdef _WIN32
    // WD makes files, AD folders, and DC takes them out. S-1-1-0 is everyone.
    const std::string change = locked ? " /deny *S-1-1-0:(WD,AD,DC)" : " /remove:d *S-1-1-0";
    if (std::system(("icacls \"" + path.string() + "\"" + change + " >nul").c_str()) != 0) std::abort();
#else
    using std::filesystem::perms;
    std::filesystem::permissions(path, locked ? perms::owner_read | perms::owner_exec : perms::owner_all);
#endif
}

// Program runs with its standard input and output held here.
class Program {
public:
#ifdef _WIN32
    Program(const std::string &path, const std::string &first, const std::string &second) {
        SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
        HANDLE childIn = nullptr, childOut = nullptr;
        if (!::CreatePipe(&childIn, &in_, &inherit, 0) || !::CreatePipe(&out_, &childOut, &inherit, 0)) std::abort();
        ::SetHandleInformation(in_, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation(out_, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOA start{};
        start.cb = sizeof start;
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdInput = childIn;
        start.hStdOutput = childOut;
        start.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);
        PROCESS_INFORMATION made{};
        std::string line = "\"" + path + "\" \"" + first + "\" \"" + second + "\"";
        if (!::CreateProcessA(nullptr, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &start, &made)) std::abort();
        ::CloseHandle(made.hThread);
        ::CloseHandle(childIn);
        ::CloseHandle(childOut);
        process_ = made.hProcess;
    }
    ~Program() {
        ::CloseHandle(out_);
        ::CloseHandle(process_);
    }
    // end ends it, so that read comes to an end.
    void end() {
        ::CloseHandle(in_);
        ::TerminateProcess(process_, 1);
        ::WaitForSingleObject(process_, INFINITE);
    }
    bool write(std::string_view bytes) {
        DWORD n = 0;
        return ::WriteFile(in_, bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr) && n == bytes.size();
    }
    // read gives 0 at the end.
    std::size_t read(char *into, std::size_t most) {
        DWORD n = 0;
        return ::ReadFile(out_, into, static_cast<DWORD>(most), &n, nullptr) ? n : 0;
    }

private:
    HANDLE process_ = nullptr, in_ = nullptr, out_ = nullptr;
#else
    Program(const std::string &path, const std::string &first, const std::string &second) {
        int in[2], out[2];
        if (::pipe2(in, O_CLOEXEC) != 0 || ::pipe2(out, O_CLOEXEC) != 0) std::abort();
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, in[0], 0);
        posix_spawn_file_actions_adddup2(&actions, out[1], 1);
        std::string name = path, one = first, two = second;
        char *argv[] = {name.data(), one.data(), two.data(), nullptr};
        if (posix_spawn(&process_, path.c_str(), &actions, nullptr, argv, environ) != 0) std::abort();
        posix_spawn_file_actions_destroy(&actions);
        ::close(in[0]);
        ::close(out[1]);
        in_ = in[1];
        out_ = out[0];
    }
    ~Program() { ::close(out_); }
    // end ends it, so that read comes to an end.
    void end() {
        ::close(in_);
        ::kill(process_, SIGKILL);
        int status = 0;
        ::waitpid(process_, &status, 0);
    }
    bool write(std::string_view bytes) { return ::write(in_, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size()); }
    // read gives 0 at the end.
    std::size_t read(char *into, std::size_t most) {
        const ssize_t n = ::read(out_, into, most);
        return n > 0 ? static_cast<std::size_t>(n) : 0;
    }

private:
    pid_t process_ = 0;
    int in_ = -1, out_ = -1;
#endif

public:
    Program(const Program &) = delete;
    Program &operator=(const Program &) = delete;
};

} // namespace platform
