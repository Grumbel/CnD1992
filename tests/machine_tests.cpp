// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Runs small hand-assembled COM programs. No game data is involved.
#include "machine.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <unistd.h>

namespace fs = std::filesystem;
namespace {

using Bytes = std::vector<std::uint8_t>;
int failures = 0;

void expect(bool ok, const std::string &what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}

struct Sandbox {
    fs::path root, game, state;
    Sandbox() {
        std::string name = (fs::temp_directory_path() / "cnd-test-XXXXXX").string();
        if (!::mkdtemp(name.data()))
            throw std::runtime_error("mkdtemp failed");
        root = name;
        game = root / "game";
        state = root / "state";
        fs::create_directories(game / "RECS");
    }
    ~Sandbox() { fs::remove_all(root); }
    void file(const std::string &name, const Bytes &data) {
        std::ofstream(game / name, std::ios::binary)
            .write(reinterpret_cast<const char *>(data.data()), std::streamsize(data.size()));
    }
};

// Runs a program for up to a second and returns its exit code, or -1.
int run(Sandbox &box, const Bytes &code) {
    box.file("T.COM", code);
    cnd::Drive drive(box.game, box.state);
    cnd::Machine machine(drive, {});
    machine.start("T.COM", "");
    machine.run_until(1000000);
    return machine.exited() ? int(machine.exit_code()) : -1;
}

void exit_code() {
    Sandbox box;
    expect(run(box, {0xb8, 0x2a, 0x4c, 0xcd, 0x21}) == 0x2a, "exit code");
}

void timer_hook() {
    Sandbox box;
    // Hooks INT 1Ch with "inc byte cs:[200h]; iret" and waits for five of them.
    expect(run(box, {0xba, 0x12, 0x01, 0xb8, 0x1c, 0x25, 0xcd, 0x21, // mov dx,112h; int 21h
                     0x80, 0x3e, 0x00, 0x02, 0x05, 0x72, 0xf9,       // cmp byte [200h],5; jb
                     0xeb, 0x07, 0x90,                               // jmp 118h
                     0x2e, 0xfe, 0x06, 0x00, 0x02, 0xcf,             // handler
                     0xb8, 0x07, 0x4c, 0xcd, 0x21}) == 7,
           "user timer");
}

void expanded_memory() {
    Sandbox box;
    // Allocates two pages, shows the second in two windows, and reads through one
    // what was written through the other.
    expect(run(box, {0xb4, 0x43, 0xbb, 0x02, 0x00, 0xcd, 0x67,       // allocate
                     0xb8, 0x00, 0x44, 0xbb, 0x01, 0x00, 0xcd, 0x67, // map 1 to 0
                     0xb8, 0x03, 0x44, 0xbb, 0x01, 0x00, 0xcd, 0x67, // map 1 to 3
                     0xb8, 0x00, 0xe0, 0x8e, 0xd8, 0xc6, 0x06, 0x34, 0x12, 0x5a, // E000:1234
                     0xb8, 0x00, 0xec, 0x8e, 0xd8, 0xa0, 0x34, 0x12, // AL = EC00:1234
                     0xb4, 0x4c, 0xcd, 0x21}) == 0x5a,
           "a page in two windows");
}

void files() {
    Sandbox box;
    box.file("RECS/A.R01", {1, 2, 3});
    cnd::Drive drive(box.game, box.state);
    expect(drive.exists("recs\\a.r01") && drive.exists("C:\\CARDRIVE\\RECS\\A.R01"), "names");
    const int fd = drive.open("RECS\\A.R01", 2);
    const std::uint8_t nine = 9;
    expect(::write(fd, &nine, 1) == 1, "write");
    ::close(fd);
    expect(drive.load("RECS\\A.R01") == Bytes{9, 2, 3}, "the copy hides the original");
    expect(cnd::Drive(box.game, {}).load("RECS\\A.R01") == Bytes{1, 2, 3}, "the original stays");
    expect(drive.list("RECS\\*.R01").size() == 1, "one file of two copies");
}

void unchained() {
    cnd::Vga vga;
    vga.set_mode(0x13);
    expect(vga.width() == 320 && vga.height() == 200, "mode 13h");
    const auto out = [&](std::uint16_t port, unsigned index, unsigned value) {
        vga.out(port, std::uint8_t(index)), vga.out(std::uint16_t(port + 1), std::uint8_t(value));
    };
    out(0x3c4, 4, 6);
    out(0x3d4, 9, 0x40);
    expect(vga.height() == 400, "each line once");
    out(0x3c4, 2, 4);
    vga.write(80, 7);
    expect(vga.indices()[320 + 2] == 7, "one plane");
    vga.marking(true);
    vga.write(80, 7);
    vga.marking(false);
    vga.write(81, 7);
    expect(vga.marks()[320 + 2] == 1 && vga.marks()[320 + 6] == 0, "marks of the 3D view");
    out(0x3ce, 5, 1); // copies what was read last
    vga.read(80);
    vga.write(82, 0);
    expect(vga.marks()[320 + 10] == 1, "marks go along with a copy");
}

} // namespace

int main() {
    for (auto test : {exit_code, timer_hook, expanded_memory, files, unchained})
        try {
            test();
        } catch (const std::exception &error) {
            expect(false, std::string("exception: ") + error.what());
        }
    if (!failures)
        std::cout << "all machine tests passed\n";
    return failures ? 1 : 0;
}
