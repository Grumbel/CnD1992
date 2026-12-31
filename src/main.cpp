// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "analog_input.hpp"
#include "governor.hpp"
#include "machine.hpp"
#include "png.hpp"
#ifdef CND_SDL
#include "scene_capture.hpp"
#include "sdl_host.hpp"
#endif
#include "vr_headset.hpp"
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;
namespace {

constexpr const char *usage = R"(Usage: carndriver [OPTION]... GAME_DIRECTORY

Run the original Car & Driver (1992) on an emulated CPU, with DOS, the BIOS
and the PC hardware replaced by SDL3. GAME_DIRECTORY contains C&D.EXE and is
never changed.

  --program FILE        program to start (default C&D.EXE)
  --args TEXT           its command line (default "-a", AdLib sound)
  --cycles N            instructions per millisecond (default 20000, with
                        --vr 60000 for smooth motion); fewer while the
                        computer is too slow
  --state-dir DIR       where the game's own writes go
                        (default $XDG_STATE_HOME/carndriver)
  --window-size WxH     size of the window at the start
  --fullscreen          start in full screen (Alt+Enter toggles)
  --square-pixels       do not stretch 320x200 to 4:3
  --original            the 3D view as the game drew it, not with OpenGL
  --vr                  on a headset, through OpenXR; Ctrl+R makes the place and
                        direction of the head those of the seat
  --mute                no sound
  --joystick NAME       use the first joystick whose name contains NAME, or
                        "none" (default: a gamepad, else the first joystick)

Diagnostics:
  --headless            no window; run as fast as possible, fixed clock
  --run-ms N            stop after N emulated milliseconds
  --key MS:KEY[:HOLD]   press KEY at MS for HOLD milliseconds (default 100)
  --screenshot MS:FILE  write a PNG of the original's picture
  --view MS:FILE        write a PNG of what the window shows; also with --headless
  --vr-head YAW,PITCH,ROLL[,MM[,FOV]]
                        --vr without a headset: both eyes side by side, the
                        head turned right, up and clockwise in degrees, the
                        eyes MM apart (64) with FOV degrees of view (90)
  --dump MS:FILE        write the program's memory at MS, or earlier when the
                        program fails
  --wav FILE            record the sound output
  --trace               log DOS calls to stderr
  --help
)";

struct Options {
    fs::path game, state;
    std::string program = "C&D.EXE", arguments = " -a", wav, joystick;
    unsigned cycles = 0; // 0: the default
    std::uint64_t run_ms = 0;
    int width = 0, height = 0; // of the window
    bool headless = false, original = false, trace = false, fullscreen = false, square = false,
         mute = false, vr = false;
    std::optional<cnd::SimulatedHead> simulated_head;
    std::multimap<std::uint64_t, std::pair<std::uint16_t, bool>> keys; // by microsecond
    std::multimap<std::uint64_t, std::string> screenshots, views, dumps;
};

struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::uint64_t number(std::string_view text) {
    std::uint64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value > 1000000000)
        throw UsageError("not a valid number: '" + std::string(text) + "'");
    return value;
}

std::pair<std::uint64_t, std::string> timed(std::string_view text) {
    const auto colon = text.find(':');
    if (colon == text.npos || colon + 1 == text.size())
        throw UsageError("expected MS:VALUE, got '" + std::string(text) + "'");
    return {number(text.substr(0, colon)) * 1000, std::string(text.substr(colon + 1))};
}

cnd::SimulatedHead head(const std::string &text) {
    cnd::SimulatedHead h;
    double *const values[]{&h.yaw, &h.pitch, &h.roll, &h.eye_distance, &h.field};
    std::size_t count = 0;
    std::istringstream in(text);
    for (std::string part; std::getline(in, part, ',');) {
        double value = 0;
        const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), value);
        if (count == 5 || error != std::errc{} || end != part.data() + part.size() ||
            !(std::abs(value) <= 360))
            throw UsageError("not a valid head: '" + text + "'");
        *values[count++] = value;
    }
    if (count < 3 || h.eye_distance < 0 || h.field < 10 || h.field > 150)
        throw UsageError("not a valid head: '" + text + "'");
    return h;
}

void add_key(Options &options, std::uint64_t at, std::string_view name, std::uint64_t hold_us) {
    const auto code = cnd::key_by_name(name);
    if (!code)
        throw UsageError("unknown key: '" + std::string(name) + "'");
    options.keys.emplace(at, std::pair(*code, true));
    options.keys.emplace(at + hold_us, std::pair(*code, false));
}

