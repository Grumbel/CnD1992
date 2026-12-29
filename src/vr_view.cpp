// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr_view.hpp"
#include <algorithm>
#include <cmath>

namespace cnd {
namespace {

using Corner = GlView::Corner;
struct Quad {
    std::array<Corner, 4> corners;
    float brightness = 1;
};

Mat4 matrix_of(const EyeView &eye) {
    const Vec3 right = cross(eye.up, eye.forward);
    const std::array<Vec3, 3> rows{right, eye.up, eye.forward};
    Mat4 m{};
    for (unsigned i = 0; i < 3; ++i) {
        m[i] = float(rows[i].x);
        m[4 + i] = float(rows[i].y);
        m[8 + i] = float(rows[i].z);
        m[12 + i] = float(-dot(rows[i], eye.position));
    }
    m[15] = 1;
    return projection(eye.left, eye.right, eye.down, eye.up_tangent) * m;
}

std::vector<Quad> screen() {
    constexpr double distance = 2, side = 1.1, height = side * 3 / 4;
    return {{{{{-side, height, distance, 0, 0},
               {side, height, distance, 1, 0},
               {-side, -height, distance, 0, 1},
               {side, -height, distance, 1, 1}}}}};
}

// The picture before the seat, where it covers the same part of the view as in the
// original.
std::vector<Quad> panel(const SceneView &view) {
    const double middle_u = (view.left + view.right) / 2, middle_v = (view.top + view.bottom) / 2;
    double across = 2 * view.tan_side / (view.right - view.left),
           down = 2 * view.tan_up / (view.bottom - view.top);
    const bool dashboard = view.bottom < 0.9;
    double distance = 0.8;
    if (!dashboard) {
        // Only texts at the edges, which would be hard to see so far from the middle.
        const double shrink = std::min(1.0, 0.6 / view.tan_side);
        across *= shrink;
        down *= shrink;
        distance = 1.5;
    }
    const double top = view.top < 0.05 ? view.top : 0; // without an empty border
    const auto corner = [&](double u, double v) {
        return Corner{(u - middle_u) * across * distance, (middle_v - v) * down * distance,
                      distance, u, v};
    };
    std::vector<Quad> quads;
    if (dashboard) {
        // Goes on around the seat with its outer columns, and with a dark floor.
        constexpr double behind = -0.6;
        const auto back = [&](Corner c) {
            c.z = behind;
            return c;
        };
        const double edge = 0.5 / 320;
        for (const double u : {edge, 1 - edge}) {
            const Corner above = corner(u, view.bottom), below = corner(u, 1);
            quads.push_back({{above, back(above), below, back(below)}, 0.5f});
        }
        const Corner left = corner(0, 1), right = corner(1, 1);
        quads.push_back({{left, right, back(left), back(right)}, 0.0f});
    }
    quads.push_back({{corner(0, top), corner(1, top), corner(0, 1), corner(1, 1)}});
    return quads;
}
} // namespace

void draw_for_eyes(GlView &view, VrHeadset &headset, const std::array<EyeView, 2> &eyes,
                   const Picture &picture) {
    const SceneView *world =
        picture.scene && !picture.scene->views.empty() ? &picture.scene->views.front() : nullptr;
    if (world) {
        view.palette(picture.palette);
        view.upload(*world);
    }
    view.upload_picture(picture.pixels, picture.hole, picture.columns, picture.rows);
    const std::vector<Quad> quads = world ? panel(*world) : screen();
    constexpr auto metres = float(metres_per_unit);
    constexpr Mat4 to_metres{metres, 0, 0, 0, 0, metres, 0, 0, 0, 0, metres, 0, 0, 0, 0, 1};
    for (int i = 0; i < 2; ++i) {
        const EyeView &eye = eyes[std::size_t(i)];
        const GlRectangle area{0, 0, eye.width, eye.height};
        const Mat4 matrix = matrix_of(eye);
        headset.begin_eye(i);
        view.clear(area);
        if (world) {
            // As thick as in a window 720 pixels high.
            const double pixels = eye.height / (eye.up_tangent - eye.down) * 2 * world->tan_up /
                                  (world->bottom - world->top) / 720;
            view.draw(area, matrix * to_metres, std::max(1.0f, float(pixels)));
        }
        for (const Quad &quad : quads)
            view.draw_quad(area, matrix, quad.corners, quad.brightness);
        headset.end_eye(i);
    }
}

} // namespace cnd
