// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "scene.hpp"
#include "vr_headset.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace cnd {
class Machine;

struct HostOptions {
    bool fullscreen = false, mute = false, square_pixels = false, hidden = false;
    int width = 0, height = 0; // of the window
    std::string joystick;      // part of a name, "none", or empty for the default
    bool vr = false;           // on a headset, or on a simulated one
    std::optional<SimulatedHead> simulated_head;
};

// Window, sound and input. Knows the machine only through its host-side interface.
class SdlHost {
  public:
    explicit SdlHost(const HostOptions &options);
    ~SdlHost();
    SdlHost(const SdlHost &) = delete;
    SdlHost &operator=(const SdlHost &) = delete;
    // False when the user closed the window or the headset's program.
    bool poll(Machine &machine);
    // With a scene, that is drawn at the window's resolution in place of the pixels
    // which the 3D engine drew.
    void draw(Machine &machine, std::shared_ptr<const Scene> scene);
    // The same, and shows it. A headset gets it from a thread of its own.
    void present(Machine &machine, std::shared_ptr<const Scene> scene);
    // What draw() made, XRGB8888.
    std::vector<std::uint32_t> pixels(int &width, int &height);
    // How many times wider than the original's picture the window is, at least 1.
    double widen() const;
    // Where the head looks, if there is a headset at work.
    std::optional<HeadLook> head() const;
    void play(std::span<const std::int16_t> audio);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace cnd
