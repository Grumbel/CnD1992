// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// cpu-tests [SEED] [COUNT]: runs random instructions on the interpreter and on
// Unicorn, and compares registers, flags and memory after each.

#include "cpu.hpp"
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <unicorn/unicorn.h>
#include <vector>

namespace {
constexpr unsigned C = 1, P = 4, A = 0x10, Z = 0x40, S = 0x80, O = 0x800, all = C | P | A | Z | S | O;
constexpr std::uint32_t code = 0x10000, data = 0x20000, extra = 0x30000, stack = 0x40000,
                        size = 0x60000;

// The flags that are undefined after an opcode. reg is that field of ModRM.
unsigned undefined(unsigned opcode, unsigned reg, unsigned count, unsigned width) {
    const bool logic = (opcode < 0x40 && (opcode & 7) < 6 &&
                        (opcode >> 3 == 1 || opcode >> 3 == 4 || opcode >> 3 == 6)) ||
                       (opcode >= 0x80 && opcode <= 0x83 && (reg == 1 || reg == 4 || reg == 6)) ||
                       opcode == 0x84 || opcode == 0x85 || opcode == 0xa8 || opcode == 0xa9;
    if (logic)
        return A;
    switch (opcode) {
    case 0x27: case 0x2f: return O;
    case 0x37: case 0x3f: return O | S | Z | P;
    case 0xd4: case 0xd5: return O | A | C;
    case 0x69: case 0x6b: case 0x1af: return S | Z | A | P;
    case 0xf6: case 0xf7: return reg < 2 ? A : reg < 4 ? 0 : reg < 6 ? S | Z | A | P : all;
    case 0xc0: case 0xc1: case 0xd0: case 0xd1: case 0xd2: case 0xd3:
        if (!count)
            return 0;
        return (reg < 4 ? 0 : A) | (count > 1 ? O : 0) | (reg > 3 && count >= width ? C : 0);
    case 0x1a4: case 0x1a5: case 0x1ac: case 0x1ad:
        return !count ? 0 : count > width ? all : A | (count > 1 ? O : 0);
    case 0x1a3: case 0x1ab: case 0x1b3: case 0x1bb: case 0x1ba: return O | S | A | P;
    case 0x1bc: case 0x1bd: return C | O | S | A | P;
    }
    return 0;
}

struct NoBus : cnd::Cpu::Bus {
    int raised = -1;
    cnd::Cpu *cpu = nullptr;
    void interrupt(unsigned number) override {
        raised = int(number);
        cpu->stop = true;
    }
    std::uint32_t port_in(std::uint16_t, unsigned) override { return 0; }
    void port_out(std::uint16_t, unsigned, std::uint32_t) override {}
    std::uint8_t read_window(std::uint32_t) override { return 0; }
    void write_window(std::uint32_t, std::uint8_t) override {}
};

const int wide_ids[]{UC_X86_REG_EAX, UC_X86_REG_ECX, UC_X86_REG_EDX, UC_X86_REG_EBX,
                     UC_X86_REG_ESP, UC_X86_REG_EBP, UC_X86_REG_ESI, UC_X86_REG_EDI};
const int segment_ids[]{UC_X86_REG_ES, UC_X86_REG_CS, UC_X86_REG_SS,
                        UC_X86_REG_DS, UC_X86_REG_FS, UC_X86_REG_GS};
} // namespace

