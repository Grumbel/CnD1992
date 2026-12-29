// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gl_view.hpp"
#include "gl_functions.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <string>

namespace cnd {
namespace {
// What a_look.w says about a vertex.
enum Look { flat = 0, half_covered = 1, textured = 2 };

const char *vertex_source = R"(#version 330 core
layout(location = 0) in vec4 a_position;
layout(location = 1) in vec4 a_other;
layout(location = 2) in vec4 a_look; // u, v, side of a line, kind
uniform mat4 u_matrix;
uniform vec2 u_pixel; // half a line's width in normalized coordinates
centroid out vec2 v_look;
flat out int v_kind;
void main() {
    const float near = 0.001;
    vec4 at = u_matrix * a_position;
    if (a_look.z != 0.0) {
        vec4 other = u_matrix * a_other;
        if (at.w < near && other.w > near)
            at = mix(at, other, (near - at.w) / (other.w - at.w));
        else if (other.w < near && at.w > near)
            other = mix(other, at, (near - other.w) / (at.w - other.w));
        vec2 along = (other.xy / other.w - at.xy / at.w) / u_pixel;
        float size = length(along);
        along = size > 0.0 ? along / size : vec2(1.0, 0.0);
        at.xy += (vec2(-along.y, along.x) * a_look.z - along) * u_pixel * at.w;
    }
    gl_Position = at;
    v_look = a_look.xy;
    v_kind = int(a_look.w);
}
)";
const char *fragment_source = R"(#version 330 core
centroid in vec2 v_look;
flat in int v_kind;
uniform sampler2D u_palette, u_texture;
out vec4 color;
vec3 entry(int index) { return texelFetch(u_palette, ivec2(clamp(index, 0, 255), 0), 0).rgb; }
void main() {
    if (v_kind == 2) {
        int index = int(texture(u_texture, v_look).r * 255.0 + 0.5);
        if (index == 255)
            discard;
        color = vec4(entry(index), 1.0);
        return;
    }
    // Shades that follow each other in the palette.
    float low = floor(v_look.x + 0.002);
    vec3 c = mix(entry(int(low)), entry(int(low) + 1), max(0.0, v_look.x - low));
    color = vec4(c, v_kind == 1 ? 0.5 : 1.0);
}
)";
const char *picture_vertex_source = R"(#version 330 core
layout(location = 0) in vec4 a_position;
layout(location = 2) in vec4 a_look;
uniform mat4 u_matrix;
out vec2 v_place;
void main() {
    v_place = a_look.xy;
    gl_Position = u_matrix * a_position;
}
)";
const char *picture_fragment_source = R"(#version 330 core
in vec2 v_place;
uniform sampler2D u_picture;
uniform float u_brightness;
out vec4 color;
void main() {
    color = texture(u_picture, v_place);
    if (color.a < 0.5)
        discard;
    color.rgb *= u_brightness;
}
)";

using Point = std::array<double, 2>;
double area(const Point &a, const Point &b, const Point &c) {
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}

// The corners of triangles that fill a flat polygon of any shape, by cutting off ears.
std::vector<unsigned> triangulate(std::span<const SceneVertex> v) {
    const unsigned count = unsigned(v.size());
    std::vector<unsigned> result;
    double n[3]{};
    for (unsigned i = 0; i < count; ++i) {
        const SceneVertex &a = v[i], &b = v[(i + 1) % count];
        n[0] += (double(a.y) - b.y) * (double(a.z) + b.z);
        n[1] += (double(a.z) - b.z) * (double(a.x) + b.x);
        n[2] += (double(a.x) - b.x) * (double(a.y) + b.y);
    }
    // Leave out the axis that the polygon faces most.
    const unsigned axis = std::abs(n[0]) > std::abs(n[1])
                              ? (std::abs(n[0]) > std::abs(n[2]) ? 0 : 2)
                              : (std::abs(n[1]) > std::abs(n[2]) ? 1 : 2);
    std::vector<Point> flat(count);
    for (unsigned i = 0; i < count; ++i) {
        const double c[3]{v[i].x, v[i].y, v[i].z};
        flat[i] = {c[(axis + 1) % 3], c[(axis + 2) % 3]};
    }
    const double sign = n[axis] < 0 ? -1 : 1;
    std::vector<unsigned> left(count);
    for (unsigned i = 0; i < count; ++i)
        left[i] = i;
    while (left.size() > 3) {
        const std::size_t size = left.size();
        std::size_t ear = size;
        for (std::size_t i = 0; i < size && ear == size; ++i) {
            const Point &a = flat[left[(i + size - 1) % size]], &b = flat[left[i]],
                        &c = flat[left[(i + 1) % size]];
            if (area(a, b, c) * sign < 0)
                continue;
            bool empty = true;
            for (std::size_t k = 0; k < size && empty; ++k) {
                const Point &p = flat[left[k]];
                if (p == a || p == b || p == c)
                    continue;
                empty = !(area(a, b, p) * sign > 0 && area(b, c, p) * sign > 0 &&
                          area(c, a, p) * sign > 0);
            }
            if (empty)
                ear = i;
        }
        if (ear == size) // it crosses itself; the rest becomes a fan
            ear = 1;
        result.insert(result.end(),
                      {left[(ear + size - 1) % size], left[ear], left[(ear + 1) % size]});
        left.erase(left.begin() + std::ptrdiff_t(ear));
    }
    if (left.size() == 3)
        result.insert(result.end(), left.begin(), left.end());
    return result;
}
} // namespace

