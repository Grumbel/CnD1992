// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "scene.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace cnd {

// Of the engine's vertices. The camera covers 494 units of half that size per second at
// 69 miles per hour. See docs/vr.md.
inline constexpr double metres_per_unit = 1.0 / 8;

struct Vec3 {
    double x = 0, y = 0, z = 0;
    Vec3 operator+(const Vec3 &o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3 &o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(double s) const { return {x * s, y * s, z * s}; }
};
inline double dot(const Vec3 &a, const Vec3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(const Vec3 &a, const Vec3 &b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline double length(const Vec3 &a) { return std::sqrt(dot(a, a)); }
inline Vec3 normalize(const Vec3 &a) {
    const double l = length(a);
    return l > 0 ? a * (1 / l) : a;
}

// The seat's space: the axes of a scene's camera, x to the right, y up, z
// forward, in metres from where the head rests. OpenXR has z backward.
struct EyeView {
    Vec3 position, forward{0, 0, 1}, up{0, 1, 0};
    double left = -1, right = 1, down = -1, up_tangent = 1; // tangents of the half angles
    int width = 0, height = 0;                              // of the eye's picture
};

struct Quaternion {
    double x = 0, y = 0, z = 0, w = 1;
};

inline Vec3 rotate(const Quaternion &q, const Vec3 &v) {
    const Vec3 a{q.x, q.y, q.z};
    const Vec3 t = cross(a, v) * 2;
    return v + t * q.w + cross(a, t);
}

// Turned to the right, up and clockwise, in radians, as OpenXR would report it.
inline Quaternion head_turned(double yaw, double pitch, double roll) {
    const auto times = [](const Quaternion &a, const Quaternion &b) {
        const Vec3 u{a.x, a.y, a.z}, v{b.x, b.y, b.z};
        const Vec3 r = v * a.w + u * b.w + cross(u, v);
        return Quaternion{r.x, r.y, r.z, a.w * b.w - dot(u, v)};
    };
    const Quaternion y{0, std::sin(-yaw / 2), 0, std::cos(yaw / 2)};
    const Quaternion x{std::sin(pitch / 2), 0, 0, std::cos(pitch / 2)};
    const Quaternion z{0, 0, std::sin(-roll / 2), std::cos(roll / 2)};
    return times(y, times(x, z));
}

// Where the head rests and which way is straight ahead, in OpenXR's space.
struct Seat {
    Vec3 origin;
    double yaw = 0; // about the vertical, to the left

    // Of a direction or, less the origin, a place.
    Vec3 from_openxr(const Vec3 &v) const {
        const double c = std::cos(yaw), s = std::sin(yaw);
        return {c * v.x - s * v.z, v.y, -(s * v.x + c * v.z)};
    }
    void look_ahead(const Quaternion &head) {
        const Vec3 f = rotate(head, {0, 0, -1});
        if (std::hypot(f.x, f.z) > 1e-3) // else straight up or down
            yaw = std::atan2(-f.x, -f.z);
    }
    // The places are those of the eyes, in OpenXR's space. The head cannot leave
    // the car; the eyes keep their distance.
    void place(const std::array<Vec3, 2> &places, const std::array<Quaternion, 2> &turned,
               std::array<EyeView, 2> &eyes) const {
        constexpr double reach = 0.5;
        const Vec3 middle = (places[0] + places[1]) * 0.5, moved = middle - origin;
        const Vec3 kept = moved * (reach / std::max(reach, length(moved)));
        for (std::size_t i = 0; i < 2; ++i) {
            eyes[i].position = from_openxr(kept + places[i] - middle);
            eyes[i].forward = from_openxr(rotate(turned[i], {0, 0, -1}));
            eyes[i].up = from_openxr(rotate(turned[i], {0, 1, 0}));
        }
    }
};

// What the engine has to look at for both eyes and for how far the head turns until
// the picture is there.
inline HeadLook look_of(const std::array<EyeView, 2> &eyes) {
    const Vec3 forward = normalize(eyes[0].forward + eyes[1].forward),
               right = normalize(cross(eyes[0].up + eyes[1].up, forward)),
               up = cross(forward, right);
    double widest = 0;
    for (const EyeView &e : eyes)
        for (const double side : {e.left, e.right})
            for (const double height : {e.down, e.up_tangent}) {
                const Vec3 corner = e.forward + cross(e.up, e.forward) * side + e.up * height;
                const double ahead = std::max(0.05, dot(corner, forward));
                widest = std::max({widest, std::abs(dot(corner, right)) / ahead,
                                   std::abs(dot(corner, up)) / ahead});
            }
    constexpr double margin = 0.3, most = 1.35; // radians
    HeadLook look;
    look.axes = {right.x, right.y, right.z, up.x, up.y, up.z, forward.x, forward.y, forward.z};
    look.tangent = std::tan(std::min(most, std::atan(widest) + margin));
    return look;
}

} // namespace cnd
