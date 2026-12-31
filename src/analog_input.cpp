// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "analog_input.hpp"
#include "machine.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace cnd {
namespace {
constexpr std::uint16_t game_data = 0x77ab;

// Code offsets in segment 0000 of the unpacked image.
constexpr std::uint16_t ramp_code = 0xe373;     // ramps throttle_ramp from gas_brake_in
constexpr std::uint16_t throttle_code = 0xe3c0; // combines gas_brake_in and throttle_ramp

// Offsets in the game's data segment (77AB).
constexpr std::uint16_t steering_offset = 0x8bd8;      // high byte is signed -127..127
constexpr std::uint16_t throttle_ramp_offset = 0x8bdc; // keyboard ramp, 0..7FFFh
constexpr std::uint16_t gas_brake_offset = 0x8bde;     // signed -7FFFh..7FFFh
constexpr std::uint16_t start_brake_offset = 0x8be7;   // held until throttle is first applied
constexpr std::uint16_t steering_mode_offset = 0x18cc; // 3 = joystick absolute steering
constexpr std::uint16_t steering_mode_joystick = 3;

constexpr std::array<std::uint8_t, 17> ramp_signature{0xa1, 0xde, 0x8b, 0xf7, 0x2e, 0x36,
                                                      0x01, 0xd1, 0xe0, 0xd1, 0xd2, 0x8b,
                                                      0xc2, 0x0b, 0xc0, 0x78, 0x1c};
constexpr std::array<std::uint8_t, 16> throttle_signature{0xa1, 0xde, 0x8b, 0x0b, 0xc0, 0x78,
                                                          0x2c, 0xf6, 0x06, 0xe7, 0x8b, 0xff,
                                                          0x74, 0x0d, 0xf7, 0x06};

std::uint32_t linear(std::uint16_t segment, std::uint16_t offset) {
    return std::uint32_t(segment) * 16 + offset;
}

void write16(std::span<std::uint8_t> memory, std::uint32_t address, std::uint16_t value) {
    memory[address] = std::uint8_t(value);
    memory[address + 1] = std::uint8_t(value >> 8);
}

template <std::size_t N>
bool has_bytes(std::span<const std::uint8_t> memory, std::uint32_t address,
               const std::array<std::uint8_t, N> &expected) {
    return address + N <= memory.size() &&
           std::equal(expected.begin(), expected.end(), memory.begin() + std::ptrdiff_t(address));
}
} // namespace

AnalogInput::AnalogInput(Machine &machine) : machine_(machine) {}

AnalogInput::~AnalogInput() { clear_watches(); }

bool AnalogInput::matches(std::uint16_t segment) const {
    if (!segment)
        return false;
    const auto memory = machine_.memory();
    return has_bytes(memory, linear(segment, ramp_code), ramp_signature) &&
           has_bytes(memory, linear(segment, throttle_code), throttle_signature);
}

void AnalogInput::set_watches(std::uint16_t segment) {
    base_ = segment;
    Cpu &cpu = machine_.cpu();
    cpu.watch(linear(segment, ramp_code), [this] { before_ramp(); });
    cpu.watch(linear(segment, throttle_code), [this] { before_throttle(); });
}

void AnalogInput::clear_watches() {
    if (!base_)
        return;
    Cpu &cpu = machine_.cpu();
    cpu.unwatch(linear(base_, ramp_code));
    cpu.unwatch(linear(base_, throttle_code));
    base_ = 0;
    steer_active_ = false;
    throttle_active_ = false;
}

void AnalogInput::before_ramp() {
    const auto &joy = machine_.joystick;
    const bool active = joy.present && joy.gamepad;
    if (!active && !steer_active_ && !throttle_active_)
        return;
    const std::uint16_t data = std::uint16_t(base_ + game_data);
    if (machine_.cpu().get(Reg::ds) != data)
        return;
    auto memory = machine_.memory();

    const double x = active ? std::clamp(joy.x, -1.0, 1.0) : 0.0;
    if (x != 0) {
        const auto steer = std::int16_t(std::lround(x * 127.0) * 256);
        write16(memory, linear(data, steering_offset), std::uint16_t(steer));
        write16(memory, linear(data, steering_mode_offset), steering_mode_joystick);
        steer_active_ = true;
    } else if (steer_active_) {
        write16(memory, linear(data, steering_offset), 0);
        steer_active_ = false;
    }

    const double throttle =
        active ? std::clamp(joy.gas, 0.0, 1.0) - std::clamp(joy.brake, 0.0, 1.0) : 0.0;
    if (throttle != 0) {
        const auto value = std::int16_t(std::lround(throttle * 32767.0));
        write16(memory, linear(data, gas_brake_offset), std::uint16_t(value));
        write16(memory, linear(data, throttle_ramp_offset), 0);
        throttle_active_ = true;
    } else if (throttle_active_) {
        write16(memory, linear(data, gas_brake_offset), 0);
        write16(memory, linear(data, throttle_ramp_offset), 0);
        throttle_active_ = false;
    }
}

void AnalogInput::before_throttle() {
    if (!throttle_active_)
        return;
    const std::uint16_t data = std::uint16_t(base_ + game_data);
    if (machine_.cpu().get(Reg::ds) != data)
        return;
    auto memory = machine_.memory();
    const std::uint32_t at = linear(data, gas_brake_offset);
    const auto gas = std::int16_t(memory[at] | memory[at + 1] << 8);
    // The game only releases the starting-line brake when throttle_ramp is non-zero.
    if (gas > 0)
        memory[linear(data, start_brake_offset)] = 0;
    // Clear the ramp added since before_ramp() so gas/brake matches the trigger directly.
    write16(memory, linear(data, throttle_ramp_offset), 0);
}

void AnalogInput::update() {
    const std::uint16_t segment = machine_.load_segment();
    const bool there = matches(segment);
    if (there && base_ != segment) {
        clear_watches();
        set_watches(segment);
    } else if (!there && base_) {
        clear_watches();
    }
}

} // namespace cnd
