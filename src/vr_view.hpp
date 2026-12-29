// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "gl_view.hpp"
#include "vr_headset.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace cnd {

// What the machine shows at one moment.
struct Picture {
    std::vector<std::uint32_t> pixels; // XRGB8888
    std::vector<std::uint8_t> hole;    // where the scene is to be seen, or empty
    std::array<std::array<std::uint8_t, 3>, 256> palette{};
    int columns = 0, rows = 0;
    std::shared_ptr<const Scene> scene;
    int width = 0, height = 0; // of the window
};

// Draws it around the head: the world at its size, the dashboard in front of the
// seat, menus on a screen.
void draw_for_eyes(GlView &view, VrHeadset &headset, const std::array<EyeView, 2> &eyes,
                   const Picture &picture);

} // namespace cnd
