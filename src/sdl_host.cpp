// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "sdl_host.hpp"
#include "gl_view.hpp"
#include "machine.hpp"
#include "scene.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <stdexcept>
#include <vector>

namespace cnd {
namespace {

void checked(bool ok) {
    if (!ok)
        throw std::runtime_error(SDL_GetError());
}

// SDL scancodes are positions, which is what a PC keyboard sent.
std::uint16_t scancode(SDL_Scancode code) {
    if (code >= SDL_SCANCODE_A && code <= SDL_SCANCODE_Z) {
        constexpr std::uint8_t letters[]{0x1e, 0x30, 0x2e, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17,
                                         0x24, 0x25, 0x26, 0x32, 0x31, 0x18, 0x19, 0x10, 0x13,
                                         0x1f, 0x14, 0x16, 0x2f, 0x11, 0x2d, 0x15, 0x2c};
        return letters[code - SDL_SCANCODE_A];
    }
    if (code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_0)
        return std::uint16_t(2 + code - SDL_SCANCODE_1);
    if (code >= SDL_SCANCODE_F1 && code <= SDL_SCANCODE_F10)
        return std::uint16_t(0x3b + code - SDL_SCANCODE_F1);
    switch (code) {
    case SDL_SCANCODE_F11:
        return 0x57;
    case SDL_SCANCODE_F12:
        return 0x58;
    case SDL_SCANCODE_ESCAPE:
        return 0x01;
    case SDL_SCANCODE_MINUS:
        return 0x0c;
    case SDL_SCANCODE_EQUALS:
        return 0x0d;
    case SDL_SCANCODE_BACKSPACE:
        return 0x0e;
    case SDL_SCANCODE_TAB:
        return 0x0f;
    case SDL_SCANCODE_LEFTBRACKET:
        return 0x1a;
    case SDL_SCANCODE_RIGHTBRACKET:
        return 0x1b;
    case SDL_SCANCODE_RETURN:
        return 0x1c;
    case SDL_SCANCODE_LCTRL:
        return 0x1d;
    case SDL_SCANCODE_SEMICOLON:
        return 0x27;
    case SDL_SCANCODE_APOSTROPHE:
        return 0x28;
    case SDL_SCANCODE_GRAVE:
        return 0x29;
    case SDL_SCANCODE_LSHIFT:
        return 0x2a;
    case SDL_SCANCODE_BACKSLASH:
    case SDL_SCANCODE_NONUSHASH:
        return 0x2b;
    case SDL_SCANCODE_COMMA:
        return 0x33;
    case SDL_SCANCODE_PERIOD:
        return 0x34;
    case SDL_SCANCODE_SLASH:
        return 0x35;
    case SDL_SCANCODE_RSHIFT:
        return 0x36;
    case SDL_SCANCODE_KP_MULTIPLY:
        return 0x37;
    case SDL_SCANCODE_LALT:
        return 0x38;
    case SDL_SCANCODE_SPACE:
        return 0x39;
    case SDL_SCANCODE_CAPSLOCK:
        return 0x3a;
    case SDL_SCANCODE_NUMLOCKCLEAR:
        return 0x45;
    case SDL_SCANCODE_SCROLLLOCK:
        return 0x46;
    case SDL_SCANCODE_KP_7:
        return 0x47;
    case SDL_SCANCODE_KP_8:
        return 0x48;
    case SDL_SCANCODE_KP_9:
        return 0x49;
    case SDL_SCANCODE_KP_MINUS:
        return 0x4a;
    case SDL_SCANCODE_KP_4:
        return 0x4b;
    case SDL_SCANCODE_KP_5:
        return 0x4c;
    case SDL_SCANCODE_KP_6:
        return 0x4d;
    case SDL_SCANCODE_KP_PLUS:
        return 0x4e;
    case SDL_SCANCODE_KP_1:
        return 0x4f;
    case SDL_SCANCODE_KP_2:
        return 0x50;
    case SDL_SCANCODE_KP_3:
        return 0x51;
    case SDL_SCANCODE_KP_0:
        return 0x52;
    case SDL_SCANCODE_KP_PERIOD:
        return 0x53;
    case SDL_SCANCODE_NONUSBACKSLASH:
        return 0x56;
    case SDL_SCANCODE_KP_ENTER:
        return 0xe01c;
    case SDL_SCANCODE_RCTRL:
        return 0xe01d;
    case SDL_SCANCODE_KP_DIVIDE:
        return 0xe035;
    case SDL_SCANCODE_RALT:
        return 0xe038;
    case SDL_SCANCODE_HOME:
        return 0xe047;
    case SDL_SCANCODE_UP:
        return 0xe048;
    case SDL_SCANCODE_PAGEUP:
        return 0xe049;
    case SDL_SCANCODE_LEFT:
        return 0xe04b;
    case SDL_SCANCODE_RIGHT:
        return 0xe04d;
    case SDL_SCANCODE_END:
        return 0xe04f;
    case SDL_SCANCODE_DOWN:
        return 0xe050;
    case SDL_SCANCODE_PAGEDOWN:
        return 0xe051;
    case SDL_SCANCODE_INSERT:
        return 0xe052;
    case SDL_SCANCODE_DELETE:
        return 0xe053;
    default:
        return 0;
    }
}

// Thumbsticks do not return to the exact center. This is the dead zone that
// XInput recommends for the left stick; the rest keeps its full range.
double thumbstick(Sint16 value) {
    constexpr double dead = 7849 / 32768.0;
    const double x = value / 32768.0;
    return std::abs(x) <= dead ? 0 : std::copysign((std::abs(x) - dead) / (1 - dead), x);
}

constexpr int sample_rate = 48000, frame_bytes = 4;
} // namespace

struct SdlHost::Impl {
    SDL_Window *window = nullptr;
    SDL_GLContext context = nullptr;
    std::unique_ptr<GlView> view;
    SDL_AudioStream *audio = nullptr;
    SDL_Joystick *joystick = nullptr;
    std::string joystick_name;
    std::set<std::uint16_t> held;
    bool fullscreen = false, square = false;

