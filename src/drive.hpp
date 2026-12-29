// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace cnd {

struct DosError : std::runtime_error {
    DosError(unsigned dos_code, const std::string &what)
        : std::runtime_error(what), code(dos_code) {}
    unsigned code;
};

struct DirEntry {
    std::string name; // 8.3, upper case
    std::uint8_t attributes = 0x20;
    std::uint32_t size = 0;
    std::uint16_t time = 0, date = 0;
};

// Drive C:, on which the game is in C:\CARDRIVE. The game directory is only ever
// read; files opened for writing are copied to the state directory first, and the
// state copy then hides the original. Without a state directory the drive is read-only.
class Drive {
  public:
    Drive(std::filesystem::path game, std::filesystem::path state);
    // The full path that a path means, in upper case and with the drive.
    std::string resolve(std::string_view dos_path) const;
    // The current directory without drive and leading backslash.
    const std::string &directory() const { return directory_; }
    void change_directory(std::string_view dos_path);

    bool exists(std::string_view dos_path) const;
    std::vector<std::uint8_t> load(std::string_view dos_path) const;
    DirEntry stat(std::string_view dos_path) const;
    std::vector<DirEntry> list(std::string_view pattern) const;
    void remove(std::string_view dos_path);
    void rename(std::string_view from, std::string_view to);

    // Host file descriptors, owned by the caller.
    int open(std::string_view dos_path, unsigned access);
    int create(std::string_view dos_path, bool exclusive);

  private:
    std::filesystem::path find(const std::string &name) const; // empty if absent
    std::filesystem::path writable(const std::string &name) const;
    // Where a name is below a host directory. Listings of the game are kept.
    std::filesystem::path descend(const std::filesystem::path &root, std::string_view rest,
                                  bool keep) const;
    std::filesystem::path locate(const std::string &name) const; // also a directory
    // The rest of a resolved name below the game's directory, if it is there.
    std::optional<std::string_view> below_home(std::string_view name) const;
    std::filesystem::path game_, state_;
    static constexpr const char *home = "CARDRIVE";
    std::string directory_ = home; // the current one
    using Listing = std::map<std::string, std::filesystem::path>;
    mutable std::map<std::string, Listing> listings_;
    std::set<std::string> removed_;
};

// A file or directory by its name in any case, or an empty path.
std::filesystem::path find_file(const std::filesystem::path &directory, std::string_view name);

bool wildcard_match(std::string_view pattern, std::string_view name);

} // namespace cnd
