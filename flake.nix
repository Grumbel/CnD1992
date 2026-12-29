# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later

{
  description = "Car & Driver (1992) port";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      eachSystem = f: nixpkgs.lib.genAttrs systems
        (system: f nixpkgs.legacyPackages.${system});
      # SteamVR's runtime finds these only by name.
      vrLibraries = pkgs: [ pkgs.libuuid pkgs.libglvnd pkgs.vulkan-loader ];
    in {
      packages = eachSystem (pkgs: rec {
        default = carndriver;
        carndriver = pkgs.stdenv.mkDerivation {
          pname = "carndriver";
          version = "0.1.0";
          src = pkgs.lib.fileset.toSource {
            root = ./.;
            fileset = pkgs.lib.fileset.unions [
              ./CMakeLists.txt
              ./src
              ./tests
              ./third_party
            ];
          };
          nativeBuildInputs = [ pkgs.cmake pkgs.pkg-config ];
          buildInputs = [ pkgs.sdl3 pkgs.openxr-loader ];
          postFixup = ''
            patchelf --add-rpath ${pkgs.lib.makeLibraryPath (vrLibraries pkgs)} \
              "$out/bin/carndriver"
          '';
          doCheck = true;
          meta = {
            description = "Runs Car & Driver (1992) natively";
            mainProgram = "carndriver";
          };
        };
        # Game files stay outside the Nix store.
        carndriver-dosbox = pkgs.writeShellApplication {
          name = "carndriver-dosbox";
          runtimeInputs = [ pkgs.dosbox-x pkgs.coreutils pkgs.findutils ];
          text = builtins.readFile ./tools/carndriver-dosbox.sh;
          meta.description = "Run Car & Driver in DOSBox-X";
        };
      });

      checks = eachSystem (pkgs: {
        inherit (self.packages.${pkgs.stdenv.hostPlatform.system}) carndriver carndriver-dosbox;
      });

      devShells = eachSystem (pkgs: {
        default = pkgs.mkShell {
          inputsFrom = [ self.packages.${pkgs.stdenv.hostPlatform.system}.carndriver ];
          # Unicorn is only for comparing the interpreter with it.
          packages = [
            pkgs.unicorn
            pkgs.nasm
            pkgs.dosbox-x
            (pkgs.python3.withPackages (p: [ p.capstone p.numpy p.pillow ]))
          ];
          shellHook = ''
            export LD_LIBRARY_PATH=${pkgs.lib.makeLibraryPath (vrLibraries pkgs)}''${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
          '';
        };
      });
    };
}