Options parse(int argc, char **argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        auto value = [&]() -> std::string {
            if (++i >= argc)
                throw UsageError(std::string(arg) + " needs a value");
            return argv[i];
        };
        if (arg == "--program")
            options.program = value();
        else if (arg == "--args")
            options.arguments = " " + value();
        else if (arg == "--cycles") {
            options.cycles = unsigned(number(value()));
            if (options.cycles < 100 || options.cycles > 1000000)
                throw UsageError("--cycles must be between 100 and 1000000");
        } else if (arg == "--state-dir")
            options.state = value();
        else if (arg == "--window-size") {
            const std::string size(value());
            const auto x = size.find('x');
            if (x == size.npos)
                throw UsageError("expected WIDTHxHEIGHT, got '" + size + "'");
            const auto width = number(std::string_view(size).substr(0, x)),
                       height = number(std::string_view(size).substr(x + 1));
            if (width < 64 || height < 64 || width > 16384 || height > 16384)
                throw UsageError("the window cannot be " + size);
            options.width = int(width);
            options.height = int(height);
        } else if (arg == "--fullscreen")
            options.fullscreen = true;
        else if (arg == "--square-pixels")
            options.square = true;
        else if (arg == "--original")
            options.original = true;
        else if (arg == "--vr")
            options.vr = true;
        else if (arg == "--vr-head") {
            options.simulated_head = head(value());
            options.vr = true;
        } else if (arg == "--mute")
            options.mute = true;
        else if (arg == "--joystick")
            options.joystick = value();
        else if (arg == "--headless")
            options.headless = true;
        else if (arg == "--run-ms")
            options.run_ms = number(value());
        else if (arg == "--key") {
            auto [at, name] = timed(value());
            std::uint64_t hold = 100;
            if (const auto colon = name.find(':', 1); colon != name.npos) {
                hold = number(std::string_view(name).substr(colon + 1));
                name.resize(colon);
            }
            add_key(options, at, name, hold * 1000);
        } else if (arg == "--screenshot")
            options.screenshots.insert(timed(value()));
        else if (arg == "--view")
            options.views.insert(timed(value()));
        else if (arg == "--dump")
            options.dumps.insert(timed(value()));
        else if (arg == "--wav")
            options.wav = value();
        else if (arg == "--trace")
            options.trace = true;
        else if (arg.starts_with("-"))
            throw UsageError("unknown option: " + std::string(arg));
        else if (options.game.empty())
            options.game = arg;
        else
            throw UsageError("more than one game directory");
    }
    if (options.game.empty())
        throw UsageError("missing GAME_DIRECTORY");
    if (options.headless && !options.run_ms)
        throw UsageError("--headless needs --run-ms");
    if (options.vr && options.original)
        throw UsageError("--vr and --original exclude each other");
    if (options.vr && options.headless && !options.simulated_head)
        throw UsageError("--headless needs --vr-head in place of --vr");
    if (!options.cycles)
        options.cycles = options.vr ? 60000 : 20000;
    if (options.state.empty()) {
        if (const char *xdg = std::getenv("XDG_STATE_HOME"); xdg && *xdg)
            options.state = fs::path(xdg) / "carndriver";
        else if (const char *home = std::getenv("HOME"); home && *home)
            options.state = fs::path(home) / ".local/state/carndriver";
        else
            throw UsageError("HOME is not set; use --state-dir");
    }
    return options;
}

void write_file(const std::string &path, std::span<const std::uint8_t> data) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(data.data()), std::streamsize(data.size()));
    if (!out.flush())
        throw std::runtime_error("cannot write " + path);
}

void write_wav(const std::string &path, std::span<const std::int16_t> samples) {
    std::vector<std::uint8_t> out;
    auto text = [&](std::string_view s) { out.insert(out.end(), s.begin(), s.end()); };
    auto put = [&](std::uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i)
            out.push_back(std::uint8_t(value >> (8 * i)));
    };
    const auto size = std::uint32_t(samples.size() * 2);
    text("RIFF"), put(size + 36, 4), text("WAVEfmt "), put(16, 4), put(1, 2), put(2, 2);
    put(48000, 4), put(48000 * 4, 4), put(4, 2), put(16, 2), text("data"), put(size, 4);
    for (auto sample : samples)
        put(std::uint16_t(sample), 2);
    write_file(path, out);
}