struct GlView::Gl : GlFunctions {
    using GlFunctions::GlFunctions;

    unsigned link(const char *vertex_text, const char *fragment_text) {
        const unsigned v = compile(GL_VERTEX_SHADER, vertex_text),
                       f = compile(GL_FRAGMENT_SHADER, fragment_text), program = CreateProgram();
        AttachShader(program, v);
        AttachShader(program, f);
        LinkProgram(program);
        int ok = 0;
        GetProgramiv(program, GL_LINK_STATUS, &ok);
        if (!ok)
            throw std::runtime_error("shader program does not link");
        DeleteShader(v);
        DeleteShader(f);
        return program;
    }
    unsigned texture() {
        unsigned name = 0;
        GenTextures(1, &name);
        BindTexture(GL_TEXTURE_2D, name);
        TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, int(GL_NEAREST));
        TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, int(GL_NEAREST));
        TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, int(GL_CLAMP_TO_EDGE));
        TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, int(GL_CLAMP_TO_EDGE));
        return name;
    }
    void target(const GlRectangle &r) {
        Viewport(r.x, r.y, r.width, r.height);
        Enable(GL_SCISSOR_TEST);
        Scissor(r.x, r.y, r.width, r.height);
    }
};

GlView::GlView(GlLoader loader) : gl_(std::make_unique<Gl>(loader)) {
    Gl &gl = *gl_;
    program_ = gl.link(vertex_source, fragment_source);
    picture_program_ = gl.link(picture_vertex_source, picture_fragment_source);
    u_matrix_ = gl.GetUniformLocation(program_, "u_matrix");
    u_pixel_ = gl.GetUniformLocation(program_, "u_pixel");
    u_picture_matrix_ = gl.GetUniformLocation(picture_program_, "u_matrix");
    u_brightness_ = gl.GetUniformLocation(picture_program_, "u_brightness");
    gl.UseProgram(program_);
    gl.Uniform1i(gl.GetUniformLocation(program_, "u_texture"), 0);
    gl.Uniform1i(gl.GetUniformLocation(program_, "u_palette"), 1);
    gl.GenVertexArrays(1, &array_);
    gl.BindVertexArray(array_);
    gl.GenBuffers(1, &buffer_);
    gl.BindBuffer(GL_ARRAY_BUFFER, buffer_);
    gl.GenBuffers(1, &quad_);
    set_attributes();
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    palette_ = gl.texture();
    picture_ = gl.texture();
}

void GlView::set_attributes() { // of the bound buffer
    for (unsigned i = 0; i < 3; ++i) {
        gl_->EnableVertexAttribArray(i);
        gl_->VertexAttribPointer(i, 4, GL_FLOAT, 0, sizeof(Vertex),
                                 reinterpret_cast<const void *>(std::size_t(i) * 16));
    }
}

GlView::~GlView() {
    Gl &gl = *gl_;
    for (const auto &[image, uploaded] : textures_)
        gl.DeleteTextures(1, &uploaded.name);
    gl.DeleteTextures(1, &palette_);
    gl.DeleteTextures(1, &picture_);
    gl.DeleteBuffers(1, &buffer_);
    gl.DeleteBuffers(1, &quad_);
    gl.DeleteVertexArrays(1, &array_);
    gl.DeleteProgram(program_);
    gl.DeleteProgram(picture_program_);
}

