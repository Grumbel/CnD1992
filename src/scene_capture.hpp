// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "scene.hpp"
#include <memory>
#include <optional>

namespace cnd {

class Machine;

// Watches the game's 3D engine at work and keeps what it draws, before it clips
// and projects it. Also has the graphics memory mark the engine's pixels, so
// that the rest of the picture can be told from them. See docs/findings.md.
class SceneCapture {
  public:
    explicit SceneCapture(Machine &machine);
    ~SceneCapture();
    SceneCapture(const SceneCapture &) = delete;
    SceneCapture &operator=(const SceneCapture &) = delete;

    // To be called between runs of the machine: notices the start and end of the game.
    void update();
    // What belongs to the page on display, or null.
    std::shared_ptr<const Scene> shown() const;

    // How many times wider than 4:3 the engine is to look. The original's own
    // picture is squeezed by that and of no more use.
    double widen = 1;
    // Has the engine look there instead. The scene still has the axes of the game's
    // camera, and what is outside of this view is missing.
    std::optional<HeadLook> head;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cnd
