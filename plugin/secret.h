// SPDX-License-Identifier: GPL-2.0-or-later
// The server and the token, kept in one file only the user can read.
#pragma once

#include "core/server.h"

#include <filesystem>
#include <string>

namespace charmy {

// kSecretFile is the file's name. On Windows the whole file is encrypted with
// DPAPI, for this Windows user on this computer.
#ifdef _WIN32
inline constexpr const char *kSecretFile = "connection.dat";
#else
inline constexpr const char *kSecretFile = "connection.json";
#endif

struct Secret {
    std::string origin{kDefaultServer};
    std::string channelId; // these three are all set, or all empty
    std::string login;
    std::string token;

    bool linked() const { return !token.empty(); }
    // forget drops the token and its channel, and keeps the server.
    void forget() { *this = Secret{origin, {}, {}, {}}; }
};

struct SecretLoad {
    Secret secret;
    std::string error; // "" when loaded, or when there is no file
};

// loadSecret refuses a file that others can read or write, one that is not the
// user's own plain file, and one that does not read exactly as saveSecret
// wrote it. A refused file gives the default server and no token. No error
// holds anything from the file. On Windows, what DPAPI opens for this user
// stands in for the first two.
SecretLoad loadSecret(const std::filesystem::path &path);

// saveSecret returns an error, or "". An error means the file is as it was: a
// file in place that may not survive a power cut counts as saved.
[[nodiscard]] std::string saveSecret(const std::filesystem::path &path, const Secret &secret);

// eraseSecret saves a secret that holds no token. Where no new file can be
// made, it writes over the old one, so the token does not stay. An error means
// the old file, or some of it, may still be there. The server is lost only when
// there is no file to write over, the write is cut short, or Windows cannot
// encrypt it: the file is then removed.
[[nodiscard]] std::string eraseSecret(const std::filesystem::path &path, const Secret &secret);

} // namespace charmy
