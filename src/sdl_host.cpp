// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "sdl_host.hpp"
#include "gl_view.hpp"
#include "machine.hpp"
#include "scene.hpp"
#include "vr_view.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <exception>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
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

// Triggers report 0..32767. Drop tiny resting noise and rescale the rest.
double trigger(Sint16 value) {
    constexpr double dead = 500 / 32767.0;
    const double x = std::clamp(value / 32767.0, 0.0, 1.0);
    return x <= dead ? 0 : (x - dead) / (1 - dead);
}

SDL_Scancode gamepad_key(SDL_GamepadButton button) {
    switch (button) {
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
        return SDL_SCANCODE_A; // shift up
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        return SDL_SCANCODE_Z; // shift down
    case SDL_GAMEPAD_BUTTON_SOUTH:
        return SDL_SCANCODE_RETURN; // confirm / restart event
    case SDL_GAMEPAD_BUTTON_EAST:
        return SDL_SCANCODE_ESCAPE; // views menu / back
    case SDL_GAMEPAD_BUTTON_WEST:
        return SDL_SCANCODE_R; // instant replay
    case SDL_GAMEPAD_BUTTON_START:
        return SDL_SCANCODE_P; // pause
    case SDL_GAMEPAD_BUTTON_BACK:
        return SDL_SCANCODE_L; // full screen view toggle
    case SDL_GAMEPAD_BUTTON_LEFT_STICK:
        return SDL_SCANCODE_Q; // end offroad
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        return SDL_SCANCODE_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        return SDL_SCANCODE_DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        return SDL_SCANCODE_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        return SDL_SCANCODE_RIGHT;
    default:
        return SDL_SCANCODE_UNKNOWN;
    }
}

constexpr std::array<SDL_Scancode, 5> view_cycle{SDL_SCANCODE_F3, SDL_SCANCODE_F7, SDL_SCANCODE_F8,
                                                   SDL_SCANCODE_F5, SDL_SCANCODE_F1};

constexpr int sample_rate = 48000, frame_bytes = 4;
} // namespace

struct SdlHost::Impl {
    SDL_Window *window = nullptr;
    SDL_GLContext context = nullptr;
    std::unique_ptr<GlView> view;
    SDL_AudioStream *audio = nullptr;
    SDL_Gamepad *gamepad = nullptr;
    SDL_Joystick *joystick = nullptr;
    std::string joystick_name;
    std::set<std::uint16_t> held;
    std::map<SDL_GamepadButton, std::uint16_t> gamepad_held;
    std::size_t view_index = 0;
    bool fullscreen = false, square = false;

    void release_gamepad(Machine &machine) {
        for (const auto &[_, code] : gamepad_held)
            machine.key(code, false);
        gamepad_held.clear();
    }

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
    void draw(const Picture &picture);
    Picture take(Machine &machine, std::shared_ptr<const Scene> scene) const;

    // The headset wants pictures at its own pace, and waiting for it would hold up the
    // machine. While the thread runs, OpenGL belongs to it.
    std::unique_ptr<VrHeadset> headset;
    bool simulated = false;
    std::jthread thread;
    mutable std::mutex mutex; // of the following
    std::shared_ptr<const Picture> newest;
    std::optional<HeadLook> look;
    std::exception_ptr failure;

    bool draw_headset(const Picture &picture) {
        std::array<EyeView, 2> eyes;
        if (!headset->begin(eyes)) {
            const std::scoped_lock lock(mutex);
            if (!headset->paced())
                look.reset();
            return false;
        }
        {
            const std::scoped_lock lock(mutex);
            look = look_of(eyes);
        }
        draw_for_eyes(*view, *headset, eyes, picture);
        headset->end();
        headset->mirror(picture.width, picture.height);
        return true;
    }
    void run_headset(const std::stop_token &stop) {
        using Clock = std::chrono::steady_clock;
        try {
            checked(SDL_GL_MakeCurrent(window, context));
            const auto start = Clock::now();
            unsigned pictures = 0;
            while (!stop.stop_requested()) {
                std::shared_ptr<const Picture> picture;
                {
                    const std::scoped_lock lock(mutex);
                    picture = newest;
                }
                const bool shown = draw_headset(*picture);
                pictures += shown;
                if (!shown)
                    draw(*picture);
                checked(SDL_GL_SwapWindow(window));
                if (!headset->paced())
                    std::this_thread::sleep_for(std::chrono::milliseconds(11));
            }
            const std::chrono::duration<double> time = Clock::now() - start;
            SDL_Log("Headset: %.1f pictures per second", pictures / time.count());
        } catch (...) {
            const std::scoped_lock lock(mutex);
            failure = std::current_exception();
        }
        SDL_GL_MakeCurrent(window, nullptr);
    }

