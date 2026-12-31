// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scene_capture.hpp"
#include "machine.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>
#include <unordered_map>
#include <utility>

namespace cnd {
namespace {
// Segments, relative to the one the program is loaded to.
constexpr unsigned engine_code = 0x2e35, engine_data = 0x12b5;
constexpr unsigned raster_code = 0x6d06, raster_data = 0x5d61;
constexpr unsigned game_data = 0x77ab;

// The engine's data segment.
constexpr unsigned object_shift = 0x0000; // coordinates are shifted left by it
constexpr unsigned object_scale = 0x2120; // and by the negative of this one
constexpr unsigned vertex_list = 0x00b8;  // of the current object: x, y, z, flags, shade
constexpr unsigned clip_list = 0x1a80, clip_end = 0x20b6;
constexpr unsigned matrix = 0x0084; // the camera's, to which the lens is applied
constexpr unsigned camera =
    0x1f4a; // as it was before; where the world's x, y and z axes are for the eye
constexpr unsigned lens = 0x1f44;    // factors of x, y and z, as 1.15 fractions
constexpr unsigned horizon = 0x00a8; // the normal of the ground, before the lens
constexpr unsigned polygon_mode = 0x007a, shade_base = 0x2109;
constexpr unsigned sprite_table = 0x004a;
constexpr unsigned sprite_u = 0xa43e, sprite_v = 0xa440, sprite_segment = 0xa442;
constexpr unsigned mode_shaded = 0x2311;
// The rasterizer's.
constexpr unsigned fill_color = 0x8765, fill_routine = 0x8766;
constexpr unsigned fill_half = 0x0f75; // skips every other pixel
// The game's.
constexpr unsigned view_rectangle = 0xd2b5; // left, top, right, bottom; rows count upwards
constexpr unsigned ground_colors = 0x06f2;  // materials above and below the horizon
constexpr unsigned panorama = 0xaef2;       // sprites on the horizon, clockwise from the z axis
constexpr unsigned panorama_size = 35;
} // namespace

struct SceneCapture::Impl {
    Machine &machine;
    SceneCapture &owner;
    unsigned base = 0; // the program's segment while the watches are set
    std::vector<std::uint32_t> watched;
    std::shared_ptr<Scene> building;
    std::shared_ptr<const Scene> shown;
    std::uint64_t number = 0;
    SceneView *view = nullptr; // while the engine is drawing
    std::array<double, 3> scale{1, 1, 1};
    std::optional<HeadLook> head; // of the view being drawn
    bool far_away = false;        // the sky is being drawn
    bool from_list = false;       // the polygon to be clipped is taken already
    int pending_shift = 0;
    // Points of the world have a shift of their own. It is good for as long as the
    // vertex has these coordinates.
    struct Shifted {
        std::array<std::int16_t, 3> at{};
        int shift = 0;
    };
    std::unordered_map<unsigned, Shifted> shifted;
    std::unordered_map<std::uint64_t, std::shared_ptr<const SceneTexture>> textures;

    Impl(Machine &m, SceneCapture &o) : machine(m), owner(o) {}

    std::uint32_t address(unsigned segment, unsigned offset) const {
        return (base + segment) * 16 + (offset & 0xffff);
    }
    std::uint8_t byte(unsigned segment, unsigned offset) const {
        return machine.memory()[address(segment, offset)];
    }
    std::uint16_t word(unsigned segment, unsigned offset) const {
        return std::uint16_t(byte(segment, offset) | byte(segment, offset + 1) << 8);
    }
    std::int16_t value(unsigned offset) const { return std::int16_t(word(engine_data, offset)); }
    std::uint16_t reg(Reg r) const { return machine.cpu().get(r); }
    // Words of the display list from DS:SI on. The list may be in expanded memory.
    std::uint16_t operand(unsigned index) const {
        const std::uint32_t at =
            std::uint32_t(reg(Reg::ds)) * 16 + std::uint16_t(reg(Reg::si) + 2 * index);
        const auto bytes = machine.read(at, 2);
        return std::uint16_t(bytes[0] | bytes[1] << 8);
    }