int run(Options options) {
    cnd::Drive drive(options.game, options.state);
    cnd::Machine::Config config;
    config.cycles_per_ms = options.cycles;
    config.trace = options.trace;
    if (options.headless) {
        std::tm noon{};
        noon.tm_year = 92;
        noon.tm_mon = 11;
        noon.tm_mday = 1;
        noon.tm_hour = 12;
        noon.tm_isdst = -1;
        config.start_time = std::mktime(&noon);
    } else
        config.start_time = std::time(nullptr);
    cnd::Machine machine(drive, config);
    cnd::AnalogInput analog(machine);
#ifdef CND_SDL
    std::unique_ptr<cnd::SdlHost> host;
    std::unique_ptr<cnd::SceneCapture> capture;
    if (!options.headless || !options.views.empty())
        host = std::make_unique<cnd::SdlHost>(cnd::HostOptions{
            options.fullscreen, options.mute || options.headless, options.square, options.headless,
            options.width, options.height, options.joystick, options.vr, options.simulated_head});
    if (host && !options.original)
        capture = std::make_unique<cnd::SceneCapture>(machine);
#else
    if (!options.headless || !options.views.empty())
        throw std::runtime_error(
            "built without SDL3; only --headless is available, without --view");
#endif
    machine.start(options.program, options.arguments);

    std::vector<std::int16_t> recording;
    using Clock = std::chrono::steady_clock;
    auto origin = Clock::now();
    // The machine's clock is coarser than a microsecond and may stop one short.
    const std::uint64_t end = options.run_ms ? options.run_ms * 1000 - 1 : ~0ull;
    std::uint64_t frame = 0;
#ifdef CND_SDL
    cnd::Governor governor(options.cycles);
#endif
    while (!machine.exited() && machine.now_us() + 1 < end) {
#ifdef CND_SDL
        const auto begin = Clock::now();
        if (host && !options.headless && !host->poll(machine))
            break;
        analog.update();
        std::shared_ptr<const cnd::Scene> scene;
        if (capture) {
            capture->update();
            capture->widen = host->widen();
            capture->head = host->head();
            scene = capture->shown();
        }
#endif
        const auto now = machine.now_us();
        while (!options.keys.empty() && options.keys.begin()->first <= now) {
            const auto [code, down] = options.keys.begin()->second;
            machine.key(code, down);
            options.keys.erase(options.keys.begin());
        }
        for (auto &[at, path] : options.screenshots)
            if (at <= now && !path.empty()) {
                write_file(path, cnd::encode_png(unsigned(machine.width()),
                                                 unsigned(machine.height()), machine.pixels()));
                path.clear();
            }
#ifdef CND_SDL
        for (auto &[at, path] : options.views)
            if (at <= now && !path.empty()) {
                host->draw(machine, scene);
                int width = 0, height = 0;
                const auto image = host->pixels(width, height);
                write_file(path, cnd::encode_png(unsigned(width), unsigned(height), image));
                path.clear();
            }
#endif
        for (auto &[at, path] : options.dumps)
            if (at <= now && !path.empty()) {
                write_file(path, machine.memory());
                std::cerr << "dump " << path << ": " << machine.describe_cpu() << '\n';
                path.clear();
            }

        // Stop where the display ends and vertical blanking begins. That
        // is when a frame is complete for guests that draw in the blank.
        const auto target = ++frame * cnd::Vga::frame_us + cnd::Vga::frame_us * 400 / 449;
        try {
            machine.run_until(std::min<std::uint64_t>(target, end));
        } catch (const std::exception &) {
            for (const auto &[at, path] : options.dumps) // of the state it failed in
                if (!path.empty())
                    write_file(path, machine.memory());
            throw;
        }
        const auto audio = machine.take_audio();
        if (!options.wav.empty())
            recording.insert(recording.end(), audio.begin(), audio.end());
#ifdef CND_SDL
        if (host && !options.headless) {
            host->play(audio);
            if (capture)
                scene = capture->shown();
            host->present(machine, scene);
            const auto due = origin + std::chrono::microseconds(machine.now_us());
            const std::chrono::duration<double, std::micro> busy = Clock::now() - begin;
            machine.speed(governor.update(busy.count() / cnd::Vga::frame_us));
            if (Clock::now() < due)
                std::this_thread::sleep_until(due);
            else if (Clock::now() - due > std::chrono::milliseconds(200))
                origin = Clock::now() - std::chrono::microseconds(machine.now_us());
        }
#endif
    }
    if (!options.wav.empty())
        write_wav(options.wav, recording);
    if (options.headless) {
        const double wall = std::chrono::duration<double>(Clock::now() - origin).count();
        std::cerr << "ran " << double(machine.now_us()) / 1e6 << " s in " << wall << " s, "
                  << machine.width() << 'x' << machine.height() << ", " << machine.describe_cpu()
                  << '\n';
    }
    return machine.exited() ? int(machine.exit_code()) : 0;
}

} // namespace

int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i)
        if (std::string_view(argv[i]) == "--help") {
            std::cout << usage;
            return 0;
        }
    try {
        return run(parse(argc, argv));
    } catch (const UsageError &error) {
        std::cerr << "carndriver: " << error.what() << "\nTry --help.\n";
        return 2;
    } catch (const std::exception &error) {
        std::cerr << "carndriver: " << error.what() << '\n';
        return 1;
    }
}
