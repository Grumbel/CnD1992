// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace cnd {

// From the eye: x to the right, y up, z forward, in units of the game's world.
// With w = 0 it is a direction, for what is infinitely far away.
struct SceneVertex {
    float x = 0, y = 0, z = 0, w = 1;
    // Of a shaded polygon the palette color; of a sprite the place in its texture, 0 to 1.
    float u = 0, v = 0;
};

struct SceneTexture { // palette colors, 255 is transparent, top row first
    int width = 0, height = 0;
    std::vector<std::uint8_t> texels;
};

struct ScenePrimitive {
    enum Kind : std::uint8_t { polygon, shaded, line, point, sprite };
    Kind kind = polygon;
    std::uint8_t color = 0;             // in the palette, if it is one for all
    bool half = false;                  // covers every other pixel, as shadows do
    std::uint32_t first = 0, count = 0; // vertices; a polygon may be concave
    std::shared_ptr<const SceneTexture> texture;
};

// Where a head in the car looks: its right, up and forward in the axes of the camera,
// and the tangent of half the angle that it needs to see, both ways.
struct HeadLook {
    std::array<double, 9> axes{1, 0, 0, 0, 1, 0, 0, 0, 1};
    double tangent = 1;
};

// One picture of the 3D engine. The primitives are in the order in which they cover
// each other, the last one on top.
struct SceneView {
    // Where it is in the original's picture, as parts of it from the top left.
    double left = 0, top = 0, right = 1, bottom = 1;
    double tan_side = 1, tan_up = 1; // tangents of half the angles of view
    std::vector<SceneVertex> vertices;
    std::vector<ScenePrimitive> primitives;
};

struct Scene {
    std::uint64_t number = 0;
    std::vector<SceneView> views; // more than one if the screen is split
};

} // namespace cnd