    double object_unit() const {
        return std::ldexp(1.0, value(object_scale) - int(byte(engine_data, object_shift)));
    }
    SceneVertex vertex(double x, double y, double z, double unit) const {
        SceneVertex v;
        v.x = float(x * unit / scale[0]);
        v.y = float(y * unit / scale[1]);
        v.z = float(z * unit / scale[2]);
        v.w = far_away ? 0 : 1;
        return v;
    }
    // One of the object's vertices, by its offset in the list.
    SceneVertex listed(unsigned offset) const {
        const unsigned at = vertex_list + offset;
        const std::array<std::int16_t, 3> c{value(at), value(at + 2), value(at + 4)};
        double unit = object_unit();
        if (const auto found = shifted.find(offset & 0xffff);
            found != shifted.end() && found->second.at == c)
            unit = std::ldexp(1.0, -found->second.shift);
        SceneVertex v = vertex(c[0], c[1], c[2], unit);
        v.u = std::uint8_t(byte(engine_data, at + 7) + byte(engine_data, shade_base));
        return v;
    }
    // One that is about to be clipped.
    SceneVertex clipped(unsigned at) const {
        return vertex(value(at), value(at + 2), value(at + 4), object_unit());
    }

    void add(ScenePrimitive::Kind kind, std::initializer_list<SceneVertex> vertices) {
        add(kind, std::vector<SceneVertex>(vertices));
    }
    void add(ScenePrimitive::Kind kind, const std::vector<SceneVertex> &vertices,
             std::shared_ptr<const SceneTexture> texture = nullptr) {
        ScenePrimitive p;
        p.kind = kind;
        p.color = byte(raster_data, fill_color);
        p.half = word(raster_data, fill_routine) == fill_half;
        p.first = std::uint32_t(view->vertices.size());
        p.count = std::uint32_t(vertices.size());
        p.texture = std::move(texture);
        view->vertices.insert(view->vertices.end(), vertices.begin(), vertices.end());
        view->primitives.push_back(std::move(p));
    }
    bool shaded() const { return value(polygon_mode) == std::int16_t(mode_shaded); }

    // ---- what the engine does ----

    void begin_view() {
        if (!building)
            building = std::make_shared<Scene>();
        view = &building->views.emplace_back();
        far_away = from_list = false;
        shifted.clear();
        machine.vga().marking(true);
    }
    // The camera's axes are complete, and all that depends on them follows.
    void turn_head() {
        head = owner.head;
        if (!head)
            return;
        const auto &h = head->axes;
        for (unsigned row = 0; row < 3; ++row) {
            const unsigned at = matrix + 6 * row;
            const double v[3]{double(value(at)), double(value(at + 2)), double(value(at + 4))};
            for (unsigned i = 0; i < 3; ++i)
                poke(at + 2 * i, h[3 * i] * v[0] + h[3 * i + 1] * v[1] + h[3 * i + 2] * v[2]);
        }
    }
    void poke(unsigned offset, double number) {
        const auto word = std::uint16_t(std::lround(std::clamp(number, -32767.0, 32767.0)));
        const std::uint32_t at = address(engine_data, offset);
        machine.memory()[at] = std::uint8_t(word);
        machine.memory()[at + 1] = std::uint8_t(word >> 8);
    }
    void end_view() {
        if (view && head) // back to the axes of the game's camera
            for (SceneVertex &v : view->vertices) {
                const auto &h = head->axes;
                const double x = v.x, y = v.y, z = v.z;
                v.x = float(h[0] * x + h[3] * y + h[6] * z);
                v.y = float(h[1] * x + h[4] * y + h[7] * z);
                v.z = float(h[2] * x + h[5] * y + h[8] * z);
            }
        head.reset();
        view = nullptr;
        machine.vga().marking(false);
    }
    void set_lens() {
        const auto factor = [&](unsigned i) {
            return std::max(1.0, double(value(lens + 2 * i))) / 32768;
        };
        view->tan_side = factor(2) / factor(0);
        view->tan_up = factor(2) / factor(1);
        if (head) {
            poke(lens, 32767 / head->tangent);
            poke(lens + 2, 32767 / head->tangent);
            poke(lens + 4, 32767);
        } else if (owner.widen > 1)
            poke(lens, std::max(1.0, std::floor(value(lens) / owner.widen)));
        scale = {factor(0), factor(1), factor(2)};
        const double width = std::max(1, machine.width()), height = std::max(1, machine.height());
        const auto edge = [&](unsigned i) {
            return double(std::int16_t(word(game_data, view_rectangle + 2 * i)));
        };
        view->left = edge(0) / width;
        view->right = (edge(2) + 1) / width;
        view->top = 1 - (std::max(edge(1), edge(3)) + 1) / height;
        view->bottom = 1 - std::min(edge(1), edge(3)) / height;
    }

