// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ems.hpp"
#include "cpu.hpp"
#include <algorithm>
#include <iostream>

namespace cnd {
namespace {
// What a call returns in AH.
enum : std::uint8_t {
    ok = 0, bad_handle = 0x83, bad_function = 0x84, no_handles = 0x85, still_saved = 0x86,
    too_many = 0x87, not_free = 0x88, no_pages = 0x89, bad_logical = 0x8a, bad_physical = 0x8b,
    saved_twice = 0x8d, not_saved = 0x8e, bad_subfunction = 0x8f,
};
} // namespace

unsigned Ems::free_pages() const { return unsigned(std::count(used_.begin(), used_.end(), false)); }

std::uint8_t Ems::map(Handle &handle, unsigned logical, unsigned physical) {
    if (physical >= mapped_.size())
        return bad_physical;
    if (logical == 0xffff)
        mapped_[physical] = -1;
    else if (logical >= handle.pages.size())
        return bad_logical;
    else
        mapped_[physical] = handle.pages[logical];
    return ok;
}

std::uint8_t Ems::resize(Handle &handle, unsigned count) {
    if (count > page_count)
        return too_many;
    if (count > handle.pages.size() + free_pages())
        return not_free;
    while (handle.pages.size() > count) {
        used_[std::size_t(handle.pages.back())] = false;
        handle.pages.pop_back();
    }
    for (unsigned page = 0; handle.pages.size() < count; ++page)
        if (!used_[page]) {
            used_[page] = true;
            handle.pages.push_back(int(page));
        }
    return ok;
}

void Ems::call(Cpu &cpu) {
    const unsigned function = cpu.get(Reg::ah), al = cpu.get(Reg::al);
    const auto bx = cpu.get(Reg::bx), dx = cpu.get(Reg::dx);
    const auto result = [&](std::uint8_t code) { cpu.set(Reg::ah, code); };
    const auto found = handles_.find(dx);
    // Those that take a handle in DX.
    const bool takes_handle = function == 0x44 || function == 0x45 || function == 0x47 ||
                              function == 0x48 || function == 0x4c || function == 0x50 ||
                              function == 0x51 || function == 0x53;
    if (takes_handle && found == handles_.end())
        return result(bad_handle);
    switch (function) {
    case 0x40:
        return result(ok);
    case 0x41:
        cpu.set(Reg::bx, frame >> 4);
        return result(ok);
    case 0x42:
        cpu.set(Reg::bx, std::uint16_t(free_pages()));
        cpu.set(Reg::dx, page_count);
        return result(ok);
    case 0x43: {
        if (!bx)
            return result(no_pages);
        std::uint16_t number = 1;
        while (handles_.contains(number))
            ++number;
        if (number > 254)
            return result(no_handles);
        Handle handle;
        if (const auto code = resize(handle, bx))
            return result(code);
        handles_.emplace(number, std::move(handle));
        cpu.set(Reg::dx, number);
        return result(ok);
    }
    case 0x44:
        return result(map(found->second, bx, al));
    case 0x45:
        if (found->second.has_saved)
            return result(still_saved);
        resize(found->second, 0);
        handles_.erase(found);
        return result(ok);
    case 0x46:
        cpu.set(Reg::al, 0x40);
        return result(ok);
    case 0x47:
        if (found->second.has_saved)
            return result(saved_twice);
        found->second.saved = mapped_;
        found->second.has_saved = true;
        return result(ok);
    case 0x48:
        if (!found->second.has_saved)
            return result(not_saved);
        mapped_ = found->second.saved;
        found->second.has_saved = false;
        return result(ok);
    case 0x4b:
        cpu.set(Reg::bx, std::uint16_t(handles_.size()));
        return result(ok);
    case 0x4c:
        cpu.set(Reg::bx, std::uint16_t(found->second.pages.size()));
        return result(ok);
    case 0x50: { // several pages, by the number of the window or its segment
        std::uint32_t at = cpu.get(Reg::ds) * 16u + cpu.get(Reg::si);
        const auto word = [&](std::uint32_t from) { return cpu.read8(from) | cpu.read8(from + 1) << 8; };
        if (al > 1)
            return result(bad_subfunction);
        for (unsigned i = 0; i < cpu.get(Reg::cx); ++i, at += 4) {
            unsigned window = unsigned(word(at + 2));
            if (al == 1)
                window = window % 0x400 || window < frame >> 4 ? 4 : (window - (frame >> 4)) / 0x400;
            if (const auto code = map(found->second, unsigned(word(at)), window))
                return result(code);
        }
        return result(ok);
    }
    case 0x51: {
        const auto code = resize(found->second, bx);
        cpu.set(Reg::bx, std::uint16_t(found->second.pages.size()));
        return result(code);
    }
    case 0x53: {
        const std::uint32_t at = al ? cpu.get(Reg::ds) * 16u + cpu.get(Reg::si)
                                    : cpu.get(Reg::es) * 16u + cpu.get(Reg::di);
        for (unsigned i = 0; i < 8; ++i)
            if (al)
                found->second.name[i] = cpu.read8(at + i);
            else
                cpu.write8(at + i, found->second.name[i]);
        return result(ok);
    }
    default:
        std::cerr << "carndriver: unhandled EMS function " << std::hex << function << std::dec << '\n';
        return result(bad_function);
    }
}

} // namespace cnd
