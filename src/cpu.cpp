// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cpu.hpp"
#include <algorithm>
#include <bit>
#include <type_traits>

namespace cnd {
namespace {
enum { AX, CX, DX, BX, SP, BP, SI, DI };
enum { ES, CS, SS, DS, FS, GS };
template <class T> constexpr unsigned bits = sizeof(T) * 8;
template <class T> using Signed = std::make_signed_t<T>;
template <class T>
using Double = std::conditional_t<sizeof(T) == 1, std::uint16_t,
                                  std::conditional_t<sizeof(T) == 2, std::uint32_t, std::uint64_t>>;
template <class T> bool top(T value) { return value >> (bits<T> - 1); }
} // namespace

// ---------------------------------------------------------------- memory and registers

template <class T> T Cpu::read(std::uint32_t address) {
    if (address - window + sizeof(T) - 1 < window_size + sizeof(T) - 1) [[unlikely]] {
        T value = 0;
        for (unsigned i = 0; i < sizeof(T); ++i)
            value |= T(T(read8(address + i)) << (8 * i));
        return value;
    }
    T value;
    std::memcpy(&value, memory_ + address, sizeof value);
    return value;
}

template <class T> void Cpu::write(std::uint32_t address, T value) {
    if (address - window + sizeof(T) - 1 < window_size + sizeof(T) - 1) [[unlikely]] {
        for (unsigned i = 0; i < sizeof(T); ++i)
            write8(address + i, std::uint8_t(value >> (8 * i)));
        return;
    }
    std::memcpy(memory_ + address, &value, sizeof value);
}

template <class T> T Cpu::fetch() {
    const T value = read<T>(base_[CS] + ip_);
    ip_ = std::uint16_t(ip_ + sizeof(T));
    return value;
}

template <class T> T Cpu::get_reg(unsigned index) const {
    if constexpr (sizeof(T) == 1)
        return T(r_[index & 3] >> (index & 4 ? 8 : 0));
    else
        return T(r_[index]);
}

template <class T> void Cpu::set_reg(unsigned index, T value) {
    if constexpr (sizeof(T) == 1) {
        const unsigned shift = index & 4 ? 8 : 0;
        r_[index & 3] = (r_[index & 3] & ~(0xffu << shift)) | std::uint32_t(value) << shift;
    } else if constexpr (sizeof(T) == 2)
        r_[index] = (r_[index] & 0xffff0000) | value;
    else
        r_[index] = value;
}

template <class T> T Cpu::get_rm() {
    return in_memory_ ? read<T>(effective()) : get_reg<T>(rm_);
}
template <class T> void Cpu::set_rm(T value) {
    if (in_memory_)
        write<T>(effective(), value);
    else
        set_reg<T>(rm_, value);
}

template <class T> void Cpu::push(T value) {
    const auto sp = std::uint16_t(r_[SP] - sizeof(T));
    write<T>(base_[SS] + sp, value);
    set_reg<std::uint16_t>(SP, sp);
}
template <class T> T Cpu::pop() {
    const auto sp = std::uint16_t(r_[SP]);
    const T value = read<T>(base_[SS] + sp);
    set_reg<std::uint16_t>(SP, std::uint16_t(sp + sizeof(T)));
    return value;
}

void Cpu::load_segment(unsigned index, std::uint16_t value) {
    segment_[index] = value;
    base_[index] = std::uint32_t(value) << 4;
}

std::uint16_t Cpu::get(Reg reg) const {
    const auto n = unsigned(reg);
    if (reg <= Reg::di)
        return std::uint16_t(r_[n]);
    if (reg <= Reg::bh)
        return get_reg<std::uint8_t>(n - unsigned(Reg::al));
    if (reg <= Reg::gs)
        return segment_[n - unsigned(Reg::es)];
    return reg == Reg::ip ? ip_ : get_flags();
}

void Cpu::set(Reg reg, std::uint16_t value) {
    const auto n = unsigned(reg);
    if (reg <= Reg::di)
        set_reg<std::uint16_t>(n, value);
    else if (reg <= Reg::bh)
        set_reg<std::uint8_t>(n - unsigned(Reg::al), std::uint8_t(value));
    else if (reg <= Reg::gs)
        load_segment(n - unsigned(Reg::es), value);
    else if (reg == Reg::ip)
        ip_ = value;
    else
        set_flags(value);
}

// ---------------------------------------------------------------- flags

std::uint16_t Cpu::get_flags() const {
    return std::uint16_t(others_ | 2 | (carry_ ? flag_carry : 0) |
                         (std::popcount(parity_) & 1 ? 0 : flag_parity) |
                         (adjust_ ? flag_adjust : 0) | (zero_ ? 0 : flag_zero) |
                         (sign_ >> 31 ? flag_sign : 0) | (overflow_ ? flag_overflow : 0));
}

void Cpu::set_flags(std::uint16_t value) {
    carry_ = value & flag_carry;
    parity_ = value & flag_parity ? 0 : 1;
    adjust_ = value & flag_adjust;
    zero_ = value & flag_zero ? 0 : 1;
    sign_ = value & flag_sign ? 0x80000000 : 0;
    overflow_ = value & flag_overflow;
    others_ = value & 0x7700;
}

template <class T> void Cpu::set_result(T value) {
    zero_ = value;
    sign_ = std::uint32_t(value) << (32 - bits<T>);
    parity_ = std::uint8_t(value);
}

bool Cpu::condition(unsigned code) const {
    bool value = false;
    const bool sign = sign_ >> 31;
    switch (code >> 1 & 7) {
    case 0: value = overflow_; break;
    case 1: value = carry_; break;
    case 2: value = !zero_; break;
    case 3: value = carry_ || !zero_; break;
    case 4: value = sign; break;
    case 5: value = !(std::popcount(parity_) & 1); break;
    case 6: value = sign != overflow_; break;
    case 7: value = !zero_ || sign != overflow_; break;
    }
    return value != bool(code & 1);
}

// ---------------------------------------------------------------- arithmetic

template <class T> T Cpu::alu(unsigned operation, T a, T b) {
    T r = 0;
    switch (operation) {
    case 0:   // ADD
    case 2: { // ADC
        const auto sum = std::uint64_t(a) + b + (operation == 2 && carry_);
        r = T(sum);
        carry_ = sum >> bits<T> & 1;
        overflow_ = top<T>(T((a ^ r) & (b ^ r)));
        adjust_ = (a ^ b ^ r) >> 4 & 1;
        break;
    }
    case 3:   // SBB
    case 5:   // SUB
    case 7: { // CMP
        const auto difference = std::uint64_t(a) - b - (operation == 3 && carry_);
        r = T(difference);
        carry_ = difference >> bits<T> & 1;
        overflow_ = top<T>(T((a ^ b) & (a ^ r)));
        adjust_ = (a ^ b ^ r) >> 4 & 1;
        break;
    }
    default:
        r = operation == 1 ? a | b : operation == 4 ? a & b : a ^ b;
        carry_ = overflow_ = adjust_ = false;
    }
    set_result<T>(r);
    return r;
}

template <class T> T Cpu::shift(unsigned operation, T value, unsigned count) {
    constexpr unsigned n = bits<T>;
    count &= 31;
    if (!count)
        return value;
    T r = value;
    switch (operation) {
    case 0: // ROL
        r = std::rotl(value, int(count % n));
        carry_ = r & 1;
        overflow_ = top<T>(r) != carry_;
        return r;
    case 1: // ROR
        r = std::rotr(value, int(count % n));
        carry_ = top<T>(r);
        overflow_ = top<T>(r) != bool(r >> (n - 2) & 1);
        return r;
    case 2: // RCL
        for (unsigned i = count % (n + 1); i; --i) {
            const bool out = top<T>(r);
            r = T(r << 1 | T(carry_));
            carry_ = out;
        }
        overflow_ = top<T>(r) != carry_;
        return r;
    case 3: // RCR
        for (unsigned i = count % (n + 1); i; --i) {
            const bool out = r & 1;
            r = T(r >> 1 | T(T(carry_) << (n - 1)));
            carry_ = out;
        }
        overflow_ = top<T>(r) != bool(r >> (n - 2) & 1);
        return r;
    case 5: // SHR
        carry_ = std::uint64_t(value) >> (count - 1) & 1;
        r = T(std::uint64_t(value) >> count);
        overflow_ = top<T>(value);
        break;
    case 7: { // SAR
        const std::int64_t wide = Signed<T>(value);
        carry_ = wide >> (count - 1) & 1;
        r = T(wide >> count);
        overflow_ = false;
        break;
    }
    default: { // SHL
        const auto wide = std::uint64_t(value) << count;
        carry_ = wide >> n & 1;
        r = T(wide);
        overflow_ = top<T>(r) != carry_;
    }
    }
    adjust_ = false;
    set_result<T>(r);
    return r;
}

template <class T> T Cpu::double_shift(bool right, T value, T filler, unsigned count) {
    constexpr unsigned n = bits<T>;
    count &= 31;
    if (!count)
        return value;
    if (count > n) // undefined
        count -= n;
    T r = 0;
    if (right) {
        const auto wide = std::uint64_t(filler) << n | value;
        carry_ = wide >> (count - 1) & 1;
        r = T(wide >> count);
    } else {
        const auto wide = std::uint64_t(value) << n | filler;
        carry_ = wide >> (2 * n - count) & 1;
        r = T(wide >> (n - count));
    }
    overflow_ = top<T>(T(r ^ value));
    adjust_ = false;
    set_result<T>(r);
    return r;
}

template <class T> void Cpu::multiply(bool is_signed, T factor) {
    const T a = get_reg<T>(AX);
    const auto product = is_signed ? Double<T>(std::int64_t(Signed<T>(a)) * Signed<T>(factor))
                                   : Double<T>(Double<T>(a) * factor);
    const T low = T(product), high = T(product >> bits<T>);
    if constexpr (sizeof(T) == 1)
        set_reg<std::uint16_t>(AX, product);
    else {
        set_reg<T>(AX, low);
        set_reg<T>(DX, high);
    }
    carry_ = overflow_ = is_signed ? high != T(top<T>(low) ? ~T(0) : 0) : high != 0;
}

template <class T> bool Cpu::divide(bool is_signed, T divisor) {
    Double<T> dividend;
    if constexpr (sizeof(T) == 1)
        dividend = get_reg<std::uint16_t>(AX);
    else
        dividend = Double<T>(Double<T>(get_reg<T>(DX)) << bits<T> | get_reg<T>(AX));
    if (!divisor)
        return false;
    T quotient, remainder;
    if (is_signed) {
        const auto a = std::int64_t(Signed<Double<T>>(dividend)), b = std::int64_t(Signed<T>(divisor));
        if (b == -1 && a == INT64_MIN)
            return false;
        const auto q = a / b;
        if (q != Signed<T>(T(q)))
            return false;
        quotient = T(q);
        remainder = T(a % b);
    } else {
        const auto q = dividend / divisor;
        if (q > T(~T(0)))
            return false;
        quotient = T(q);
        remainder = T(dividend % divisor);
    }
    if constexpr (sizeof(T) == 1)
        set_reg<std::uint16_t>(AX, std::uint16_t(remainder << 8 | quotient));
    else {
        set_reg<T>(AX, quotient);
        set_reg<T>(DX, remainder);
    }
    return true;
}

// ---------------------------------------------------------------- operands

void Cpu::address16(unsigned mod) {
    std::uint16_t at = 0;
    ea_segment_ = DS;
    switch (rm_) {
    case 0: at = std::uint16_t(r_[BX] + r_[SI]); break;
    case 1: at = std::uint16_t(r_[BX] + r_[DI]); break;
    case 2: at = std::uint16_t(r_[BP] + r_[SI]); ea_segment_ = SS; break;
    case 3: at = std::uint16_t(r_[BP] + r_[DI]); ea_segment_ = SS; break;
    case 4: at = std::uint16_t(r_[SI]); break;
    case 5: at = std::uint16_t(r_[DI]); break;
    case 6:
        if (mod == 0)
            at = fetch<std::uint16_t>();
        else {
            at = std::uint16_t(r_[BP]);
            ea_segment_ = SS;
        }
        break;
    case 7: at = std::uint16_t(r_[BX]); break;
    }
    if (mod == 1)
        at = std::uint16_t(at + std::int8_t(fetch<std::uint8_t>()));
    else if (mod == 2)
        at = std::uint16_t(at + fetch<std::uint16_t>());
    ea_ = at;
}

void Cpu::address32(unsigned mod) {
    std::uint32_t at = 0;
    unsigned base = rm_;
    ea_segment_ = DS;
    if (rm_ == 4) {
        const unsigned sib = fetch<std::uint8_t>();
        base = sib & 7;
        if (const unsigned index = sib >> 3 & 7; index != 4)
            at = r_[index] << (sib >> 6);
    }
    if (base == 5 && mod == 0)
        at += fetch<std::uint32_t>();
    else {
        at += r_[base];
        if (base == SP || base == BP)
            ea_segment_ = SS;
    }
    if (mod == 1)
        at += std::uint32_t(std::int8_t(fetch<std::uint8_t>()));
    else if (mod == 2)
        at += fetch<std::uint32_t>();
    ea_ = at & 0xffff; // beyond is a protection fault, which nobody asks for
}

void Cpu::decode() {
    const unsigned modrm = fetch<std::uint8_t>(), mod = modrm >> 6;
    reg_ = modrm >> 3 & 7;
    rm_ = modrm & 7;
    in_memory_ = mod != 3;
    if (!in_memory_)
        return;
    if (wide_address_)
        address32(mod);
    else
        address16(mod);
    if (override_ >= 0)
        ea_segment_ = unsigned(override_);
}

void Cpu::jump(bool taken, std::int32_t distance) {
    if (taken)
        ip_ = std::uint16_t(ip_ + distance);
}

void Cpu::fault(unsigned number) {
    ip_ = start_;
    bus_.interrupt(number);
}

// ---------------------------------------------------------------- instructions

template <class T> void Cpu::string(unsigned opcode) {
    const std::int32_t step = others_ & flag_direction ? -int(sizeof(T)) : int(sizeof(T));
    const std::uint32_t from = base_[override_ < 0 ? unsigned(DS) : unsigned(override_)];
    const auto advance = [&](unsigned index) {
        if (wide_address_)
            r_[index] += std::uint32_t(step);
        else
            set_reg<std::uint16_t>(index, std::uint16_t(r_[index] + std::uint32_t(step)));
    };
    const auto one = [&] {
        const std::uint32_t source = from + std::uint16_t(r_[SI]), to = base_[ES] + std::uint16_t(r_[DI]);
        switch (opcode & 0xfe) {
        case 0xa4: // MOVS
            write<T>(to, read<T>(source));
            advance(SI), advance(DI);
            break;
        case 0xa6: // CMPS
            alu<T>(7, read<T>(source), read<T>(to));
            advance(SI), advance(DI);
            break;
        case 0xaa: // STOS
            write<T>(to, get_reg<T>(AX));
            advance(DI);
            break;
        case 0xac: // LODS
            set_reg<T>(AX, read<T>(source));
            advance(SI);
            break;
        case 0xae: // SCAS
            alu<T>(7, get_reg<T>(AX), read<T>(to));
            advance(DI);
            break;
        case 0x6c: // INS
            write<T>(to, T(bus_.port_in(std::uint16_t(r_[DX]), sizeof(T))));
            advance(DI);
            break;
        case 0x6e: // OUTS
            bus_.port_out(std::uint16_t(r_[DX]), sizeof(T), read<T>(source));
            advance(SI);
            break;
        }
    };
    if (!repeat_) {
        one();
        return;
    }
    const bool compares = (opcode & 0xfe) == 0xa6 || (opcode & 0xfe) == 0xae;
    for (;;) {
        const std::uint32_t count = wide_address_ ? r_[CX] : std::uint16_t(r_[CX]);
        if (!count)
            return;
        one();
        if (wide_address_)
            r_[CX] = count - 1;
        else
            set_reg<std::uint16_t>(CX, std::uint16_t(count - 1));
        if (compares && !zero_ != (repeat_ == 0xf3))
            return;
        if (count == 1)
            return;
        ++cycles;
        if (cycles >= budget || stop) { // goes on after an interrupt
            ip_ = start_;
            return;
        }
    }
}

template <class T> void Cpu::group3() {
    decode();
    const T value = get_rm<T>();
    switch (reg_) {
    case 0:
    case 1:
        alu<T>(4, value, fetch<T>());
        break;
    case 2:
        set_rm<T>(T(~value));
        break;
    case 3:
        set_rm<T>(alu<T>(5, 0, value));
        break;
    case 4:
    case 5:
        multiply<T>(reg_ == 5, value);
        break;
    default:
        if (!divide<T>(reg_ == 7, value))
            fault(0);
    }
}

template <class T> void Cpu::group5() {
    decode();
    switch (reg_) {
    case 0:
    case 1: {
        const bool carry = carry_;
        set_rm<T>(alu<T>(reg_ ? 5 : 0, get_rm<T>(), 1));
        carry_ = carry;
        break;
    }
    case 2: {
        const T target = get_rm<T>();
        push<T>(ip_);
        ip_ = std::uint16_t(target);
        break;
    }
    case 4:
        ip_ = std::uint16_t(get_rm<T>());
        break;
    case 3:
    case 5: {
        if (!in_memory_) {
            fault(6);
            break;
        }
        const T target = read<T>(effective());
        const auto segment = read<std::uint16_t>(effective() + sizeof(T));
        if (reg_ == 3) {
            push<T>(segment_[CS]);
            push<T>(ip_);
        }
        load_segment(CS, segment);
        ip_ = std::uint16_t(target);
        break;
    }
    case 6:
        push<T>(get_rm<T>());
        break;
    default:
        fault(6);
    }
}

template <class T> void Cpu::bit_operation(unsigned operation, bool by_register) {
    unsigned bit;
    if (by_register) {
        const T index = get_reg<T>(reg_);
        bit = index & (bits<T> - 1);
        if (in_memory_)
            ea_ = std::uint16_t(ea_ + (Signed<T>(index) >> (sizeof(T) == 2 ? 4 : 5)) * int(sizeof(T)));
    } else
        bit = fetch<std::uint8_t>() & (bits<T> - 1);
    const T value = get_rm<T>(), mask = T(T(1) << bit);
    carry_ = value & mask;
    if (operation == 1)
        set_rm<T>(value | mask);
    else if (operation == 2)
        set_rm<T>(value & ~mask);
    else if (operation == 3)
        set_rm<T>(value ^ mask);
}

template <class T> void Cpu::extended() {
    const unsigned opcode = fetch<std::uint8_t>();
    switch (opcode) {
    case 0x01: // SMSW, which works in real mode
        decode();
        if (reg_ == 4)
            set_rm<std::uint16_t>(0xfff0);
        else if (reg_ != 6) // LMSW; there is no protected mode
            fault(6);
        break;
    case 0x20: // MOV r32, CR
        decode();
        r_[rm_] = 0;
        break;
    case 0x80 ... 0x8f: {
        const auto distance = Signed<T>(fetch<T>());
        jump(condition(opcode), std::int32_t(distance));
        break;
    }
    case 0x90 ... 0x9f:
        decode();
        set_rm<std::uint8_t>(condition(opcode));
        break;
    case 0xa0:
    case 0xa8:
        push<T>(segment_[opcode == 0xa0 ? FS : GS]);
        break;
    case 0xa1:
    case 0xa9:
        load_segment(opcode == 0xa1 ? FS : GS, std::uint16_t(pop<T>()));
        break;
    case 0xa3:
    case 0xab:
    case 0xb3:
    case 0xbb:
        decode();
        bit_operation<T>(opcode >> 3 & 3, true);
        break;
    case 0xba:
        decode();
        if (reg_ < 4)
            fault(6);
        else
            bit_operation<T>(reg_ & 3, false);
        break;
    case 0xa4:
    case 0xa5:
    case 0xac:
    case 0xad: {
        decode();
        const unsigned count = opcode & 1 ? get_reg<std::uint8_t>(CX) : fetch<std::uint8_t>();
        set_rm<T>(double_shift<T>(opcode & 8, get_rm<T>(), get_reg<T>(reg_), count));
        break;
    }
    case 0xaf: {
        decode();
        const auto product = std::int64_t(Signed<T>(get_reg<T>(reg_))) * Signed<T>(get_rm<T>());
        set_reg<T>(reg_, T(product));
        carry_ = overflow_ = product != Signed<T>(T(product));
        break;
    }
    case 0xb2:
    case 0xb4:
    case 0xb5:
        decode();
        if (!in_memory_) {
            fault(6);
            break;
        }
        load_segment(opcode == 0xb2 ? SS : opcode == 0xb4 ? FS : GS,
                     read<std::uint16_t>(effective() + sizeof(T)));
        // The segment may have been that of the operand, so its address is lost.
        break;
    case 0xb6:
    case 0xbe:
        decode();
        set_reg<T>(reg_, opcode == 0xb6 ? T(get_rm<std::uint8_t>())
                                        : T(std::int8_t(get_rm<std::uint8_t>())));
        break;
    case 0xb7:
    case 0xbf:
        decode();
        set_reg<T>(reg_, opcode == 0xb7 ? T(get_rm<std::uint16_t>())
                                        : T(std::int16_t(get_rm<std::uint16_t>())));
        break;
    case 0xbc:
    case 0xbd: {
        decode();
        const T value = get_rm<T>();
        zero_ = value;
        if (value)
            set_reg<T>(reg_, T(opcode == 0xbc ? std::countr_zero(value)
                                              : int(bits<T>) - 1 - std::countl_zero(value)));
        break;
    }
    default:
        fault(6);
    }
}

// All that depends on the size of the operand.
template <class T> void Cpu::ordinary(unsigned opcode) {
    if (opcode < 0x40) {
        const unsigned operation = opcode >> 3;
        const auto store = [&](auto result, auto &&into) {
            if (operation != 7)
                into(result);
        };
        switch (opcode & 7) {
        case 0:
            decode();
            store(alu<std::uint8_t>(operation, get_rm<std::uint8_t>(), get_reg<std::uint8_t>(reg_)),
                  [&](std::uint8_t r) { set_rm(r); });
            return;
        case 1:
            decode();
            store(alu<T>(operation, get_rm<T>(), get_reg<T>(reg_)), [&](T r) { set_rm(r); });
            return;
        case 2:
            decode();
            store(alu<std::uint8_t>(operation, get_reg<std::uint8_t>(reg_), get_rm<std::uint8_t>()),
                  [&](std::uint8_t r) { set_reg(reg_, r); });
            return;
        case 3:
            decode();
            store(alu<T>(operation, get_reg<T>(reg_), get_rm<T>()), [&](T r) { set_reg(reg_, r); });
            return;
        case 4:
            store(alu<std::uint8_t>(operation, get_reg<std::uint8_t>(AX), fetch<std::uint8_t>()),
                  [&](std::uint8_t r) { set_reg(AX, r); });
            return;
        case 5:
            store(alu<T>(operation, get_reg<T>(AX), fetch<T>()), [&](T r) { set_reg(AX, r); });
            return;
        }
    }
    switch (opcode) {
    case 0x06: case 0x0e: case 0x16: case 0x1e:
        push<T>(segment_[opcode >> 3]);
        break;
    case 0x07: case 0x17: case 0x1f:
        load_segment(opcode >> 3, std::uint16_t(pop<T>()));
        shadow_ = opcode == 0x17;
        break;
    case 0x0f:
        // LSS, LFS and LGS load the register as well, before the segment changes.
        if (const auto next = read8(base_[CS] + ip_); next == 0xb2 || next == 0xb4 || next == 0xb5) {
            const auto ip = ip_;
            ++ip_;
            decode();
            if (in_memory_) {
                const T value = read<T>(effective());
                const unsigned reg = reg_;
                ip_ = ip;
                extended<T>();
                set_reg<T>(reg, value);
                break;
            }
            ip_ = ip;
        }
        extended<T>();
        break;
    case 0x27:   // DAA
    case 0x2f: { // DAS
        const auto al = get_reg<std::uint8_t>(AX);
        const bool carry = carry_, minus = opcode == 0x2f;
        unsigned value = al;
        const bool low = (al & 15) > 9 || adjust_, high = al > 0x99 || carry;
        bool out = high;
        if (low) {
            out = out || (minus ? al < 6 : al > 0xf9);
            value += minus ? -6 : 6;
        }
        if (high)
            value += minus ? -0x60 : 0x60;
        adjust_ = low;
        carry_ = out;
        set_result(std::uint8_t(value));
        set_reg(AX, std::uint8_t(value));
        break;
    }
    case 0x37:   // AAA
    case 0x3f: { // AAS
        const auto ax = get_reg<std::uint16_t>(AX);
        adjust_ = carry_ = (ax & 15) > 9 || adjust_;
        const auto changed = std::uint16_t(!adjust_ ? ax : opcode == 0x37 ? ax + 0x106 : ax - 0x106);
        set_reg(AX, std::uint16_t(changed & 0xff0f));
        break;
    }
    case 0x40 ... 0x4f: {
        const bool carry = carry_;
        set_reg<T>(opcode & 7, alu<T>(opcode & 8 ? 5 : 0, get_reg<T>(opcode & 7), 1));
        carry_ = carry;
        break;
    }
    case 0x50 ... 0x57:
        push<T>(get_reg<T>(opcode & 7));
        break;
    case 0x58 ... 0x5f:
        set_reg<T>(opcode & 7, pop<T>());
        break;
    case 0x60: {
        const T sp = get_reg<T>(SP);
        for (unsigned i = 0; i < 8; ++i)
            push<T>(i == SP ? sp : get_reg<T>(i));
        break;
    }
    case 0x61:
        for (unsigned i = 8; i-- > 0;)
            if (const T value = pop<T>(); i != SP)
                set_reg<T>(i, value);
        break;
    case 0x62: { // BOUND
        decode();
        const auto index = Signed<T>(get_reg<T>(reg_));
        if (!in_memory_)
            fault(6);
        else if (index < Signed<T>(read<T>(effective())) ||
                 index > Signed<T>(read<T>(effective() + sizeof(T))))
            fault(5);
        break;
    }
    case 0x68:
        push<T>(fetch<T>());
        break;
    case 0x6a:
        push<T>(T(std::int8_t(fetch<std::uint8_t>())));
        break;
    case 0x69:
    case 0x6b: {
        decode();
        const auto value = Signed<T>(get_rm<T>());
        const auto factor =
            opcode == 0x69 ? Signed<T>(fetch<T>()) : Signed<T>(std::int8_t(fetch<std::uint8_t>()));
        const auto product = std::int64_t(value) * factor;
        set_reg<T>(reg_, T(product));
        carry_ = overflow_ = product != Signed<T>(T(product));
        break;
    }
    case 0x6c: case 0x6e: case 0xa4: case 0xa6: case 0xaa: case 0xac: case 0xae:
        string<std::uint8_t>(opcode);
        break;
    case 0x6d: case 0x6f: case 0xa5: case 0xa7: case 0xab: case 0xad: case 0xaf:
        string<T>(opcode);
        break;
    case 0x70 ... 0x7f: {
        const auto distance = std::int8_t(fetch<std::uint8_t>());
        jump(condition(opcode), distance);
        break;
    }
    case 0x80:
    case 0x82: {
        decode();
        const auto r = alu<std::uint8_t>(reg_, get_rm<std::uint8_t>(), fetch<std::uint8_t>());
        if (reg_ != 7)
            set_rm(r);
        break;
    }
    case 0x81:
    case 0x83: {
        decode();
        const T value = get_rm<T>();
        const T other = opcode == 0x81 ? fetch<T>() : T(std::int8_t(fetch<std::uint8_t>()));
        const T r = alu<T>(reg_, value, other);
        if (reg_ != 7)
            set_rm(r);
        break;
    }
    case 0x84:
        decode();
        alu<std::uint8_t>(4, get_rm<std::uint8_t>(), get_reg<std::uint8_t>(reg_));
        break;
    case 0x85:
        decode();
        alu<T>(4, get_rm<T>(), get_reg<T>(reg_));
        break;
    case 0x86: {
        decode();
        const auto value = get_rm<std::uint8_t>();
        set_rm(get_reg<std::uint8_t>(reg_));
        set_reg(reg_, value);
        break;
    }
    case 0x87: {
        decode();
        const T value = get_rm<T>();
        set_rm(get_reg<T>(reg_));
        set_reg(reg_, value);
        break;
    }
    case 0x88:
        decode();
        set_rm(get_reg<std::uint8_t>(reg_));
        break;
    case 0x89:
        decode();
        set_rm(get_reg<T>(reg_));
        break;
    case 0x8a:
        decode();
        set_reg(reg_, get_rm<std::uint8_t>());
        break;
    case 0x8b:
        decode();
        set_reg(reg_, get_rm<T>());
        break;
    case 0x8c:
        decode();
        if (reg_ > 5)
            fault(6);
        else if (in_memory_)
            set_rm(segment_[reg_]);
        else
            set_rm(T(segment_[reg_]));
        break;
    case 0x8d:
        decode();
        if (in_memory_)
            set_reg(reg_, T(ea_));
        else
            fault(6);
        break;
    case 0x8e:
        decode();
        if (reg_ == CS || reg_ > 5)
            fault(6);
        else {
            shadow_ = reg_ == SS;
            load_segment(reg_, get_rm<std::uint16_t>());
        }
        break;
    case 0x8f: {
        const T value = pop<T>(); // before the address, which may contain SP
        decode();
        set_rm(value);
        break;
    }
    case 0x90 ... 0x97: {
        const T value = get_reg<T>(AX);
        set_reg(AX, get_reg<T>(opcode & 7));
        set_reg(opcode & 7, value);
        break;
    }
    case 0x98:
        if constexpr (sizeof(T) == 2)
            set_reg(AX, T(std::int8_t(r_[AX])));
        else
            set_reg(AX, T(std::int16_t(r_[AX])));
        break;
    case 0x99:
        set_reg(DX, T(top<T>(get_reg<T>(AX)) ? ~T(0) : 0));
        break;
    case 0x9a: {
        const T offset = fetch<T>();
        const auto segment = fetch<std::uint16_t>();
        push<T>(segment_[CS]);
        push<T>(ip_);
        load_segment(CS, segment);
        ip_ = std::uint16_t(offset);
        break;
    }
    case 0x9b: // WAIT
        break;
    case 0x9c:
        push<T>(get_flags());
        break;
    case 0x9d:
        set_flags(std::uint16_t(pop<T>()));
        break;
    case 0x9e:
        set_flags(std::uint16_t((get_flags() & 0xff00) | get_reg<std::uint8_t>(4)));
        break;
    case 0x9f:
        set_reg(4, std::uint8_t(get_flags()));
        break;
    case 0xa0 ... 0xa3: {
        const std::uint32_t offset = wide_address_ ? fetch<std::uint32_t>() : fetch<std::uint16_t>();
        const auto at = base_[override_ < 0 ? unsigned(DS) : unsigned(override_)] + (offset & 0xffff);
        if (opcode == 0xa0)
            set_reg(AX, read<std::uint8_t>(at));
        else if (opcode == 0xa1)
            set_reg(AX, read<T>(at));
        else if (opcode == 0xa2)
            write(at, get_reg<std::uint8_t>(AX));
        else
            write(at, get_reg<T>(AX));
        break;
    }
    case 0xa8:
        alu<std::uint8_t>(4, get_reg<std::uint8_t>(AX), fetch<std::uint8_t>());
        break;
    case 0xa9:
        alu<T>(4, get_reg<T>(AX), fetch<T>());
        break;
    case 0xb0 ... 0xb7:
        set_reg(opcode & 7, fetch<std::uint8_t>());
        break;
    case 0xb8 ... 0xbf:
        set_reg(opcode & 7, fetch<T>());
        break;
    case 0xc0: case 0xd0: case 0xd2: {
        decode();
        const unsigned count = opcode == 0xc0   ? fetch<std::uint8_t>()
                               : opcode == 0xd0 ? 1
                                                : get_reg<std::uint8_t>(CX);
        set_rm(shift<std::uint8_t>(reg_, get_rm<std::uint8_t>(), count));
        break;
    }
    case 0xc1: case 0xd1: case 0xd3: {
        decode();
        const unsigned count = opcode == 0xc1   ? fetch<std::uint8_t>()
                               : opcode == 0xd1 ? 1
                                                : get_reg<std::uint8_t>(CX);
        set_rm(shift<T>(reg_, get_rm<T>(), count));
        break;
    }
    case 0xc2:
    case 0xc3: {
        const std::uint16_t extra = opcode == 0xc2 ? fetch<std::uint16_t>() : 0;
        ip_ = std::uint16_t(pop<T>());
        set_reg(SP, std::uint16_t(r_[SP] + extra));
        break;
    }
    case 0xc4:
    case 0xc5: {
        decode();
        if (!in_memory_) {
            fault(6);
            break;
        }
        const T value = read<T>(effective());
        load_segment(opcode == 0xc4 ? ES : DS, read<std::uint16_t>(effective() + sizeof(T)));
        set_reg(reg_, value);
        break;
    }
    case 0xc6:
        decode();
        set_rm(fetch<std::uint8_t>());
        break;
    case 0xc7:
        decode();
        set_rm(fetch<T>());
        break;
    case 0xc8: { // ENTER
        const auto size = fetch<std::uint16_t>();
        const unsigned level = fetch<std::uint8_t>() & 31;
        push<T>(get_reg<T>(BP));
        const T frame = get_reg<T>(SP);
        for (unsigned i = 1; i < level; ++i) {
            set_reg(BP, std::uint16_t(r_[BP] - sizeof(T)));
            push<T>(read<T>(base_[SS] + std::uint16_t(r_[BP])));
        }
        if (level)
            push<T>(frame);
        set_reg<T>(BP, frame);
        set_reg(SP, std::uint16_t(r_[SP] - size));
        break;
    }
    case 0xc9:
        set_reg(SP, std::uint16_t(r_[BP]));
        set_reg<T>(BP, pop<T>());
        break;
    case 0xca:
    case 0xcb: {
        const std::uint16_t extra = opcode == 0xca ? fetch<std::uint16_t>() : 0;
        ip_ = std::uint16_t(pop<T>());
        load_segment(CS, std::uint16_t(pop<T>()));
        set_reg(SP, std::uint16_t(r_[SP] + extra));
        break;
    }
    case 0xcc:
        bus_.interrupt(3);
        break;
    case 0xcd: {
        const unsigned number = fetch<std::uint8_t>();
        bus_.interrupt(number);
        break;
    }
    case 0xce:
        if (overflow_)
            bus_.interrupt(4);
        break;
    case 0xcf:
        ip_ = std::uint16_t(pop<T>());
        load_segment(CS, std::uint16_t(pop<T>()));
        set_flags(std::uint16_t(pop<T>()));
        break;
    case 0xd4: { // AAM
        const unsigned base = fetch<std::uint8_t>();
        if (!base) {
            fault(0);
            break;
        }
        const unsigned al = get_reg<std::uint8_t>(AX);
        set_reg(AX, std::uint16_t(al / base << 8 | al % base));
        set_result(std::uint8_t(al % base));
        break;
    }
    case 0xd5: { // AAD
        const unsigned base = fetch<std::uint8_t>(), ax = get_reg<std::uint16_t>(AX);
        const auto al = std::uint8_t((ax & 255) + (ax >> 8) * base);
        set_reg(AX, std::uint16_t(al));
        set_result(al);
        break;
    }
    case 0xd6:
        set_reg(AX, std::uint8_t(carry_ ? 255 : 0));
        break;
    case 0xd7: {
        const auto at = std::uint16_t(r_[BX] + get_reg<std::uint8_t>(AX));
        set_reg(AX, read<std::uint8_t>(base_[override_ < 0 ? unsigned(DS) : unsigned(override_)] + at));
        break;
    }
    case 0xd8 ... 0xdf: // the coprocessor, which is absent
        decode();
        break;
    case 0xe0 ... 0xe3: {
        const auto distance = std::int8_t(fetch<std::uint8_t>());
        std::uint32_t count = wide_address_ ? r_[CX] : std::uint16_t(r_[CX]);
        if (opcode != 0xe3) {
            --count;
            if (wide_address_)
                r_[CX] = count;
            else
                set_reg(CX, std::uint16_t(count));
        }
        const bool none = !(wide_address_ ? count : count & 0xffff);
        jump(opcode == 0xe3   ? none
             : opcode == 0xe2 ? !none
                              : !none && !zero_ == (opcode == 0xe1),
             distance);
        break;
    }
    case 0xe4: case 0xec: {
        const std::uint16_t port = opcode == 0xe4 ? fetch<std::uint8_t>() : std::uint16_t(r_[DX]);
        set_reg(AX, std::uint8_t(bus_.port_in(port, 1)));
        break;
    }
    case 0xe5: case 0xed: {
        const std::uint16_t port = opcode == 0xe5 ? fetch<std::uint8_t>() : std::uint16_t(r_[DX]);
        set_reg(AX, T(bus_.port_in(port, sizeof(T))));
        break;
    }
    case 0xe6: case 0xee: {
        const std::uint16_t port = opcode == 0xe6 ? fetch<std::uint8_t>() : std::uint16_t(r_[DX]);
        bus_.port_out(port, 1, get_reg<std::uint8_t>(AX));
        break;
    }
    case 0xe7: case 0xef: {
        const std::uint16_t port = opcode == 0xe7 ? fetch<std::uint8_t>() : std::uint16_t(r_[DX]);
        bus_.port_out(port, sizeof(T), get_reg<T>(AX));
        break;
    }
    case 0xe8: {
        const T distance = fetch<T>();
        push<T>(ip_);
        ip_ = std::uint16_t(ip_ + distance);
        break;
    }
    case 0xe9: {
        const T distance = fetch<T>();
        ip_ = std::uint16_t(ip_ + distance);
        break;
    }
    case 0xea: {
        const T offset = fetch<T>();
        load_segment(CS, fetch<std::uint16_t>());
        ip_ = std::uint16_t(offset);
        break;
    }
    case 0xeb: {
        const auto distance = std::int8_t(fetch<std::uint8_t>());
        jump(true, distance);
        break;
    }
    case 0xf4: // HLT waits for an interrupt
        cycles = std::max(cycles, budget);
        break;
    case 0xf5: carry_ = !carry_; break;
    case 0xf6: group3<std::uint8_t>(); break;
    case 0xf7: group3<T>(); break;
    case 0xf8: carry_ = false; break;
    case 0xf9: carry_ = true; break;
    case 0xfa: others_ &= ~flag_interrupt; break;
    case 0xfb:
        shadow_ = !(others_ & flag_interrupt);
        others_ |= flag_interrupt;
        break;
    case 0xfc: others_ &= ~flag_direction; break;
    case 0xfd: others_ |= flag_direction; break;
    case 0xfe: {
        decode();
        if (reg_ > 1) {
            fault(6);
            break;
        }
        const bool carry = carry_;
        set_rm(alu<std::uint8_t>(reg_ ? 5 : 0, get_rm<std::uint8_t>(), 1));
        carry_ = carry;
        break;
    }
    case 0xff: group5<T>(); break;
    default:
        fault(6);
    }
}

void Cpu::step() {
    start_ = ip_;
    override_ = -1;
    repeat_ = 0;
    wide_ = wide_address_ = shadow_ = false;
    ++cycles;
    for (;;) {
        const unsigned opcode = fetch<std::uint8_t>();
        switch (opcode) {
        case 0x26: override_ = ES; continue;
        case 0x2e: override_ = CS; continue;
        case 0x36: override_ = SS; continue;
        case 0x3e: override_ = DS; continue;
        case 0x64: override_ = FS; continue;
        case 0x65: override_ = GS; continue;
        case 0x66: wide_ = true; continue;
        case 0x67: wide_address_ = true; continue;
        case 0xf0: continue;
        case 0xf2:
        case 0xf3: repeat_ = int(opcode); continue;
        default: break;
        }
        if (wide_)
            ordinary<std::uint32_t>(opcode);
        else
            ordinary<std::uint16_t>(opcode);
        return;
    }
}

void Cpu::run() {
    stop = false;
    do {
        if (watching_) [[unlikely]] {
            const std::uint32_t at = base_[CS] + ip_;
            if (filter_[at & 4095])
                if (const auto found = watches_.find(at); found != watches_.end())
                    found->second();
        }
        step();
    } while ((cycles < budget && !stop) || shadow_);
}

void Cpu::watch(std::uint32_t address, Watch callback) {
    watches_[address] = std::move(callback);
    filter_.set(address & 4095);
    watching_ = true;
}

void Cpu::unwatch(std::uint32_t address) {
    watches_.erase(address);
    filter_.reset();
    for (const auto &[at, _] : watches_)
        filter_.set(at & 4095);
    watching_ = !watches_.empty();
}

void Cpu::clear_watches() {
    watches_.clear();
    filter_.reset();
    watching_ = false;
}

} // namespace cnd
