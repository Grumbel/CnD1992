// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <array>
#include <bitset>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>

namespace cnd {

enum class Reg {
    // In the order of the instruction encoding.
    ax, cx, dx, bx, sp, bp, si, di,
    al, cl, dl, bl, ah, ch, dh, bh,
    es, cs, ss, ds, fs, gs,
    ip, flags,
};

inline constexpr std::uint16_t flag_carry = 1, flag_parity = 4, flag_adjust = 0x10,
                               flag_zero = 0x40, flag_sign = 0x80, flag_trap = 0x100,
                               flag_interrupt = 0x200, flag_direction = 0x400,
                               flag_overflow = 0x800;

// An interpreter for a 386 in real mode, without a coprocessor, protected mode,
// segment limits or the trap flag. Each instruction takes one cycle, and so does each
// repetition of a string instruction.
class Cpu {
  public:
    // What is outside of the processor. The functions may change registers.
    struct Bus {
        virtual ~Bus() = default;
        // INT n with IP behind the instruction, or an exception with IP at it.
        virtual void interrupt(unsigned number) = 0;
        virtual std::uint32_t port_in(std::uint16_t port, unsigned size) = 0;
        virtual void port_out(std::uint16_t port, unsigned size, std::uint32_t value) = 0;
        // Memory from A0000h up to F0000h: graphics and expanded memory.
        virtual std::uint8_t read_window(std::uint32_t address) = 0;
        virtual void write_window(std::uint32_t address, std::uint8_t value) = 0;
    };
    static constexpr std::uint32_t window = 0xa0000, window_size = 0x50000;
    static constexpr std::uint32_t memory_size = 0x110000; // with the high memory area

    // memory has memory_size bytes, and a few more.
    Cpu(std::uint8_t *memory, Bus &bus) : memory_(memory), bus_(bus) {}

    // Runs until cycles reaches budget or stop is set, but not between a load of
    // SS and the instruction after it. At least one instruction runs.
    void run();
    std::uint64_t cycles = 0, budget = 0;
    bool stop = false;

    std::uint16_t get(Reg reg) const;
    void set(Reg reg, std::uint16_t value);
    std::uint32_t wide(unsigned index) const { return r_[index]; } // EAX and so on
    void wide(unsigned index, std::uint32_t value) { r_[index] = value; }

    std::uint8_t read8(std::uint32_t address) {
        if (address - window < window_size) [[unlikely]]
            return bus_.read_window(address);
        return memory_[address];
    }
    void write8(std::uint32_t address, std::uint8_t value) {
        if (address - window < window_size) [[unlikely]]
            bus_.write_window(address, value);
        else
            memory_[address] = value;
    }

    // Calls back just before the instruction at a linear address runs. The callback
    // may change registers, also CS:IP. Not to be changed from within a callback.
    using Watch = std::function<void()>;
    void watch(std::uint32_t address, Watch callback);
    void unwatch(std::uint32_t address);
    void clear_watches();

  private:
    template <class T> T read(std::uint32_t address);
    template <class T> void write(std::uint32_t address, T value);
    template <class T> T fetch();
    template <class T> T get_reg(unsigned index) const;
    template <class T> void set_reg(unsigned index, T value);
    template <class T> T get_rm();
    template <class T> void set_rm(T value);
    template <class T> void push(T value);
    template <class T> T pop();
    template <class T> void set_result(T value);
    template <class T> T alu(unsigned operation, T a, T b);
    template <class T> T shift(unsigned operation, T value, unsigned count);
    template <class T> T double_shift(bool right, T value, T filler, unsigned count);
    template <class T> void bit_operation(unsigned operation, bool by_register);
    template <class T> void group3();
    template <class T> void group5();
    template <class T> bool divide(bool is_signed, T divisor);
    template <class T> void multiply(bool is_signed, T factor);
    template <class T> void string(unsigned opcode);
    template <class T> void ordinary(unsigned opcode);
    template <class T> void extended();

    void step();
    void decode();
    void address16(unsigned mod);
    void address32(unsigned mod);
    void load_segment(unsigned index, std::uint16_t value);
    bool condition(unsigned code) const;
    void jump(bool taken, std::int32_t distance);
    void fault(unsigned number);
    std::uint16_t get_flags() const;
    void set_flags(std::uint16_t value);
    std::uint32_t effective() const { return base_[ea_segment_] + ea_; }

    std::uint8_t *memory_;
    Bus &bus_;
    std::uint32_t r_[8]{};
    std::uint16_t segment_[6]{};
    std::uint32_t base_[6]{};
    std::uint16_t ip_ = 0, start_ = 0; // start_ is that of the instruction

    // ZF, SF and PF as the result that they describe.
    std::uint32_t zero_ = 1, sign_ = 0;
    std::uint8_t parity_ = 1;
    bool carry_ = false, overflow_ = false, adjust_ = false;
    std::uint16_t others_ = 0; // the rest, in place

    // The instruction.
    int override_ = -1, repeat_ = 0; // of the segment; 0, F2h or F3h
    bool wide_ = false, wide_address_ = false, shadow_ = false;
    unsigned reg_ = 0, rm_ = 0;
    bool in_memory_ = false;
    unsigned ea_segment_ = 0;
    std::uint32_t ea_ = 0;

    std::map<std::uint32_t, Watch> watches_;
    std::bitset<4096> filter_; // by the low bits of the address
    bool watching_ = false;
};

} // namespace cnd