    // Every mode filled the same 4:3 monitor.
    double aspect() const { return square ? 1.6 : 4.0 / 3; }
    GlRectangle picture(int width, int height) const {
        GlRectangle r;
        r.width = std::max(1, std::min(width, int(height * aspect() + 0.5)));
        r.height = std::max(1, std::min(height, int(width / aspect() + 0.5)));
        r.x = (width - r.width) / 2;
        r.y = (height - r.height) / 2;
        return r;
    }
    void draw(const Scene &scene, const GlRectangle &r, int width);

    void choose_joystick() {
        SDL_CloseJoystick(joystick);
        joystick = nullptr;
        if (joystick_name == "none")
            return;
        int count = 0;
        SDL_JoystickID *ids = SDL_GetJoysticks(&count);
        // Some keyboards also register as joysticks, so gamepads come first.
        for (const bool want_gamepad : {true, false})
            for (int i = 0; i < count && !joystick; ++i) {
                const char *name = SDL_GetJoystickNameForID(ids[i]);
                if (joystick_name.empty() ? SDL_IsGamepad(ids[i]) != want_gamepad
                                          : !name || !SDL_strcasestr(name, joystick_name.c_str()))
                    continue;
                joystick = SDL_OpenJoystick(ids[i]);
                if (joystick && SDL_GetNumJoystickAxes(joystick) < 2) {
                    SDL_CloseJoystick(joystick);
                    joystick = nullptr;
                }
            }
        SDL_free(ids);
        if (joystick)
            SDL_Log("Joystick: %s", SDL_GetJoystickName(joystick));
        else if (!joystick_name.empty())
            SDL_Log("No joystick matches '%s'", joystick_name.c_str());
    }

