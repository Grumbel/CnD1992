// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "scene.hpp"
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace cnd {

using GlProc = void (*)();
using GlLoader = GlProc (*)(const char *name);
using Mat4 = std::array<float, 16>; // column-major, as OpenGL takes it

// A frustum from the tangents of its four half angles, left and down negative. From
// x right, y up, z forward. Everything has the same depth: scenes are drawn in order.
Mat4 projection(double left, double right, double down, double up);
Mat4 operator*(const Mat4 &a, const Mat4 &b);

struct GlRectangle { // from the lower left corner
    int x = 0, y = 0, width = 0, height = 0;
};

// Draws scenes and pictures with OpenGL 3.3 core into the current framebuffer. Knows
// nothing of windows or of the game's memory.
class GlView {
  public:
    explicit GlView(GlLoader loader);
    ~GlView();
    GlView(const GlView &) = delete;
    GlView &operator=(const GlView &) = delete;

    void palette(const std::array<std::array<std::uint8_t, 3>, 256> &colors);
    void clear(const GlRectangle &area);
    void upload(const SceneView &view);
    // What was uploaded. line_width is in pixels.
    void draw(const GlRectangle &area, const Mat4 &matrix, float line_width);
    // A picture in XRGB8888 that fills the area. Where hole is not 0, what is below
    // stays visible; it may be empty.
    void draw_picture(const GlRectangle &area, std::span<const std::uint32_t> pixels,
                      std::span<const std::uint8_t> hole, int columns, int rows);
    // The same in two steps, with the picture anywhere in space. Two triangles between
    // four corners: upper left, upper right, lower left, lower right.
    struct Corner {
        double x = 0, y = 0, z = 0, u = 0, v = 0; // u, v: in the picture, from its top left
    };
    void upload_picture(std::span<const std::uint32_t> pixels, std::span<const std::uint8_t> hole,
                        int columns, int rows);
    void draw_quad(const GlRectangle &area, const Mat4 &matrix,
                   const std::array<Corner, 4> &corners, float brightness = 1);
    // The framebuffer's pixels, top row first.
    std::vector<std::uint32_t> read_pixels(int width, int height);

  private:
    struct Gl;
    struct Vertex {
        float position[4], other[4]; // other: the line's second end
        float u, v, side, kind;
    };
    struct Batch {
        int first = 0, count = 0;
        const SceneTexture *texture = nullptr;
    };
    void set_attributes();
    unsigned texture_of(const std::shared_ptr<const SceneTexture> &image);

    std::unique_ptr<Gl> gl_;
    unsigned program_ = 0, picture_program_ = 0, buffer_ = 0, quad_ = 0, array_ = 0;
    unsigned palette_ = 0, picture_ = 0;
    int u_matrix_ = -1, u_pixel_ = -1, u_picture_matrix_ = -1, u_brightness_ = -1;
    std::vector<Vertex> vertices_;
    std::vector<Batch> batches_;
    struct Uploaded {
        std::shared_ptr<const SceneTexture> image; // keeps the address unique
        unsigned name = 0;
        std::uint64_t used = 0;
    };
    std::map<const SceneTexture *, Uploaded> textures_;
    std::uint64_t uploads_ = 0;
};

} // namespace cnd
