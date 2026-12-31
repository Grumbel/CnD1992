// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "cpu.hpp"
#include "drive.hpp"
#include "ems.hpp"
#include "keyboard.hpp"
#include "opl.hpp"
#include "pit.hpp"
#include "vga.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <ctime>
#include <deque>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cnd {

// An axis is -1..1, right and down positive. When gamepad is true, gas and
// brake are independent 0..1 triggers.
struct Joystick {
    double x = 0, y = 0;
    double gas = 0, brake = 0;
    bool buttons[2]{};
    bool present = false;
    bool gamepad = false;
    // Reads of port 201h while an axis is in the middle, and how many more or
    // fewer at its limits.
    static constexpr unsigned center = 300, reach = 150;
};

struct MouseState {
    int x = 320, y = 100; // INT 33h virtual coordinates
    int min_x = 0, max_x = 639, min_y = 0, max_y = 199;
    int motion_x = 0, motion_y = 0;
    int visibility = -1;
    unsigned buttons = 0;
    struct {
        unsigned presses = 0, press_x = 0, press_y = 0, releases = 0, release_x = 0, release_y = 0;
    } history[3];
    // The routine that a program wants called, for which of the events, and
    // what has happened since it was.
    std::uint16_t handler_segment = 0, handler_offset = 0, handler_events = 0;
    std::uint16_t events = 0;
};

// A real-mode PC. Cpu runs the guest instructions. Everything the guest
// expects from DOS, the BIOS and the hardware is implemented by the host.
//
// Every interrupt vector starts out pointing at a small stub in segment
// F000h that executes the same INT again. An INT raised by its own stub is a
// request for the host service; any other INT is delivered through the
// guest's vector table. Guest code can therefore hook, chain and far-call
// vectors exactly as it would on a PC.
class Machine : private Cpu::Bus {
  public:
    struct Config {
        unsigned cycles_per_ms = 12000; // instructions per ms
        bool trace = false;
        std::time_t start_time = 0; // local clock presented to the guest
    };
    Machine(Drive &drive, Config config);
    ~Machine();
    Machine(const Machine &) = delete;
    Machine &operator=(const Machine &) = delete;

    // Loads the first program. tail is the command line after its name.
    void start(std::string_view program, std::string_view tail);
    // Runs until the clock reaches target or the last program exits.
    void run_until(std::uint64_t target_us);
    // Between runs: changes Config::cycles_per_ms.
    void speed(unsigned cycles_per_ms) { config_.cycles_per_ms = std::max(cycles_per_ms, 1u); }
    bool exited() const { return exited_; }
    unsigned exit_code() const { return exit_code_; }
    const std::string &program() const { return program_; }
    // Where the image of the program is in memory.
    std::uint16_t load_segment() const { return load_segment_; }

    std::uint64_t now_us() const { return clock_ * 1000000 / Pit::frequency; }
    // The same from within a callback of watch(), where that lags behind.
    std::uint64_t precise_us() const { return now_us() + cpu_.cycles * 1000 / config_.cycles_per_ms; }
    void key(std::uint16_t code, bool down);
    void move_mouse(double x, double y); // 0..1 across the screen
    void mouse_button(unsigned index, bool down);
    Joystick joystick;

    std::vector<std::uint32_t> pixels();
    int width() const { return vga_.width(); }
    int height() const { return vga_.height(); }
    unsigned video_mode() const { return vga_.mode(); }
    std::vector<std::int16_t> take_audio(); // 48 kHz interleaved stereo

    std::vector<std::uint8_t> read(std::uint32_t address, std::size_t size);
    std::string describe_cpu() const;
    // Conventional memory.
    std::span<std::uint8_t> memory() { return {memory_.data(), 0xa0000}; }
    Cpu &cpu() { return cpu_; } // for watches
    Vga &vga() { return vga_; }

  private:
    void interrupt(unsigned number) override;
    std::uint32_t port_in(std::uint16_t port, unsigned size) override;
    void port_out(std::uint16_t port, unsigned size, std::uint32_t value) override;
    std::uint8_t read_window(std::uint32_t address) override;
    void write_window(std::uint32_t address, std::uint8_t value) override;

    // cpu and hardware, machine.cpp
    std::uint16_t reg(Reg id) const { return cpu_.get(id); }
    void reg(Reg id, std::uint16_t value) { cpu_.set(id, value); }
    std::uint8_t reg8(Reg id) const { return std::uint8_t(cpu_.get(id)); }
    void reg8(Reg id, std::uint8_t value) { cpu_.set(id, value); }
    std::uint8_t peek8(std::uint32_t address) const { return const_cast<Cpu &>(cpu_).read8(address); }
    std::uint16_t peek16(std::uint32_t address) const {
        return std::uint16_t(peek8(address) | peek8(address + 1) << 8);
    }
    void poke8(std::uint32_t address, std::uint8_t value) { cpu_.write8(address, value); }
    void poke16(std::uint32_t address, std::uint16_t value) {
        poke8(address, std::uint8_t(value));
        poke8(address + 1, std::uint8_t(value >> 8));
    }
    void write(std::uint32_t address, std::span<const std::uint8_t> data) {
        for (const std::uint8_t byte : data)
            poke8(address++, byte);
    }
    std::string read_string(std::uint32_t address, char terminator = 0) const;
    static std::uint32_t linear(std::uint16_t segment, std::uint16_t offset) {
        return std::uint32_t(segment) * 16 + offset;
    }
    void push(std::uint16_t value);
    void deliver(unsigned vector);
    void sync();
    std::uint8_t port_in8(std::uint16_t port);
    void port_out8(std::uint16_t port, std::uint8_t value);
    void poll_interrupts();
    void log_once(const std::string &message);
    void install_rom();

