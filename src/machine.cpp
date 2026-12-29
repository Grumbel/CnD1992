// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "machine.hpp"
#include "font8x8_basic.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <stdexcept>

namespace cnd {
namespace {
constexpr std::uint16_t rom = 0xf000, ems_driver = 0xf800;
// The host's stub for each interrupt, in the ROM segment.
constexpr std::uint16_t stubs = 0x1000, stub_size = 16;
constexpr std::uint16_t mouse_code = 0xa000, mouse_values = 0x40;
constexpr std::uint16_t font_offset = 0xfa6e; // where the IBM ROM keeps it

std::string hex(unsigned value, int digits = 4) {
    char text[16];
    std::snprintf(text, sizeof text, "%0*X", digits, value);
    return text;
}
} // namespace

Machine::Machine(Drive &drive, Config config)
    : memory_(Cpu::memory_size + 8), cpu_(memory_.data(), *this), drive_(drive), config_(config) {
    if (!config_.cycles_per_ms)
        throw std::runtime_error("cycles must not be zero");
    install_rom();
}

Machine::~Machine() {
    for (auto &entry : handles_)
        close_handle(entry);
}

std::uint8_t Machine::read_window(std::uint32_t address) {
    if (address < 0xb0000)
        return vga_.read(std::uint16_t(address));
    if (address >= Ems::frame)
        return ems_.read(address);
    return memory_[address];
}

void Machine::write_window(std::uint32_t address, std::uint8_t value) {
    if (address < 0xb0000)
        vga_.write(std::uint16_t(address), value);
    else if (address >= Ems::frame)
        ems_.write(address, value);
    else
        memory_[address] = value;
}

void Machine::log_once(const std::string &message) {
    if (logged_.insert(message).second)
        std::cerr << "carndriver: " << message << " at " << describe_cpu() << '\n';
}

std::vector<std::uint8_t> Machine::read(std::uint32_t address, std::size_t size) {
    std::vector<std::uint8_t> data(size);
    for (auto &byte : data)
        byte = peek8(address++);
    return data;
}

std::string Machine::read_string(std::uint32_t address, char terminator) const {
    std::string text;
    while (text.size() < 65535) {
        const char c = char(peek8(address++));
        if (c == terminator)
            break;
        text += c;
    }
    return text;
}

std::string Machine::describe_cpu() const {
    return program_ + " " + hex(reg(Reg::cs)) + ":" + hex(reg(Reg::ip)) +
           " AX=" + hex(reg(Reg::ax)) + " BX=" + hex(reg(Reg::bx)) +
           " CX=" + hex(reg(Reg::cx)) + " DX=" + hex(reg(Reg::dx)) +
           " SI=" + hex(reg(Reg::si)) + " DI=" + hex(reg(Reg::di)) +
           " BP=" + hex(reg(Reg::bp)) + " DS=" + hex(reg(Reg::ds)) +
           " ES=" + hex(reg(Reg::es)) + " SS:SP=" + hex(reg(Reg::ss)) + ":" +
           hex(reg(Reg::sp));
}

void Machine::install_rom() {
    for (unsigned n = 0; n < 256; ++n) {
        std::vector<std::uint8_t> code{0xcd, std::uint8_t(n)};
        if (n == 8)
            code.insert(code.end(), {0xcd, 0x1c}); // user timer hook
        if (n == 8 || n == 9)
            code.insert(code.end(), {0x50, 0xb0, 0x20, 0xe6, 0x20, 0x58}); // EOI
        code.push_back(0xcf);
        const std::uint16_t offset = stubs + n * stub_size;
        write(linear(rom, offset), code);
        // Leave the user range empty; programs test it for resident drivers.
        const bool empty = (n >= 0x60 && n < 0x70) || n >= 0x78;
        poke16(n * 4, empty ? 0 : offset);
        poke16(n * 4 + 2, empty ? 0 : rom);
    }
    // The mouse's interrupt calls a program's handler with the registers that
    // deliver_mouse_events() leaves behind this code.
    constexpr std::uint8_t mouse[]{0x60,
                                   0x1e,
                                   0x06, // PUSHA; PUSH DS; PUSH ES
                                   0x2e,
                                   0xa1,
                                   mouse_values,
                                   mouse_code >> 8, // MOV AX, CS:[events]
                                   0x2e,
                                   0x8b,
                                   0x1e,
                                   mouse_values + 2,
                                   mouse_code >> 8, // MOV BX, CS:[buttons]
                                   0x2e,
                                   0x8b,
                                   0x0e,
                                   mouse_values + 4,
                                   mouse_code >> 8, // MOV CX, CS:[x]
                                   0x2e,
                                   0x8b,
                                   0x16,
                                   mouse_values + 6,
                                   mouse_code >> 8, // MOV DX, CS:[y]
                                   0x2e,
                                   0x8b,
                                   0x36,
                                   mouse_values + 8,
                                   mouse_code >> 8, // MOV SI, CS:[motion x]
                                   0x2e,
                                   0x8b,
                                   0x3e,
                                   mouse_values + 10,
                                   mouse_code >> 8, // MOV DI, CS:[motion y]
                                   0x2e,
                                   0xff,
                                   0x1e,
                                   mouse_values + 12,
                                   mouse_code >> 8, // CALL FAR CS:[handler]
                                   0x07,
                                   0x1f,
                                   0x61,
                                   0xcf}; // POP ES; POP DS; POPA; IRET
    static_assert(sizeof mouse <= mouse_values);
    write(linear(rom, mouse_code), mouse);
    poke16(0x74 * 4, mouse_code);
    for (unsigned c = 0; c < 256; ++c) {
        std::array<std::uint8_t, 8> rows{};
        for (unsigned y = 0; y < 8; ++y)
            for (unsigned bit = 0; bit < 8 && c < 128; ++bit)
                rows[y] |= ((font8x8_basic[c][y] >> bit) & 1) << (7 - bit);
        // CP437 shades, blocks and box lines. A line character is described
        // by the arms it has: up 1, down 2, left 4, right 8.
        constexpr std::uint8_t arms[]{3,  7,  7,  7,  6,  6,  7,  3,  6,  5,  5,  5,  6,  9,
                                      13, 14, 11, 12, 15, 11, 11, 9,  10, 13, 14, 11, 12, 15,
                                      13, 13, 14, 14, 9,  9,  10, 10, 15, 15, 5,  10};
        if (c >= 0xb0 && c <= 0xb2)
            for (unsigned y = 0; y < 8; ++y)
                rows[y] = c == 0xb0   ? (y & 1 ? 0x88 : 0x22)
                          : c == 0xb1 ? (y & 1 ? 0xaa : 0x55)
                                      : (y & 1 ? 0x77 : 0xdd);
        else if (c >= 0xb3 && c <= 0xda) {
            const unsigned arm = arms[c - 0xb3];
            for (unsigned y = 0; y < 8; ++y)
                rows[y] = ((arm & 1 && y <= 3) || (arm & 2 && y >= 3) ? 0x18 : 0) |
                          (y == 3 ? (arm & 4 ? 0xf8 : 0) | (arm & 8 ? 0x1f : 0) : 0);
        } else if (c >= 0xdb && c <= 0xdf)
            for (unsigned y = 0; y < 8; ++y)
                rows[y] = c == 0xdb   ? 255
                          : c == 0xdc ? (y >= 4 ? 255 : 0)
                          : c == 0xdd ? 0xf0
                          : c == 0xde ? 0x0f
                                      : (y < 4 ? 255 : 0);
        vga_.glyph(c, rows);
        const auto at =
            c < 128 ? linear(rom, font_offset) + c * 8 : linear(rom, 0x4000) + (c - 128) * 8;
        write(at, rows);
        write(linear(rom, 0x5000) + c * 8, rows);
        std::array<std::uint8_t, 14> tall14{};
        std::array<std::uint8_t, 16> tall16{};
        for (unsigned y = 0; y < 14; ++y)
            tall14[y] = rows[y * 8 / 14];
        for (unsigned y = 0; y < 16; ++y)
            tall16[y] = rows[y / 2];
        write(linear(rom, 0x6000) + c * 14, tall14);
        write(linear(rom, 0x7000) + c * 16, tall16);
    }
    // The driver of expanded memory, which programs know by its name.
    const std::uint8_t driver[]{0xcd, 0x67, 0xcf, 0,   0,   0,   0,   0,   0,
                                0,    'E',  'M',  'M', 'X', 'X', 'X', 'X', '0'};
    write(linear(ems_driver, 0), driver);
    poke16(0x67 * 4, 0);
    poke16(0x67 * 4 + 2, ems_driver);
    // MOV AX, 4F05h; INT 10h; RETF: what VESA modes give to programs for changing banks.
    const std::uint8_t change_bank[]{0xb8, 0x05, 0x4f, 0xcd, 0x10, 0xcb};
    write(linear(rom, vesa_window), change_bank);
    poke16(0x1f * 4, 0x4000);
    poke16(0x43 * 4, font_offset);
    const std::uint8_t reset[]{0xf4, 0, 0, 0, 0, '0', '1', '/', '0', '1', '/', '9', '1', 0, 0xfc};
    write(linear(rom, 0xfff0), reset);

    // BIOS data area.
    poke16(0x410, 0x1021); // 80x25 color, joystick
    poke16(0x413, 640);
    poke16(0x41a, 0x1e);
    poke16(0x41c, 0x1e);
    poke16(0x480, 0x1e);
    poke16(0x482, 0x3e);
    std::tm now = guest_time();
    const std::uint32_t ticks =
        std::uint32_t((now.tm_hour * 3600 + now.tm_min * 60 + now.tm_sec) * 1193182ull / 65536);
    poke16(0x46c, std::uint16_t(ticks));
    poke16(0x46e, std::uint16_t(ticks >> 16));
    set_video_mode(3);
}

// ---------------------------------------------------------------- time

void Machine::sync() {
    const std::uint64_t scaled = cpu_.cycles * Pit::frequency + cycle_fraction_;
    const std::uint64_t rate = config_.cycles_per_ms * 1000ull;
    const std::uint64_t ticks = scaled / rate;
    cycle_fraction_ = scaled % rate;
    cpu_.budget -= std::min(cpu_.budget, cpu_.cycles);
    cpu_.cycles = 0;
    clock_ += ticks;
    pit_.advance(ticks);
}

void Machine::poll_interrupts() {
    if (!keyboard_full_ && !scancodes_.empty() && clock_ >= keyboard_next_) {
        keyboard_data_ = scancodes_.front();
        scancodes_.pop_front();
        keyboard_full_ = true;
        // One byte per millisecond, about what a keyboard sends.
        keyboard_next_ = clock_ + Pit::frequency / 1000;
    }
    if (!(reg(Reg::flags) & flag_interrupt))
        return;
    if (pit_.pending() && !(pic_mask_ & 1) && !(pic_service_ & 1)) {
        pit_.acknowledge();
        pic_service_ |= 1;
        deliver(8);
    } else if (keyboard_full_ && !(pic_mask_ & 2) && !(pic_service_ & 3)) {
        keyboard_full_ = false;
        pic_service_ |= 2;
        deliver(9);
    } else if (mouse_.events && !pic_service_) {
        deliver_mouse_events();
        deliver(0x74);
    }
}

void Machine::deliver_mouse_events() {
    const std::uint16_t values[]{
        mouse_.events,           std::uint16_t(mouse_.buttons),  std::uint16_t(mouse_.x),
        std::uint16_t(mouse_.y), std::uint16_t(mouse_.motion_x), std::uint16_t(mouse_.motion_y),
        mouse_.handler_offset,   mouse_.handler_segment};
    for (unsigned i = 0; i < std::size(values); ++i)
        poke16(linear(rom, mouse_code + mouse_values + 2 * i), values[i]);
    mouse_.events = 0;
}

void Machine::run_until(std::uint64_t target_us) {
    const std::uint64_t target = target_us * Pit::frequency / 1000000;
    const std::uint64_t rate = config_.cycles_per_ms * 1000ull;
    while (!exited_ && clock_ < target) {
        poll_interrupts();
        // Stop at the next timer edge. While an interrupt waits for the
        // guest to become ready, look again every 20 us.
        std::uint64_t ticks = std::min(target - clock_, pit_.until_irq());
        if (pit_.pending() || keyboard_full_ || !scancodes_.empty() || mouse_.events)
            ticks = std::min<std::uint64_t>(ticks, 24);
        ticks = std::max<std::uint64_t>(ticks, 1);
        cpu_.budget =
            std::max<std::uint64_t>(1, (ticks * rate + Pit::frequency - 1) / Pit::frequency);
        idle_ = false;
        try {
            cpu_.run();
        } catch (const std::exception &error) {
            throw std::runtime_error(std::string(error.what()) + " at " + describe_cpu());
        }
        if (idle_ && cpu_.cycles < cpu_.budget)
            cpu_.cycles = cpu_.budget;
        sync();
    }
}

// ---------------------------------------------------------------- interrupts

void Machine::push(std::uint16_t value) {
    const std::uint16_t sp = reg(Reg::sp) - 2;
    poke16(linear(reg(Reg::ss), sp), value);
    reg(Reg::sp, sp);
}

void Machine::deliver(unsigned vector) {
    const auto offset = peek16(vector * 4), segment = peek16(vector * 4 + 2);
    if (!offset && !segment)
        throw std::runtime_error("INT " + hex(vector, 2) + " has no handler");
    const auto flags = reg(Reg::flags);
    push(flags);
    push(reg(Reg::cs));
    push(reg(Reg::ip));
    reg(Reg::flags, flags & ~(flag_interrupt | flag_trap));
    reg(Reg::cs, segment);
    reg(Reg::ip, offset);
}

void Machine::interrupt(unsigned number) {
    // Only a vector's own stub asks for the host service. The timer stub also
    // raises INT 1Ch, which belongs to the guest if it hooked that.
    const auto cs = reg(Reg::cs), ip = reg(Reg::ip);
    if ((cs == rom && ip == stubs + number * stub_size + 2) ||
        (cs == ems_driver && ip == 2 && number == 0x67))
        host_service(number);
    else
        deliver(number);
}

void Machine::frame_flag(std::uint16_t flag, bool value) {
    const auto address = linear(reg(Reg::ss), reg(Reg::sp) + 4);
    const auto flags = peek16(address);
    poke16(address, value ? flags | flag : flags & ~flag);
}

void Machine::wait_and_retry() {
    // Run the stub's INT again once something has had a chance to happen.
    reg(Reg::ip, reg(Reg::ip) - 2);
    reg(Reg::flags, reg(Reg::flags) | flag_interrupt);
    idle();
}

void Machine::host_service(unsigned number) {
    switch (number) {
    case 0x00:
        std::cerr << "carndriver: divide error at " << describe_cpu() << '\n';
        terminate(255, 0);
        break;
    case 0x08:
        bios_timer();
        break;
    case 0x09:
        bios_keyboard();
        break;
    case 0x10:
        int10();
        break;
    case 0x11:
        reg(Reg::ax, peek16(0x410));
        break;
    case 0x12:
        reg(Reg::ax, peek16(0x413));
        break;
    case 0x15:
        int15();
        break;
    case 0x16:
        int16();
        break;
    case 0x1a:
        int1a();
        break;
    case 0x20:
        terminate(0, 0);
        break;
    case 0x21:
        int21();
        break;
    case 0x28: // DOS idle
        idle();
        break;
    case 0x2f:
        int2f();
        break;
    case 0x33:
        int33();
        break;
    case 0x67:
        ems_.call(cpu_);
        break;
    case 0x06:
        throw std::runtime_error("invalid opcode");
    case 0x01:
    case 0x02:
    case 0x03:
    case 0x04:
    case 0x05:
    case 0x07:
    case 0x0a:
    case 0x0b:
    case 0x0c:
    case 0x0d:
    case 0x0e:
    case 0x0f:
    case 0x1b:
    case 0x1c:
    case 0x23:
    case 0x70:
    case 0x74:
    case 0x75:
        break;
    default:
        log_once("unhandled INT " + hex(number, 2) + " AX=" + hex(reg(Reg::ax)));
        frame_flag(flag_carry, true);
    }
}

// ---------------------------------------------------------------- ports

std::uint32_t Machine::port_in(std::uint16_t port, unsigned size) {
    sync();
    std::uint32_t value = 0;
    for (unsigned i = 0; i < size; ++i)
        value |= std::uint32_t(port_in8(std::uint16_t(port + i))) << (8 * i);
    return value;
}
void Machine::port_out(std::uint16_t port, unsigned size, std::uint32_t value) {
    sync();
    for (unsigned i = 0; i < size; ++i)
        port_out8(std::uint16_t(port + i), std::uint8_t(value >> (8 * i)));
}

std::uint8_t Machine::port_in8(std::uint16_t port) {
    if (vga_.handles_port(port))
        return vga_.in(port, now_us());
    if ((port >= 0x40 && port <= 0x43) || port == 0x61)
        return pit_.in(port);
    switch (port) {
    case 0x20:
        return pic_reads_service_ ? pic_service_ : 0;
    case 0x21:
        return pic_mask_;
    case 0x60:
        if (keyboard_full_ && (pic_mask_ & 2))
            keyboard_full_ = false; // polled without IRQ 1
        return keyboard_data_;
    case 0x64:
        return 0x14 | (keyboard_full_ ? 1 : 0);
    case 0x201: {
        // Each axis is a one-shot whose length follows the stick. Software
        // times it by counting reads, so count reads as well: the result then
        // does not depend on the emulated speed.
        const unsigned reads = joystick_reads_ < 1000 ? joystick_reads_++ : 1000;
        auto running = [&](double axis) {
            return reads < unsigned(std::lround(Joystick::center +
                                                Joystick::reach * std::clamp(axis, -1.0, 1.0)));
        };
        if (!joystick.present)
            return 0xff;
        return 0xc0 | (joystick.buttons[0] ? 0 : 0x10) | (joystick.buttons[1] ? 0 : 0x20) | 8 | 4 |
                (running(joystick.x) ? 1 : 0) | (running(joystick.y) ? 2 : 0);
    }
    case 0x388:
    case 0x389:
        return opl_.in(port, now_us());
    default:
        break;
    }
    log_once("read of absent port " + hex(port));
    return 0xff;
}

void Machine::port_out8(std::uint16_t port, std::uint8_t value) {
    if (vga_.handles_port(port)) {
        vga_.out(port, value);
        return;
    }
    if ((port >= 0x40 && port <= 0x43) || port == 0x61) {
        pit_.out(port, value);
        // The next timer edge may have moved closer than the current slice.
        if (port == 0x40)
            cpu_.stop = true;
        return;
    }
    switch (port) {
    case 0x20:
        if ((value & 0x18) == 8) { // OCW3
            if (value & 2)
                pic_reads_service_ = value & 1;
            return;
        }
        if (value == 0x20) // Non-specific EOI ends the highest priority.
            pic_service_ &= pic_service_ - 1;
        else if ((value & 0xf8) == 0x60)
            pic_service_ &= ~(1 << (value & 7));
        if (pit_.pending() || keyboard_full_ || !scancodes_.empty())
            cpu_.stop = true;
        return;
    case 0x21:
        pic_mask_ = value;
        return;
    case 0x201:
        joystick_reads_ = 0;
        return;
    case 0x388:
    case 0x389:
        opl_.out(port, value, now_us());
        return;
    default:
        break;
    }
    log_once("write to absent port " + hex(port));
}

// ---------------------------------------------------------------- host side

void Machine::key(std::uint16_t code, bool down) {
    if (scancodes_.size() > 64)
        return;
    if (code >> 8)
        scancodes_.push_back(code >> 8);
    scancodes_.push_back((code & 0x7f) | (down ? 0 : 0x80));
}

void Machine::move_mouse(double x, double y) {
    const int nx = std::clamp(int(x * 640), mouse_.min_x, mouse_.max_x);
    const int rows = vga_.text_mode() ? 200 : vga_.height();
    const int ny = std::clamp(int(y * rows), mouse_.min_y, mouse_.max_y);
    mouse_.motion_x += nx - mouse_.x;
    mouse_.motion_y += ny - mouse_.y;
    if (nx != mouse_.x || ny != mouse_.y)
        mouse_.events |= mouse_.handler_events & 1;
    mouse_.x = nx;
    mouse_.y = ny;
}

void Machine::mouse_button(unsigned index, bool down) {
    if (index > 2 || bool(mouse_.buttons & (1 << index)) == down)
        return;
    mouse_.buttons ^= 1 << index;
    mouse_.events |= mouse_.handler_events & (1 << (1 + 2 * index + !down));
    auto &h = mouse_.history[index];
    ++(down ? h.presses : h.releases);
    (down ? h.press_x : h.release_x) = mouse_.x;
    (down ? h.press_y : h.release_y) = mouse_.y;
}

std::vector<std::uint32_t> Machine::pixels() {
    auto image = vga_.pixels(read(0xb8000, 32768));
    if (mouse_.visibility >= 0) {
        // The driver's default arrow, drawn on the host copy only.
        const int w = vga_.width(), h = vga_.height();
        const int mx = mouse_.x * w / 640, my = vga_.text_mode() ? mouse_.y * 2 : mouse_.y;
        for (int y = 0; y < 11; ++y)
            for (int x = 0; x <= y && x < 8; ++x)
                if (mx + x < w && my + y < h && (y < 8 || x < 11 - y))
                    image[std::size_t(my + y) * w + mx + x] =
                        x == 0 || x == y || y == 10 ? 0xff000000 : 0xffffffff;
    }
    return image;
}

std::vector<std::int16_t> Machine::take_audio() {
    auto audio = opl_.take_audio(now_us());
    const auto fresh = pit_.take_audio();
    speaker_.insert(speaker_.end(), fresh.begin(), fresh.end());
    // Both streams follow the same clock but round differently.
    const std::size_t frames = std::min(audio.size() / 2, speaker_.size());
    for (std::size_t i = 0; i < frames; ++i)
        for (unsigned side = 0; side < 2; ++side) {
            auto &sample = audio[i * 2 + side];
            sample = std::int16_t(std::clamp(int(sample) + speaker_[i], -32768, 32767));
        }
    speaker_.erase(speaker_.begin(), speaker_.begin() + std::ptrdiff_t(frames));
    return audio;
}

} // namespace cnd