int main(int argc, char **argv) {
    std::mt19937 random(unsigned(argc > 1 ? std::atoi(argv[1]) : 1));
    const int count = argc > 2 ? std::atoi(argv[2]) : 150000;
    std::vector<std::uint8_t> mine(cnd::Cpu::memory_size + 8), theirs(size);
    for (std::uint32_t i = 0; i < size; ++i)
        mine[i] = theirs[i] = std::uint8_t(random());
    uc_engine *uc = nullptr;
    if (uc_open(UC_ARCH_X86, UC_MODE_16, &uc) ||
        uc_mem_map_ptr(uc, 0, size, UC_PROT_ALL, theirs.data()))
        return 2;
    int raised = -1;
    uc_hook hook;
    uc_hook_add(uc, &hook, UC_HOOK_INTR,
                reinterpret_cast<void *>(+[](uc_engine *engine, std::uint32_t n, void *to) {
                    *static_cast<int *>(to) = int(n);
                    uc_emu_stop(engine);
                }),
                &raised, 1, 0);
    NoBus bus;
    cnd::Cpu cpu(mine.data(), bus);
    bus.cpu = &cpu;
    std::map<std::string, int> failures;
    int compared = 0;
    for (int n = 0; n < count; ++n) {
        std::vector<std::uint8_t> bytes;
        const bool wide = random() % 4 == 0;
        if (wide)
            bytes.push_back(0x66);
        const std::size_t before_override = bytes.size();
        if (random() % 8 == 0)
            bytes.push_back(std::uint8_t((const std::uint8_t[]){0x26, 0x2e, 0x36, 0x3e}[random() % 4]));
        unsigned opcode = random() & 255;
        // Only for reading, since Unicorn does not see an instruction change itself.
        if (bytes.size() > before_override && bytes.back() == 0x2e)
            opcode = 0x8a | (random() & 1);
        else if (random() % 5 == 0) {
            constexpr unsigned more[]{0xa3, 0xa4, 0xa5, 0xab, 0xac, 0xad, 0xaf, 0xb3, 0xb6,
                                      0xb7, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf, 0x84, 0x9c,
                                      0xb2, 0xb4, 0xb5, 0xa0, 0xa1};
            opcode = 0x100 | more[random() % std::size(more)];
        }
        // Prefixes, interrupts, ports, the coprocessor, HLT and what changes CS or
        // needs a known stack to return from.
        const auto skip = [&] {
            if (opcode & 0x100)
                return false;
            for (unsigned o : {0x0f, 0x26, 0x2e, 0x36, 0x3e, 0x62, 0x63, 0x9b, 0xcc, 0xcd, 0xce, 0xcf,
                               0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xfa, 0xfb, 0x9d, 0xca, 0xcb, 0xc8, 0x17,
                               0xd6, 0x82})
                if (opcode == o)
                    return true;
            return (opcode >= 0x64 && opcode <= 0x67) || (opcode >= 0x6c && opcode <= 0x6f) ||
                   (opcode >= 0xd8 && opcode <= 0xdf) || (opcode >= 0xe4 && opcode <= 0xe7) ||
                   (opcode >= 0xec && opcode <= 0xef);
        };
        if (skip())
            continue;
        const bool text = !(opcode & 0x100) && ((opcode >= 0xa4 && opcode <= 0xa7) ||
                                                (opcode >= 0xaa && opcode <= 0xaf));
        if (text && random() % 2)
            bytes.push_back(random() % 2 ? 0xf2 : 0xf3);
        if (opcode & 0x100)
            bytes.push_back(0x0f);
        bytes.push_back(std::uint8_t(opcode));
        const std::size_t modrm = bytes.size();
        for (int i = 0; i < 10; ++i)
            bytes.push_back(std::uint8_t(random()));
        const unsigned reg = bytes[modrm] >> 3 & 7;
        if ((opcode == 0x8e || opcode == 0x8c) && (reg == 1 || reg == 2 || reg > 3))
            continue;
        if ((opcode == 0x8f || opcode == 0xc6 || opcode == 0xc7) && reg)
            continue;
        if ((opcode == 0xfe && reg > 1) || (opcode == 0xff && (reg == 7 || reg == 3 || reg == 5)))
            continue;
        if ((opcode == 0xf6 || opcode == 0xf7) && reg == 1)
            continue; // an undocumented TEST
        if (opcode == 0x1ba && reg < 4)
            continue;
        // These need an operand in memory.
        if (bytes[modrm] >= 0xc0 && (opcode == 0x8d || opcode == 0xc4 || opcode == 0xc5 ||
                                     opcode == 0x1b4 || opcode == 0x1b5))
            continue;
        // Jumps out of the segment or of the memory of this test.
        if (opcode == 0x9a || opcode == 0xea ||
            (wide && (opcode == 0xc2 || opcode == 0xc3 || opcode == 0xe8 || opcode == 0xe9 ||
                      opcode == 0x184 || (opcode == 0xff && (reg == 2 || reg == 4)))))
            continue;
        if (opcode == 0x1b2)
            continue; // changes SS, which the others then use
        // Counts beyond the size of the operand are undefined.
        const bool doubles = opcode == 0x1a4 || opcode == 0x1a5 || opcode == 0x1ac || opcode == 0x1ad;
        if (opcode == 0x1a4 || opcode == 0x1ac) // register operands, so that the count is next
            bytes[modrm] |= 0xc0, bytes[modrm + 1] = std::uint8_t(random() % 17);
        const auto ip = std::uint16_t(0x100 + random() % 0x1000);
        for (std::size_t i = 0; i < bytes.size(); ++i)
            mine[code + ip + i] = theirs[code + ip + i] = bytes[i];
        uc_ctl_remove_cache(uc, code + ip, code + ip + 16);

        std::uint32_t regs[8];
        for (auto &r : regs)
            r = random() % 3 ? random() : random() % 2 ? random() & 0x3f : 0xffffff80 | random();
        regs[4] = 0x8000 + (random() & 0xffe);
        if (text)
            regs[1] = random() % 20;
        if (doubles)
            regs[1] = random() % 17;
        const std::uint16_t segments[]{extra >> 4, code >> 4, stack >> 4, data >> 4, data >> 4, data >> 4};
        const std::uint16_t flags = std::uint16_t((random() & (all | 0x400)) | 2);
        for (unsigned i = 0; i < 8; ++i)
            cpu.wide(i, regs[i]), uc_reg_write(uc, wide_ids[i], &regs[i]);
        for (unsigned i = 0; i < 6; ++i)
            cpu.set(cnd::Reg(unsigned(cnd::Reg::es) + i), segments[i]),
                uc_reg_write(uc, segment_ids[i], &segments[i]);
        cpu.set(cnd::Reg::flags, flags), uc_reg_write(uc, UC_X86_REG_FLAGS, &flags);
        cpu.set(cnd::Reg::ip, ip);

        bus.raised = raised = -1;
        cpu.cycles = 0, cpu.budget = text ? 1000 : 1;
        if (text) { // one instruction, but all of its repetitions
            cpu.budget = 1;
            for (int i = 0; i < 100; ++i) {
                cpu.cycles = 0;
                cpu.run();
                if (cpu.get(cnd::Reg::ip) != ip)
                    break;
            }
        } else
            cpu.run();
        // Unicorn counts each repetition, so stop it behind the instruction.
        const auto after = std::uint16_t(cpu.get(cnd::Reg::ip));
        const auto error = text ? uc_emu_start(uc, code + ip, code + after, 0, 100)
                                : uc_emu_start(uc, code + ip, 0xffffffff, 0, 1);
        const unsigned width = opcode == 0xc0 || opcode == 0xd0 || opcode == 0xd2 ? 8 : wide ? 32 : 16;
        std::string problem;
        if (error || raised >= 0 || bus.raised >= 0) {
            // Division. Unicorn stays at the instruction and does not call the hook
            // when it is to run only one.
            std::uint32_t their_ip = 0;
            uc_reg_read(uc, UC_X86_REG_EIP, &their_ip);
            if (error || bus.raised != 0 || (their_ip & 0xffff) != ip)
                problem = " exception " + std::to_string(bus.raised) + " not " +
                          std::to_string(raised) + " " + uc_strerror(error);
        } else {
            ++compared;
            char line[80];
            for (unsigned i = 0; i < 8; ++i) {
                std::uint32_t value = 0;
                uc_reg_read(uc, wide_ids[i], &value);
                const bool open = (opcode == 0x1bc || opcode == 0x1bd) && i == reg;
                if (value != cpu.wide(i) && !open) {
                    std::snprintf(line, sizeof line, " r%u %08x not %08x", i, cpu.wide(i), value);
                    problem += line;
                }
            }
            std::uint32_t their_ip = 0;
            uc_reg_read(uc, UC_X86_REG_EIP, &their_ip);
            if ((their_ip & 0xffff) != after)
                problem += " ip";
            for (unsigned i = 0; i < 6; ++i) {
                std::uint16_t value = 0;
                uc_reg_read(uc, segment_ids[i], &value);
                if (value != cpu.get(cnd::Reg(unsigned(cnd::Reg::es) + i)))
                    problem += " segment";
            }
            std::uint16_t theirs_now = 0;
            uc_reg_read(uc, UC_X86_REG_FLAGS, &theirs_now);
            unsigned shift = 1;
            if (opcode == 0xd2 || opcode == 0xd3 || opcode == 0x1a5 || opcode == 0x1ad)
                shift = regs[1] & 31;
            else if (opcode == 0xc0 || opcode == 0xc1 || opcode == 0x1a4 || opcode == 0x1ac)
                shift = 32; // not known here: only compares what is always defined
            if (opcode == 0x1a4 || opcode == 0x1ac)
                shift = bytes[modrm + 1] & 31;
            unsigned mask = all | 0x400;
            if (shift == 32)
                mask &= ~(O | A | C);
            else
                mask &= ~undefined(opcode, reg, shift, width);
            if ((theirs_now ^ cpu.get(cnd::Reg::flags)) & mask) {
                std::snprintf(line, sizeof line, " flags %04x not %04x", cpu.get(cnd::Reg::flags) & mask,
                              theirs_now & mask);
                problem += line;
            }
        }
        const bool unlike = std::memcmp(mine.data(), theirs.data(), size) != 0;
        if (unlike && problem.empty())
            problem = " memory";
        if (unlike)
            std::memcpy(theirs.data(), mine.data(), size);
        if (!problem.empty()) {
            char name[16];
            std::snprintf(name, sizeof name, "%s%03x/%u", wide ? "66 " : "", opcode, reg);
            if (!failures[name]++) {
                std::printf("%s:%s  [", name, problem.c_str());
                for (auto b : bytes)
                    std::printf("%02x ", b);
                std::printf("] cx=%x\n", regs[1]);
            }
        }
    }
    uc_close(uc);
    std::printf("%d instructions compared, %zu kinds differ\n", compared, failures.size());
    return !failures.empty() || compared < count / 2;
}