    void choose_joystick() {
        SDL_CloseGamepad(gamepad);
        gamepad = nullptr;
        SDL_CloseJoystick(joystick);
        joystick = nullptr;
        if (joystick_name == "none")
            return;
        int count = 0;
        SDL_JoystickID *ids = SDL_GetJoysticks(&count);
        // Some keyboards also register as joysticks, so gamepads come first.
        for (const bool want_gamepad : {true, false})
            for (int i = 0; i < count && !gamepad && !joystick; ++i) {
                const char *name = SDL_GetJoystickNameForID(ids[i]);
                const bool is_gamepad = SDL_IsGamepad(ids[i]);
                if (joystick_name.empty() ? is_gamepad != want_gamepad
                                          : !name || !SDL_strcasestr(name, joystick_name.c_str()))
                    continue;
                if (is_gamepad) {
                    gamepad = SDL_OpenGamepad(ids[i]);
                    continue;
                }
                joystick = SDL_OpenJoystick(ids[i]);
                if (joystick && SDL_GetNumJoystickAxes(joystick) < 2) {
                    SDL_CloseJoystick(joystick);
                    joystick = nullptr;
                }
            }
        SDL_free(ids);
        if (gamepad)
            SDL_Log("Gamepad: %s", SDL_GetGamepadName(gamepad));
        else if (joystick)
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

    void stop_thread() { // and take OpenGL back
        if (!thread.joinable())
            return;
        thread.request_stop();
        thread.join();
        SDL_GL_MakeCurrent(window, context);
    }
    ~Impl() {
        stop_thread();
        SDL_CloseGamepad(gamepad);
        SDL_CloseJoystick(joystick);
        SDL_DestroyAudioStream(audio);
        headset.reset();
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
    s.simulated = options.simulated_head.has_value();
    if (options.vr && !s.simulated)
        VrHeadset::prepare_video();
    checked(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD));
    s.square = options.square_pixels;
    s.joystick_name = options.joystick;
    s.fullscreen = options.fullscreen;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    const int width = options.width ? options.width
                      : s.simulated ? 1440
                                    : 960,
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
    if (options.vr) {
        s.headset = std::make_unique<VrHeadset>(
            [](const char *name) -> GlProc { return SDL_GL_GetProcAddress(name); },
            options.simulated_head);
        SDL_Log("Headset: %s", s.headset->description().c_str());
        std::array<EyeView, 2> eyes;
        if (s.simulated && s.headset->begin(eyes)) // stays as it is
            s.look = look_of(eyes);
    }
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
    if (s.headset) {
        const std::scoped_lock lock(s.mutex);
        if (s.failure)
            std::rethrow_exception(s.failure);
        if (s.headset->exit_requested())
            return false;
    }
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
            if (s.headset && event.key.scancode == SDL_SCANCODE_R &&
                (event.key.mod & SDL_KMOD_CTRL)) {
                s.headset->recenter();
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
            s.release_gamepad(machine);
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
        case SDL_EVENT_GAMEPAD_ADDED:
        case SDL_EVENT_JOYSTICK_ADDED:
            if (!s.gamepad && !s.joystick)
                s.choose_joystick();
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            if (s.gamepad && SDL_GetGamepadID(s.gamepad) == event.gdevice.which) {
                s.release_gamepad(machine);
                s.choose_joystick();
            }
            break;
        case SDL_EVENT_JOYSTICK_REMOVED:
            if (s.joystick && SDL_GetJoystickID(s.joystick) == event.jdevice.which)
                s.choose_joystick();
            else if (s.gamepad && SDL_GetGamepadID(s.gamepad) == event.jdevice.which) {
                s.release_gamepad(machine);
                s.choose_joystick();
            }
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            if (s.gamepad && event.gbutton.which == SDL_GetGamepadID(s.gamepad)) {
                const auto button = SDL_GamepadButton(event.gbutton.button);
                SDL_Scancode key = gamepad_key(button);
                if (button == SDL_GAMEPAD_BUTTON_NORTH) {
                    key = view_cycle[s.view_index];
                    s.view_index = (s.view_index + 1) % view_cycle.size();
                }
                if (const auto code = scancode(key); code && !s.gamepad_held.contains(button)) {
                    machine.key(code, true);
                    s.gamepad_held[button] = code;
                }
            }
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            if (s.gamepad && event.gbutton.which == SDL_GetGamepadID(s.gamepad)) {
                const auto button = SDL_GamepadButton(event.gbutton.button);
                if (const auto it = s.gamepad_held.find(button); it != s.gamepad_held.end()) {
                    machine.key(it->second, false);
                    s.gamepad_held.erase(it);
                }
            }
            break;
        }
    }
    machine.joystick = {};
    if (s.gamepad) {
        const double steer = thumbstick(SDL_GetGamepadAxis(s.gamepad, SDL_GAMEPAD_AXIS_LEFTX));
        const double gas = trigger(SDL_GetGamepadAxis(s.gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
        const double brake = trigger(SDL_GetGamepadAxis(s.gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
        // Buttons are sent as key events above so they work without calibration.
        machine.joystick = {steer, -(gas - brake), gas, brake, {false, false}, true, true};
    } else if (s.joystick) {
        machine.joystick = {
            thumbstick(SDL_GetJoystickAxis(s.joystick, 0)),
            thumbstick(SDL_GetJoystickAxis(s.joystick, 1)),
            0,
            0,
            {SDL_GetJoystickButton(s.joystick, 0), SDL_GetJoystickButton(s.joystick, 1)},
            true,
            false};
    }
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

std::optional<HeadLook> SdlHost::head() const {
    const std::scoped_lock lock(impl_->mutex);
    return impl_->look;
}

Picture SdlHost::Impl::take(Machine &machine, std::shared_ptr<const Scene> scene) const {
    Picture p;
    SDL_GetWindowSizeInPixels(window, &p.width, &p.height);
    const auto pixels = machine.pixels();
    p.pixels.assign(pixels.begin(), pixels.end());
    p.columns = machine.width();
    p.rows = machine.height();
    p.scene = std::move(scene);
    if (p.scene) {
        for (unsigned i = 0; i < 256; ++i) {
            const auto c = machine.vga().dac(std::uint8_t(machine.vga().dac_index(i)));
            for (unsigned k = 0; k < 3; ++k)
                p.palette[i][k] = std::uint8_t(c[k] << 2 | c[k] >> 4);
        }
        p.hole = machine.vga().marks();
    }
    return p;
}

void SdlHost::Impl::draw(const Picture &p) {
    if (p.width < 1 || p.height < 1)
        return;
    const GlRectangle r = picture(p.width, p.height);
    view->clear({0, 0, p.width, p.height});
    if (p.scene) {
        view->palette(p.palette);
        draw(*p.scene, r, p.width);
    }
    view->draw_picture(r, p.pixels, p.hole, p.columns, p.rows);
}

void SdlHost::draw(Machine &machine, std::shared_ptr<const Scene> scene) {
    auto &s = *impl_;
    s.stop_thread(); // present() starts it again
    const Picture picture = s.take(machine, std::move(scene));
    if (!s.headset || !s.draw_headset(picture))
        s.draw(picture);
}

void SdlHost::present(Machine &machine, std::shared_ptr<const Scene> scene) {
    auto &s = *impl_;
    if (s.headset) {
        auto picture = std::make_shared<const Picture>(s.take(machine, std::move(scene)));
        {
            const std::scoped_lock lock(s.mutex);
            s.newest = std::move(picture);
        }
        if (!s.thread.joinable()) {
            checked(SDL_GL_MakeCurrent(s.window, nullptr));
            s.thread = std::jthread([&s](const std::stop_token &stop) { s.run_headset(stop); });
        }
        return;
    }
    draw(machine, std::move(scene));
    checked(SDL_GL_SwapWindow(s.window));
}

std::vector<std::uint32_t> SdlHost::pixels(int &width, int &height) {
    SDL_GetWindowSizeInPixels(impl_->window, &width, &height);
    return impl_->view->read_pixels(width, height);
}

} // namespace cnd