    // The guest runs on the system clock and the sound card on its own. Hold
    // the queue near a fixed length by resampling, too little to be heard.
    void play(std::span<const std::int16_t> samples) {
        constexpr int target = sample_rate * 60 / 1000; // frames
        const int queued = SDL_GetAudioStreamQueued(audio) / frame_bytes;
        if (queued == 0) { // starting, or the emulation fell behind
            const std::vector<std::int16_t> silence(std::size_t(target) * 2);
            SDL_PutAudioStreamData(audio, silence.data(), target * frame_bytes);
        } else if (queued > 4 * target)
            return;
        const float error = float(queued - target) / target;
        SDL_SetAudioStreamFrequencyRatio(audio, 1 + 0.005f * std::clamp(error, -1.0f, 1.0f));
        SDL_PutAudioStreamData(audio, samples.data(), int(samples.size_bytes()));
    }

    ~Impl() {
        SDL_CloseJoystick(joystick);
        SDL_DestroyAudioStream(audio);
        view.reset();
        if (context)
            SDL_GL_DestroyContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
    }
};

SdlHost::SdlHost(const HostOptions &options) : impl_(std::make_unique<Impl>()) {
    auto &s = *impl_;
    // Leave SIGINT to the OS so that Ctrl-C works whatever the guest does.
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    SDL_SetAppMetadata("Car & Driver", nullptr, nullptr);
    checked(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD));
    s.square = options.square_pixels;
    s.joystick_name = options.joystick;
    s.fullscreen = options.fullscreen;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    const int width = options.width ? options.width : 960,
              height = options.height ? options.height : 720;
    const SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                                  (options.hidden ? SDL_WINDOW_HIDDEN : 0) |
                                  (options.fullscreen ? SDL_WINDOW_FULLSCREEN : 0);
    for (const int samples : {4, 0}) { // not every driver can smooth edges
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, samples ? 1 : 0);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, samples);
        s.window = SDL_CreateWindow("Car & Driver", width, height, flags);
        s.context = s.window ? SDL_GL_CreateContext(s.window) : nullptr;
        if (s.context)
            break;
        if (s.window && samples) {
            SDL_DestroyWindow(s.window);
            s.window = nullptr;
        }
    }
    checked(s.context);
    SDL_GL_SetSwapInterval(0); // the machine's clock paces the pictures
    s.view = std::make_unique<GlView>(
        [](const char *name) -> GlProc { return SDL_GL_GetProcAddress(name); });
    if (options.mute)
        return;
    const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, sample_rate};
    if (SDL_InitSubSystem(SDL_INIT_AUDIO))
        s.audio =
            SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (s.audio)
        SDL_ResumeAudioStreamDevice(s.audio);
    else
        SDL_Log("No sound: %s", SDL_GetError());
}

SdlHost::~SdlHost() = default;