    std::uint8_t material_color(unsigned material) const {
        return byte(raster_data, 0xdec + 2 * material + 1);
    }
    // Two half spaces, whose edges are at infinity.
    void ground() {
        const std::array<double, 3> up{value(horizon) * scale[0], value(horizon + 2) * scale[1],
                                       value(horizon + 4) * scale[2]};
        const double length = std::hypot(up[0], up[1], up[2]);
        if (length == 0)
            return;
        const std::array<double, 3> n{up[0] / length, up[1] / length, up[2] / length};
        // Any two directions along the ground.
        const unsigned least = std::abs(n[0]) < std::abs(n[1]) ? 0 : 1;
        std::array<double, 3> a{}, axis{};
        axis[least] = 1;
        const auto cross = [](const std::array<double, 3> &p, const std::array<double, 3> &q) {
            return std::array<double, 3>{p[1] * q[2] - p[2] * q[1], p[2] * q[0] - p[0] * q[2],
                                         p[0] * q[1] - p[1] * q[0]};
        };
        a = cross(n, axis);
        const double size = std::hypot(a[0], a[1], a[2]);
        for (double &x : a)
            x /= size;
        const auto b = cross(n, a);
        const auto half = [&](double side, unsigned material) {
            constexpr int corners = 16;
            const auto direction = [&](double p, double q, double r) {
                SceneVertex v;
                v.x = float(a[0] * p + b[0] * q + n[0] * r);
                v.y = float(a[1] * p + b[1] * q + n[1] * r);
                v.z = float(a[2] * p + b[2] * q + n[2] * r);
                v.w = 0;
                return v;
            };
            for (int i = 0; i < corners; ++i) {
                const double s = 2 * std::numbers::pi * i / corners,
                             t = 2 * std::numbers::pi * (i + 1) / corners;
                add(ScenePrimitive::polygon,
                    {direction(0, 0, side), direction(std::cos(s), std::sin(s), 0),
                     direction(std::cos(t), std::sin(t), 0)});
                view->primitives.back().color = material_color(material);
                view->primitives.back().half = false;
            }
        };
        half(1, word(game_data, ground_colors));
        half(-1, word(game_data, ground_colors + 2));
    }

    // The original puts the few in sight next to each other along a straight line.
    void scenery() {
        std::array<double, 9> axes{};
        for (unsigned i = 0; i < 9; ++i)
            axes[i] = value(camera + 2 * i) / 32768.0;
        constexpr double width = 2 * std::numbers::pi / panorama_size;
        for (unsigned i = 0; i < panorama_size; ++i) {
            const unsigned entry = word(game_data, panorama + 2 * i);
            const unsigned last_row = word(raster_data, entry + 8);
            const auto image = texture(word(raster_data, entry + 0x18),
                                       word(raster_data, entry + 0xa) + 1u, last_row + 1u);
            if (!image)
                continue;
            const auto corner = [&](unsigned right, unsigned up) {
                const double angle = width * (i + right), x = std::sin(angle),
                             y = up * width * last_row / 64, z = std::cos(angle);
                SceneVertex v;
                v.x = float(x * axes[0] + y * axes[3] + z * axes[6]);
                v.y = float(x * axes[1] + y * axes[4] + z * axes[7]);
                v.z = float(x * axes[2] + y * axes[5] + z * axes[8]);
                v.w = 0;
                v.u = float(right);
                v.v = float(1 - up);
                return v;
            };
            add(ScenePrimitive::sprite, {corner(0, 1), corner(1, 1), corner(1, 0), corner(0, 0)},
                image);
        }
    }

    // The vertices' offsets are the next operands.
    void polygon(unsigned count) {
        if (count < 3 || count > 64)
            return;
        std::vector<SceneVertex> corners;
        for (unsigned i = 0; i < count; ++i)
            corners.push_back(listed(operand(i)));
        add(shaded() ? ScenePrimitive::shaded : ScenePrimitive::polygon, corners);
    }
    // One that the engine made up, such as a thick line.
    void made_polygon() {
        const unsigned end = word(engine_data, clip_end);
        if (end < clip_list + 3 * 8 || end > clip_list + 64 * 8)
            return;
        std::vector<SceneVertex> corners;
        for (unsigned at = clip_list; at < end; at += 8)
            corners.push_back(clipped(at));
        add(ScenePrimitive::polygon, corners);
    }
    void line() { add(ScenePrimitive::line, {listed(reg(Reg::di)), listed(reg(Reg::bx))}); }