void GlView::palette(const std::array<std::array<std::uint8_t, 3>, 256> &colors) {
    std::array<std::uint8_t, 1024> texels{};
    for (std::size_t i = 0; i < 256; ++i) {
        std::copy(colors[i].begin(), colors[i].end(), texels.begin() + std::ptrdiff_t(4 * i));
        texels[4 * i + 3] = 255;
    }
    gl_->ActiveTexture(GL_TEXTURE0);
    gl_->BindTexture(GL_TEXTURE_2D, palette_);
    gl_->TexImage2D(GL_TEXTURE_2D, 0, int(GL_RGBA), 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                    texels.data());
}

void GlView::clear(const GlRectangle &area) {
    gl_->target(area);
    gl_->ClearColor(0, 0, 0, 1);
    gl_->Clear(GL_COLOR_BUFFER_BIT);
}

unsigned GlView::texture_of(const std::shared_ptr<const SceneTexture> &image) {
    Uploaded &entry = textures_[image.get()];
    if (!entry.name) {
        entry.image = image;
        entry.name = gl_->texture();
        gl_->TexImage2D(GL_TEXTURE_2D, 0, int(GL_R8), image->width, image->height, 0, GL_RED,
                        GL_UNSIGNED_BYTE, image->texels.data());
    }
    entry.used = uploads_;
    return entry.name;
}

void GlView::upload(const SceneView &view) {
    ++uploads_;
    vertices_.clear();
    batches_.clear();
    batches_.push_back({});
    gl_->ActiveTexture(GL_TEXTURE0);
    for (const ScenePrimitive &p : view.primitives) {
        const std::span<const SceneVertex> v(view.vertices.data() + p.first, p.count);
        const SceneTexture *texture = p.kind == ScenePrimitive::sprite ? p.texture.get() : nullptr;
        if (texture && batches_.back().texture != texture) {
            texture_of(p.texture);
            // Until the next texture, others do not mind.
            if (batches_.back().texture)
                batches_.push_back({int(vertices_.size()), 0, texture});
            else
                batches_.back().texture = texture;
        }
        const auto vertex = [&](const SceneVertex &a, const SceneVertex &b, float side) {
            Vertex out{{a.x, a.y, a.z, a.w},
                       {b.x, b.y, b.z, b.w},
                       float(p.color),
                       0,
                       side,
                       float(p.half ? half_covered : flat)};
            if (texture) {
                out.u = a.u;
                out.v = a.v;
                out.kind = textured;
            } else if (p.kind == ScenePrimitive::shaded)
                out.u = a.u;
            vertices_.push_back(out);
        };
        // The sides are swapped at the other end, whose direction is the opposite.
        const auto line = [&](const SceneVertex &a, const SceneVertex &b) {
            vertex(a, b, 1), vertex(a, b, -1), vertex(b, a, 1);
            vertex(b, a, 1), vertex(b, a, -1), vertex(a, b, 1);
        };
        if (p.kind == ScenePrimitive::line || p.kind == ScenePrimitive::point) {
            line(v.front(), v.back());
        } else {
            for (const unsigned corner : triangulate(v))
                vertex(v[corner], v[corner], 0);
            // The original fills all pixels that an edge touches. So thin things stay
            // visible, there are no gaps where polygons hardly meet, and lines below
            // such an edge do not show.
            if (!texture && !p.half)
                for (std::size_t i = 0; i < v.size(); ++i)
                    line(v[i], v[(i + 1) % v.size()]);
        }
        batches_.back().count = int(vertices_.size()) - batches_.back().first;
    }
    gl_->BindBuffer(GL_ARRAY_BUFFER, buffer_);
    gl_->BufferData(GL_ARRAY_BUFFER, std::ptrdiff_t(vertices_.size() * sizeof(Vertex)),
                    vertices_.data(), GL_STREAM_DRAW);
    for (auto i = textures_.begin(); i != textures_.end();)
        if (i->second.used + 1000 < uploads_) {
            gl_->DeleteTextures(1, &i->second.name);
            i = textures_.erase(i);
        } else
            ++i;
}

void GlView::draw(const GlRectangle &area, const Mat4 &matrix, float line_width) {
    Gl &gl = *gl_;
    gl.target(area);
    gl.UseProgram(program_);
    gl.UniformMatrix4fv(u_matrix_, 1, 0, matrix.data());
    gl.Uniform2f(u_pixel_, line_width / float(area.width), line_width / float(area.height));
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    gl.ActiveTexture(GL_TEXTURE0 + 1);
    gl.BindTexture(GL_TEXTURE_2D, palette_);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindVertexArray(array_);
    for (const Batch &batch : batches_) {
        if (batch.texture)
            gl.BindTexture(GL_TEXTURE_2D, textures_.at(batch.texture).name);
        gl.DrawArrays(GL_TRIANGLES, batch.first, batch.count);
    }
    gl.Disable(GL_BLEND);
}