    // Flags seen by the caller of a host service live in its INT frame.
    void frame_flag(std::uint16_t flag, bool value);
    void wait_and_retry();
    void host_service(unsigned number);
    void idle() { idle_ = cpu_.stop = true; }

    // bios.cpp
    static constexpr std::uint16_t vesa_window = 0x9000; // its code in the ROM segment
    void int10();
    void vesa();
    void int2f();
    void int10_palette();
    void int10_font();
    void int15();
    void int16();
    void int1a();
    void int33();
    void bios_timer();
    void bios_keyboard();
    void set_video_mode(std::uint8_t mode);
    void describe_video_mode(std::uint8_t number);
    void teletype(std::uint8_t character, std::uint8_t color);
    void put_character(std::uint8_t character, std::optional<std::uint8_t> attribute,
                       unsigned column, unsigned row, unsigned page);
    void scroll(bool down);
    void set_cursor(unsigned column, unsigned row, unsigned page);

    // dos.cpp
    struct Handle {
        int fd = -1;
        bool device = false, open = false;
        std::uint16_t owner = 0;
        unsigned access = 0;
        std::string name;
    };
    struct Saved {
        std::array<std::uint16_t, 14> regs{};
        std::string program;
        std::uint16_t psp = 0;       // the parent's current PSP
        std::uint16_t child_psp = 0; // as created by EXEC
    };
    void int21();
    void dos_call(unsigned function);
    void reset_arena();
    std::uint16_t allocate(std::uint16_t paragraphs, std::uint16_t owner, std::uint16_t &largest);
    void release(std::uint16_t segment);
    bool resize(std::uint16_t segment, std::uint16_t paragraphs, std::uint16_t &largest);
    void merge_free(std::uint16_t mcb);
    void check_mcb(std::uint16_t mcb) const;
    void execute(std::string_view program, std::string_view tail, std::uint16_t environment);
    void load_overlay(std::string_view program, std::uint16_t segment, std::uint16_t relocation);
    void make_psp(std::uint16_t segment, std::uint16_t top, std::uint16_t environment,
                  std::string_view tail);
    void terminate(std::uint8_t code, unsigned reason, std::uint16_t keep = 0);
    unsigned new_handle(int fd, std::string name, unsigned access);
    Handle &handle(unsigned number);
    void close_handle(Handle &entry);
    std::vector<std::uint8_t> read_handle(Handle &entry, unsigned count);
    void console(std::uint8_t character);
    void find_next();
    std::uint16_t bios_key_pending() const;
    std::uint16_t take_bios_key();
    std::tm guest_time() const;

    std::vector<std::uint8_t> memory_; // the first megabyte and the high memory area
    Cpu cpu_;
    Drive &drive_;
    Config config_;
    Vga vga_;
    Pit pit_;
    Opl opl_;
    Ems ems_;
    void deliver_mouse_events();
    MouseState mouse_;

    std::uint64_t clock_ = 0;          // PIT ticks, synchronized
    std::uint64_t cycle_fraction_ = 0; // cycles * frequency not yet a tick
    bool idle_ = false;
    std::set<std::string> logged_;

    std::uint8_t pic_mask_ = 0, pic_service_ = 0;
    bool pic_reads_service_ = false;
    std::deque<std::uint8_t> scancodes_;
    std::uint8_t keyboard_data_ = 0;
    bool keyboard_full_ = false;
    std::uint64_t keyboard_next_ = 0;
    unsigned joystick_reads_ = 1000; // since the axes were triggered
    bool extended_ = false;
    std::vector<std::int16_t> speaker_;

    std::vector<Handle> handles_;
    std::vector<Saved> parents_;
    std::string program_;
    std::uint16_t psp_ = 0, dta_segment_ = 0, dta_offset_ = 0, load_segment_ = 0;
    std::uint16_t return_code_ = 0;
    std::uint8_t pending_scan_ = 0;
    bool line_active_ = false;        // AH=0Ah is waiting for more keys
    std::string typed_, typed_ready_; // a line for reads of standard input
    std::uint8_t allocation_strategy_ = 0;
    std::vector<DirEntry> search_;
    bool exited_ = false;
    unsigned exit_code_ = 0;
};

} // namespace cnd