    std::shared_ptr<const SceneTexture> texture(unsigned segment, unsigned width, unsigned height) {
        if (!width || !height || width > 256 || width * height > 65536)
            return nullptr;
        const auto texels = machine.read(segment * 16, std::size_t(width) * height);
        std::uint64_t hash = 14695981039346656037u ^ width;
        for (const std::uint8_t texel : texels)
            hash = (hash ^ texel) * 1099511628211u;
        auto &entry = textures[hash];
        if (!entry)
            entry = std::make_shared<SceneTexture>(
                SceneTexture{int(width), int(height), {texels.begin(), texels.end()}});
        return entry;
    }
    void sprite() {
        const unsigned end = word(engine_data, clip_end);
        const unsigned last_u = word(engine_data, sprite_u), last_v = word(engine_data, sprite_v);
        if (end < clip_list + 3 * 12 || end > clip_list + 16 * 12 || !last_u || !last_v)
            return;
        const auto image =
            texture(word(engine_data, sprite_segment), last_u + 1, last_v / (last_u + 1) + 1);
        if (!image)
            return;
        std::vector<SceneVertex> corners;
        for (unsigned at = clip_list; at < end; at += 12) {
            corners.push_back(clipped(at));
            corners.back().u = float(word(engine_data, at + 8) / 256.0 / last_u);
            corners.back().v = float(double(word(engine_data, at + 10)) / last_v);
        }
        add(ScenePrimitive::sprite, corners, image);
    }
    // Always upright on the screen, or for a head that may tilt, in the world. The vertex is in the
    // middle, or with a negative height at the foot.
    void upright_sprite(unsigned offset, int width, int height, unsigned number) {
        const unsigned entry = word(engine_data, sprite_table + 2 * number);
        if (value(vertex_list + offset + 4) <= 0 || entry >= 0xfffe)
            return;
        const auto image =
            texture(word(raster_data, entry + 0x18), word(raster_data, entry + 0xa) + 1u,
                    word(raster_data, entry + 8) + 1u);
        if (!image)
            return;
        const SceneVertex middle = listed(offset);
        const double unit = std::ldexp(0.5, value(object_scale)), half = std::abs(height) * unit;
        std::array<double, 3> right{1, 0, 0}, up{0, 1, 0};
        if (head) {
            for (unsigned i = 0; i < 3; ++i)
                up[i] = value(camera + 6 + 2 * i) / 32768.0;
            right = {up[1] * middle.z - up[2] * middle.y, up[2] * middle.x - up[0] * middle.z,
                     up[0] * middle.y - up[1] * middle.x};
            const double size = std::max(1e-6, std::hypot(right[0], right[1], right[2]));
            for (double &c : right)
                c /= size;
        }
        const auto corner = [&](int x, int y) {
            SceneVertex v = middle;
            const double across = x * width * unit, above = (height < 0 ? y + 1 : y) * half;
            v.x += float(across * right[0] + above * up[0]);
            v.y += float(across * right[1] + above * up[1]);
            v.z += float(across * right[2] + above * up[2]);
            v.u = float(x + 1) / 2;
            v.v = float(1 - y) / 2;
            return v;
        };
        add(ScenePrimitive::sprite, {corner(-1, 1), corner(1, 1), corner(1, -1), corner(-1, -1)},
            image);
    }
    // Operands: a vertex and the radius.
    void disc() {
        const SceneVertex middle = listed(operand(0));
        const double radius = std::int16_t(operand(1)) * std::ldexp(1.0, value(object_scale));
        std::vector<SceneVertex> rim;
        constexpr int corners = 32;
        for (int i = 0; i < corners; ++i) {
            const double t = 2 * std::numbers::pi * i / corners;
            rim.push_back(middle);
            rim.back().x += float(std::cos(t) * radius);
            rim.back().y += float(std::sin(t) * radius);
        }
        add(ScenePrimitive::polygon, rim);
    }

    void flip() {
        if (building) {
            building->number = ++number;
            shown = std::move(building);
        }
        building.reset();
        if (textures.size() > 1000)
            textures.clear();
    }

    void watch(std::uint32_t at, std::function<void()> action) {
        machine.cpu().watch(at, std::move(action));
        watched.push_back(at);
    }
    void clear_watches() {
        for (const std::uint32_t at : watched)
            machine.cpu().unwatch(at);
        watched.clear();
    }