void GlView::draw_picture(const GlRectangle &area, std::span<const std::uint32_t> pixels,
                          std::span<const std::uint8_t> hole, int columns, int rows) {
    upload_picture(pixels, hole, columns, rows);
    constexpr Mat4 none{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    draw_quad(area, none,
              {{{-1, 1, 0, 0, 0}, {1, 1, 0, 1, 0}, {-1, -1, 0, 0, 1}, {1, -1, 0, 1, 1}}});
}

void GlView::upload_picture(std::span<const std::uint32_t> pixels,
                            std::span<const std::uint8_t> hole, int columns, int rows) {
    const std::size_t count = std::size_t(columns) * std::size_t(rows);
    if (pixels.size() < count || (!hole.empty() && hole.size() < count))
        throw std::invalid_argument("the picture is too small");
    std::vector<std::uint8_t> texels(count * 4);
    for (std::size_t i = 0; i < count; ++i) {
        texels[4 * i] = std::uint8_t(pixels[i] >> 16);
        texels[4 * i + 1] = std::uint8_t(pixels[i] >> 8);
        texels[4 * i + 2] = std::uint8_t(pixels[i]);
        texels[4 * i + 3] = !hole.empty() && hole[i] ? 0 : 255;
    }
    gl_->ActiveTexture(GL_TEXTURE0);
    gl_->BindTexture(GL_TEXTURE_2D, picture_);
    gl_->TexImage2D(GL_TEXTURE_2D, 0, int(GL_RGBA), columns, rows, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                    texels.data());
}

void GlView::draw_quad(const GlRectangle &area, const Mat4 &matrix,
                       const std::array<Corner, 4> &corners, float brightness) {
    Gl &gl = *gl_;
    gl.target(area);
    gl.UseProgram(picture_program_); // its sampler is at texture unit 0
    gl.UniformMatrix4fv(u_picture_matrix_, 1, 0, matrix.data());
    gl.Uniform1f(u_brightness_, brightness);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D, picture_);
    std::array<Vertex, 4> vertices{};
    for (unsigned i = 0; i < 4; ++i) {
        const Corner &c = corners[i];
        vertices[i].position[0] = float(c.x);
        vertices[i].position[1] = float(c.y);
        vertices[i].position[2] = float(c.z);
        vertices[i].position[3] = 1;
        vertices[i].u = float(c.u);
        vertices[i].v = float(c.v);
    }
    gl.BindVertexArray(array_);
    gl.BindBuffer(GL_ARRAY_BUFFER, quad_);
    gl.BufferData(GL_ARRAY_BUFFER, sizeof vertices, vertices.data(), GL_STREAM_DRAW);
    set_attributes();
    gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    gl.BindBuffer(GL_ARRAY_BUFFER, buffer_); // the scene is drawn again for the other eye
    set_attributes();
}

std::vector<std::uint32_t> GlView::read_pixels(int width, int height) {
    std::vector<std::uint8_t> bytes(std::size_t(width) * std::size_t(height) * 4);
    gl_->ReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, bytes.data());
    std::vector<std::uint32_t> pixels(std::size_t(width) * std::size_t(height));
    for (int row = 0; row < height; ++row)
        for (int column = 0; column < width; ++column) {
            const std::uint8_t *c = &bytes[std::size_t((height - 1 - row) * width + column) * 4];
            pixels[std::size_t(row * width + column)] =
                std::uint32_t(c[0]) << 16 | std::uint32_t(c[1]) << 8 | c[2];
        }
    return pixels;
}

Mat4 projection(double left, double right, double down, double up) {
    constexpr double near_plane = 0.001;
    Mat4 m{};
    m[0] = float(2 / (right - left));
    m[5] = float(2 / (up - down));
    m[8] = float(-(right + left) / (right - left));
    m[9] = float(-(up + down) / (up - down));
    m[10] = 0.5f; // of no use but to clip what is behind the eye
    m[11] = 1;
    m[14] = float(-1.5 * near_plane);
    return m;
}

Mat4 operator*(const Mat4 &a, const Mat4 &b) {
    Mat4 m{};
    for (unsigned column = 0; column < 4; ++column)
        for (unsigned row = 0; row < 4; ++row)
            for (unsigned i = 0; i < 4; ++i)
                m[4 * column + row] += a[4 * i + row] * b[4 * column + i];
    return m;
}

} // namespace cnd
