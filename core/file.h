// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

namespace charmy {

// writeFileAtomic replaces path with bytes, whole or not at all, readable by
// the user alone from the moment it exists. It returns an error, or "" when
// the bytes are safely on disk. On an error the old file is left as it was,
// except when the very last step (syncing the folder) fails: then the new file
// is in place and whole, but may not survive a power cut. A symbolic link at
// path is replaced, not followed.
// On Windows the file takes its folder's permissions: in the user's profile, that
// is the user, the system, and administrators.
[[nodiscard]] std::string writeFileAtomic(const std::filesystem::path &path, std::string_view bytes);

struct FileRead {
    std::string bytes;
    bool missing = false; // there is no file, which is no error
    std::string error;
    bool busy = false; // with an error: another program has it open, so it may be a good file
};

// readFile reads a plain file of at most this many bytes. On Windows it waits up
// to a second for a program that has the file open and shares it with nobody.
FileRead readFile(const std::filesystem::path &path, std::size_t most);

// keepBadFileAside renames a damaged file to path + ".bad-<unix time>", so it
// is not saved over. It never replaces another file. It returns an error, or
// "" when the file was kept or there was none. On an error, do not save.
[[nodiscard]] std::string keepBadFileAside(const std::filesystem::path &path);

} // namespace charmy