bool SdlHost::poll(Machine &machine) {
    auto &s = *impl_;
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        switch (event.type) {
        case SDL_EVENT_QUIT:
            return false;
        case SDL_EVENT_KEY_DOWN:
            if (event.key.scancode == SDL_SCANCODE_RETURN && (event.key.mod & SDL_KMOD_ALT)) {
                if (!event.key.repeat) {
                    s.fullscreen = !s.fullscreen;
                    SDL_SetWindowFullscreen(s.window, s.fullscreen);
                }
                break;
            }
            // Repeats pass through: PC keyboards repeat make codes as well.
            if (const auto code = scancode(event.key.scancode)) {
                machine.key(code, true);
                s.held.insert(code);
            }
            break;
        case SDL_EVENT_KEY_UP:
            if (const auto code = scancode(event.key.scancode); s.held.erase(code))
                machine.key(code, false);
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            for (auto code : s.held)
                machine.key(code, false);
            s.held.clear();
            break;
        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            const bool motion = event.type == SDL_EVENT_MOUSE_MOTION;
            int width = 0, height = 0;
            SDL_GetWindowSize(s.window, &width, &height);
            const GlRectangle r = s.picture(width, height);
            const float x = motion ? event.motion.x : event.button.x,
                        y = motion ? event.motion.y : event.button.y;
            machine.move_mouse((x - float(r.x)) / float(r.width),
                               (y - float(height - r.y - r.height)) / float(r.height));
            if (!motion && event.button.button <= 3) {
                constexpr unsigned index[]{0, 0, 2, 1};
                machine.mouse_button(index[event.button.button], event.button.down);
            }
            break;
        }
        case SDL_EVENT_JOYSTICK_ADDED:
            if (!s.joystick)
                s.choose_joystick();
            break;
        case SDL_EVENT_JOYSTICK_REMOVED:
            if (s.joystick && SDL_GetJoystickID(s.joystick) == event.jdevice.which)
                s.choose_joystick();
            break;
        }
    }
    machine.joystick = {};
    if (s.joystick)
        machine.joystick = {
            thumbstick(SDL_GetJoystickAxis(s.joystick, 0)),
            thumbstick(SDL_GetJoystickAxis(s.joystick, 1)),
            {SDL_GetJoystickButton(s.joystick, 0), SDL_GetJoystickButton(s.joystick, 1)},
            true};
    return true;
}

void SdlHost::play(std::span<const std::int16_t> audio) {
    if (impl_->audio && !audio.empty())
        impl_->play(audio);
}

// The original's view keeps its place and scale. One as wide as the picture goes on to
// the edges of the window.
void SdlHost::Impl::draw(const Scene &scene, const GlRectangle &r, int width) {
    for (const SceneView &part : scene.views) {
        const int left = r.x + int(std::lround(part.left * r.width)),
                  right = r.x + int(std::lround(part.right * r.width)),
                  top = r.y + r.height - int(std::lround(part.top * r.height)),
                  bottom = r.y + r.height - int(std::lround(part.bottom * r.height));
        if (right <= left || top <= bottom)
            continue;
        const bool wide = part.left <= 0 && part.right >= 1;
        const GlRectangle area{wide ? 0 : left, bottom, wide ? width : right - left, top - bottom};
        const double middle = (left + right) / 2.0, across = 2 * part.tan_side / (right - left);
        view->upload(part);
        view->draw(area,
                   projection((area.x - middle) * across, (area.x + area.width - middle) * across,
                              -part.tan_up, part.tan_up),
                   std::max(1.0f, float(r.height) / 720));
    }
}

double SdlHost::widen() const {
    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(impl_->window, &width, &height);
    return height > 0 ? std::max(1.0, double(width) / height / impl_->aspect()) : 1;
}

void SdlHost::draw(Machine &machine, const Scene *scene) {
    auto &s = *impl_;
    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(s.window, &width, &height);
    if (width < 1 || height < 1)
        return;
    const GlRectangle r = s.picture(width, height);
    s.view->clear({0, 0, width, height});
    std::vector<std::uint8_t> hole;
    if (scene) {
        std::array<std::array<std::uint8_t, 3>, 256> palette;
        for (unsigned i = 0; i < 256; ++i) {
            const auto c = machine.vga().dac(std::uint8_t(machine.vga().dac_index(i)));
            for (unsigned k = 0; k < 3; ++k)
                palette[i][k] = std::uint8_t(c[k] << 2 | c[k] >> 4);
        }
        s.view->palette(palette);
        s.draw(*scene, r, width);
        hole = machine.vga().marks();
    }
    s.view->draw_picture(r, machine.pixels(), hole, machine.width(), machine.height());
}

void SdlHost::present(Machine &machine, const Scene *scene) {
    draw(machine, scene);
    checked(SDL_GL_SwapWindow(impl_->window));
}

std::vector<std::uint32_t> SdlHost::pixels(int &width, int &height) {
    SDL_GetWindowSizeInPixels(impl_->window, &width, &height);
    return impl_->view->read_pixels(width, height);
}

} // namespace cnd