    void set_watches(unsigned segment) {
        base = segment;
        const auto engine = [&](unsigned offset, std::function<void()> action) {
            watch(address(engine_code, offset), [this, action = std::move(action)] {
                if (view)
                    action();
            });
        };
        watch(address(engine_code, 0x0022), [this] { begin_view(); });
        watch(address(engine_code, 0x01da), [this] { end_view(); });
        watch(address(raster_code, 0x0da9), [this] { flip(); });
        engine(0x01ef, [this] { turn_head(); });
        engine(0x037a, [this] { set_lens(); });
        watch(address(raster_code, 0x0032), [this] {
            if (view)
                ground();
        });
        // Sky and clouds.
        engine(0x0169, [this] { far_away = true; });
        engine(0x016d, [this] { far_away = false; });
        engine(0x018b, [this] { far_away = true; });
        engine(0x018e, [this] { far_away = false; });
        watch(address(0, 0x8bd9), [this] {
            if (view)
                scenery();
        });
        // Points of the world: the shift is in AL before, the vertex in DI after.
        for (const unsigned at : {0x581bu, 0x5975u})
            engine(at, [this] { pending_shift = machine.cpu().get(Reg::al); });
        for (const unsigned at : {0x5845u, 0x599fu})
            engine(at, [this] {
                const unsigned offset = reg(Reg::di);
                shifted[offset] = {{value(vertex_list + offset), value(vertex_list + offset + 2),
                                    value(vertex_list + offset + 4)},
                                   pending_shift};
            });
        // Polygons to be clipped, those that need not be, and thick lines.
        engine(0x1f8e, [this] {
            polygon(reg(Reg::cx));
            from_list = true;
        });
        engine(0x1fab, [this] { from_list = false; });
        engine(0x1fc6, [this] {
            if (!std::exchange(from_list, false))
                made_polygon();
        });
        engine(0x435e, [this] { polygon(reg(Reg::ax)); });
        engine(0x43c5, [this] { made_polygon(); });
        engine(0x1990, [this] { line(); });
        engine(0x485c, [this] { line(); });
        engine(0x1941, [this] { add(ScenePrimitive::point, {listed(operand(0))}); });
        engine(0x18c3, [this] { disc(); });
        engine(0x3d0a, [this] {
            const auto size = std::int16_t(operand(1));
            upright_sprite(operand(0), size, size, operand(2));
        });
        // In place of the operation that turns with the picture, unless it can tilt.
        engine(0x3e83, [this] {
            upright_sprite(operand(0), std::int16_t(operand(1)), std::int16_t(operand(2)),
                           operand(3));
        });
        engine(0x6c6e, [this] {
            if (byte(engine_data, 0x2090)) // otherwise it goes on to the next one
                sprite();
        });
        engine(0x6c75, [this] { sprite(); });
    }
};

SceneCapture::SceneCapture(Machine &machine) : impl_(std::make_unique<Impl>(machine, *this)) {}
SceneCapture::~SceneCapture() { impl_->clear_watches(); }

void SceneCapture::update() {
    Impl &s = *impl_;
    // The program unpacks itself some time after its start.
    const unsigned segment = s.machine.load_segment();
    const std::size_t at = (std::size_t(segment) + engine_code) * 16 + 0x22;
    const auto memory = s.machine.memory();
    const auto data = std::uint16_t(segment + engine_data);
    const std::array<std::uint8_t, 13> start{0xb8,
                                             std::uint8_t(data),
                                             std::uint8_t(data >> 8),
                                             0x8e,
                                             0xd8,
                                             0x8e,
                                             0xc0,
                                             0xc7,
                                             0x06,
                                             0x9a,
                                             0x20,
                                             0xf0,
                                             0x0a};
    const bool there = segment && at + start.size() <= memory.size() &&
                       std::equal(start.begin(), start.end(), memory.begin() + std::ptrdiff_t(at));
    if (there && s.base != segment) {
        s.clear_watches();
        s.set_watches(segment);
    } else if (!there && s.base) {
        s.clear_watches();
        s.end_view();
        s.building.reset();
        s.shown.reset();
        s.base = 0;
    }
}

std::shared_ptr<const Scene> SceneCapture::shown() const {
    return impl_->machine.video_mode() == 0x13 ? impl_->shown : nullptr;
}

} // namespace cnd
