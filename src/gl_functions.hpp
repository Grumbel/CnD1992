// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "gl_view.hpp"
#include <cstddef>
#include <stdexcept>
#include <string>

// The few functions of OpenGL 3.3 core in use. Declaring them here keeps the build
// free of a loader library.

namespace cnd {

inline constexpr unsigned GL_TRIANGLES = 4, GL_TRIANGLE_STRIP = 5;
inline constexpr unsigned GL_COLOR_BUFFER_BIT = 0x4000, GL_SCISSOR_TEST = 0xc11;
inline constexpr unsigned GL_BLEND = 0xbe2, GL_SRC_ALPHA = 0x302, GL_ONE_MINUS_SRC_ALPHA = 0x303;
inline constexpr unsigned GL_UNSIGNED_BYTE = 0x1401, GL_FLOAT = 0x1406;
inline constexpr unsigned GL_RED = 0x1903, GL_RGBA = 0x1908, GL_R8 = 0x8229;
inline constexpr unsigned GL_ARRAY_BUFFER = 0x8892, GL_STREAM_DRAW = 0x88e0;
inline constexpr unsigned GL_FRAGMENT_SHADER = 0x8b30, GL_VERTEX_SHADER = 0x8b31;
inline constexpr unsigned GL_COMPILE_STATUS = 0x8b81, GL_LINK_STATUS = 0x8b82;
inline constexpr unsigned GL_TEXTURE_2D = 0xde1, GL_TEXTURE0 = 0x84c0, GL_NEAREST = 0x2600;
inline constexpr unsigned GL_TEXTURE_MAG_FILTER = 0x2800, GL_TEXTURE_MIN_FILTER = 0x2801;
inline constexpr unsigned GL_TEXTURE_WRAP_S = 0x2802, GL_TEXTURE_WRAP_T = 0x2803;
inline constexpr unsigned GL_CLAMP_TO_EDGE = 0x812f, GL_UNPACK_ALIGNMENT = 0xcf5;

struct GlFunctions {
#define CND_GL_FUNCTIONS(F)                                                                        \
    F(void, Viewport, int, int, int, int)                                                          \
    F(void, Scissor, int, int, int, int)                                                           \
    F(void, Enable, unsigned)                                                                      \
    F(void, Disable, unsigned)                                                                     \
    F(void, ClearColor, float, float, float, float)                                                \
    F(void, Clear, unsigned)                                                                       \
    F(unsigned, CreateShader, unsigned)                                                            \
    F(void, ShaderSource, unsigned, int, const char *const *, const int *)                         \
    F(void, CompileShader, unsigned)                                                               \
    F(void, GetShaderiv, unsigned, unsigned, int *)                                                \
    F(void, GetShaderInfoLog, unsigned, int, int *, char *)                                        \
    F(void, DeleteShader, unsigned)                                                                \
    F(unsigned, CreateProgram)                                                                     \
    F(void, AttachShader, unsigned, unsigned)                                                      \
    F(void, LinkProgram, unsigned)                                                                 \
    F(void, GetProgramiv, unsigned, unsigned, int *)                                               \
    F(void, DeleteProgram, unsigned)                                                               \
    F(void, UseProgram, unsigned)                                                                  \
    F(int, GetUniformLocation, unsigned, const char *)                                             \
    F(void, UniformMatrix4fv, int, int, unsigned char, const float *)                              \
    F(void, Uniform1i, int, int)                                                                   \
    F(void, Uniform1f, int, float)                                                                 \
    F(void, BlendFunc, unsigned, unsigned)                                                         \
    F(void, GenBuffers, int, unsigned *)                                                           \
    F(void, DeleteBuffers, int, const unsigned *)                                                  \
    F(void, BindBuffer, unsigned, unsigned)                                                        \
    F(void, BufferData, unsigned, std::ptrdiff_t, const void *, unsigned)                          \
    F(void, EnableVertexAttribArray, unsigned)                                                     \
    F(void, VertexAttribPointer, unsigned, int, unsigned, unsigned char, int, const void *)        \
    F(void, DrawArrays, unsigned, int, int)                                                        \
    F(void, GenTextures, int, unsigned *)                                                          \
    F(void, DeleteTextures, int, const unsigned *)                                                 \
    F(void, ActiveTexture, unsigned)                                                               \
    F(void, BindTexture, unsigned, unsigned)                                                       \
    F(void, TexParameteri, unsigned, unsigned, int)                                                \
    F(void, TexImage2D, unsigned, int, int, int, int, int, unsigned, unsigned, const void *)       \
    F(void, ReadPixels, int, int, int, int, unsigned, unsigned, void *)                            \
    F(void, GenVertexArrays, int, unsigned *)                                                      \
    F(void, DeleteVertexArrays, int, const unsigned *)                                             \
    F(void, BindVertexArray, unsigned)                                                             \
    F(void, Uniform2f, int, float, float)                                                          \
    F(void, PixelStorei, unsigned, int)
#define CND_GL_DECLARE(result, name, ...) result (*name)(__VA_ARGS__) = nullptr;
    CND_GL_FUNCTIONS(CND_GL_DECLARE)
#undef CND_GL_DECLARE

    explicit GlFunctions(GlLoader loader) {
#define CND_GL_LOAD(result, name, ...)                                                             \
    name = reinterpret_cast<decltype(name)>(loader("gl" #name));                                   \
    if (!name)                                                                                     \
        throw std::runtime_error("OpenGL function gl" #name " is missing");
        CND_GL_FUNCTIONS(CND_GL_LOAD)
#undef CND_GL_LOAD
    }

    unsigned compile(unsigned type, const std::string &source) {
        const unsigned shader = CreateShader(type);
        const char *text = source.c_str();
        ShaderSource(shader, 1, &text, nullptr);
        CompileShader(shader);
        int ok = 0;
        GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[1024]{};
            GetShaderInfoLog(shader, sizeof log, nullptr, log);
            throw std::runtime_error(std::string("shader: ") + log);
        }
        return shader;
    }
};

} // namespace cnd
