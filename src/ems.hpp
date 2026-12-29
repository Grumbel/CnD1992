// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <vector>

namespace cnd {
class Cpu;

// Expanded memory: 4 MB behind INT 67h, of which four pages of 16K show in the
// page frame.
class Ems {
  public:
    static constexpr std::uint32_t frame = 0xe0000, page_size = 0x4000;
    static constexpr unsigned page_count = 256;

    Ems() : memory_(page_count * page_size), used_(page_count) { mapped_.fill(-1); }

    void call(Cpu &cpu); // INT 67h
    // Addresses from frame on, up to 64K later.
    std::uint8_t read(std::uint32_t address) const {
        const int page = mapped_[(address - frame) / page_size];
        return page < 0 ? 0xff : memory_[unsigned(page) * page_size + address % page_size];
    }
    void write(std::uint32_t address, std::uint8_t value) {
        const int page = mapped_[(address - frame) / page_size];
        if (page >= 0)
            memory_[unsigned(page) * page_size + address % page_size] = value;
    }

  private:
    using Mapping = std::array<int, 4>;
    struct Handle {
        std::vector<int> pages;
        Mapping saved{};
        bool has_saved = false;
        std::array<std::uint8_t, 8> name{};
    };
    std::uint8_t map(Handle &handle, unsigned logical, unsigned physical);
    std::uint8_t resize(Handle &handle, unsigned count);
    unsigned free_pages() const;

    std::vector<std::uint8_t> memory_;
    std::vector<bool> used_;
    Mapping mapped_;
    std::map<std::uint16_t, Handle> handles_;
};

} // namespace cnd
