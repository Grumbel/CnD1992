// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr_math.hpp"
#include <iostream>
#include <string>

namespace {
int failures = 0;

void expect(bool ok, const std::string &what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}
bool near(const cnd::Vec3 &a, const cnd::Vec3 &b) { return cnd::length(a - b) < 1e-9; }

constexpr double right_angle = 1.5707963267948966;

std::array<cnd::EyeView, 2> eyes_of(const cnd::Seat &seat, const cnd::Quaternion &head) {
    const cnd::Vec3 right = cnd::rotate(head, {0.03, 0, 0});
    std::array<cnd::EyeView, 2> eyes;
    seat.place({seat.origin - right, seat.origin + right}, {head, head}, eyes);
    return eyes;
}
} // namespace

int main() {
    const cnd::Seat seat;
    auto eyes = eyes_of(seat, {});
    expect(near(eyes[0].position, {-0.03, 0, 0}) && near(eyes[0].forward, {0, 0, 1}), "at rest");
    eyes = eyes_of(seat, cnd::head_turned(right_angle, 0, 0));
    expect(near(eyes[0].forward, {1, 0, 0}), "a turn to the right");
    expect(near(eyes[0].position, {0, 0, 0.03}), "the left eye is then in front");
    eyes = eyes_of(seat, cnd::head_turned(0, right_angle / 2, 0));
    expect(eyes[0].forward.y > 0.7 && eyes[0].forward.z > 0.7, "a look up");
    eyes = eyes_of(seat, cnd::head_turned(0, 0, right_angle));
    expect(near(eyes[0].up, {1, 0, 0}), "a clockwise roll");

    cnd::Seat moved;
    const auto head = cnd::head_turned(1, 0.2, 0);
    moved.origin = {1, 2, 3};
    moved.look_ahead(head);
    eyes = eyes_of(moved, head);
    expect(std::abs(eyes[0].forward.x) < 1e-9 && eyes[0].forward.z > 0.9, "a new direction ahead");

    // The engine's view has right, up and forward of the head, and room to spare.
    const auto look = cnd::look_of(eyes_of(seat, cnd::head_turned(right_angle, 0, 0)));
    expect(near({look.axes[0], look.axes[1], look.axes[2]}, {0, 0, -1}), "the head's right");
    expect(near({look.axes[6], look.axes[7], look.axes[8]}, {1, 0, 0}), "the head's forward");
    expect(look.tangent > 1.2 && look.tangent < 5, "a margin around the view");

    if (!failures)
        std::cout << "all VR tests passed\n";
    return failures ? 1 : 0;
}
