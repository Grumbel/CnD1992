// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>

namespace cnd {

class Machine;

// Feeds independent analog steering, gas and brake from a gamepad directly into
// the game's physics input variables, bypassing the coarse PC joystick polling
// and deadzone. See docs/findings.md.
class AnalogInput {
  public:
    explicit AnalogInput(Machine &machine);
    ~AnalogInput();
    AnalogInput(const AnalogInput &) = delete;
    AnalogInput &operator=(const AnalogInput &) = delete;

    // To be called between runs of the machine: notices the start and end of the game.
    void update();

  private:
    void set_watches(std::uint16_t segment);
    void clear_watches();
    void before_ramp();
    void before_throttle();
    bool matches(std::uint16_t segment) const;

    Machine &machine_;
    std::uint16_t base_ = 0;
    bool steer_active_ = false;
    bool throttle_active_ = false;
};

} // namespace cnd
