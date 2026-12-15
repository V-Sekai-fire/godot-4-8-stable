{
  description = "Godot 4.8 with the V-Sekai branches: a Linux editor with the unit tests, and a shell to build any branch";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs =
    { self, nixpkgs }:
    let
      system = "x86_64-linux";
      pkgs = import nixpkgs { inherit system; };
      lib = pkgs.lib;
      version = "0.0.0-${self.shortRev or "dirty"}";

      sconsTools = [
        pkgs.scons
        pkgs.python3
        # SConstruct asks pkg-config about every platform while it reads the build files.
        pkgs.pkg-config
        # Wayland's protocol headers are generated at build time; without the scanner the build drops Wayland.
        pkgs.wayland-scanner
      ];

      # The editor with the doctest suite compiled in. X11, Wayland, audio and the GPU drivers are loaded at
      # run time (use_sowrap), so the build needs no system libraries and the tests run headless.
      editorFlags = [
        "platform=linuxbsd"
        "target=editor"
        "tests=yes"
      ];
      editorBinary = "bin/godot.linuxbsd.editor.x86_64";

      linuxEditor = pkgs.stdenv.mkDerivation {
        pname = "godot.linuxbsd.editor.x86_64";
        inherit version;
        src = self;
        nativeBuildInputs = sconsTools;
        enableParallelBuilding = true;
        dontStrip = true;
        # SCons gives the compiler a clean environment, and the Nix compiler wrapper reads NIX_*.
        buildPhase = ''
          runHook preBuild
          scons -j"$NIX_BUILD_CORES" ${lib.escapeShellArgs editorFlags} \
            import_env_vars="$(env | grep -o '^NIX_[A-Za-z0-9_]*' | paste -sd, -)"
          runHook postBuild
        '';
        installPhase = ''
          runHook preInstall
          install -Dm755 ${editorBinary} "$out/bin/godot"
          {
            echo "source tree: ${self.rev or "dirty"}"
            echo "scons flags: ${lib.concatStringsSep " " editorFlags}"
            echo "nixpkgs: ${nixpkgs.rev or "unknown"}"
          } > "$out/build-info.txt"
          runHook postInstall
        '';
      };

      # The doctest suite, run from the source root: outside it doctest reports "Test data not found".
      unitTests = pkgs.runCommand "godot-unit-tests" { } ''
        cp -r ${self} src
        chmod -R u+w src
        cd src
        export HOME="$TMPDIR"
        ${linuxEditor}/bin/godot --headless --test --force-colors 2>&1 | tee "$TMPDIR/test.log"
        status=''${PIPESTATUS[0]}
        if [ "$status" -ne 0 ]; then
          echo "error: the unit tests exited with $status" >&2
          exit "$status"
        fi
        grep -E '^\[doctest\] (test cases|assertions):' "$TMPDIR/test.log" > "$out"
      '';

      # A shell for native Linux builds of any branch (this tree or a dev/* branch checked out elsewhere):
      # `nix develop <this flake> -c godot-scons target=editor tests=yes`. godot-scons is scons with the Nix
      # compiler wrapper's NIX_* variables passed through (SCons gives the compiler a clean environment) and a
      # shared object cache, so a rebuild of any branch reuses what an earlier one compiled. The cache defaults
      # to ~/.cache/entities-godot/scons; set GODOT_SCONS_CACHE to move it, or pass cache_path= yourself.
      godotScons = pkgs.writeShellScriptBin "godot-scons" ''
        cache="''${GODOT_SCONS_CACHE:-''${XDG_CACHE_HOME:-$HOME/.cache}/entities-godot/scons}"
        mkdir -p "$cache"
        exec scons platform=linuxbsd cache_path="$cache" \
          import_env_vars="$(env | grep -o '^NIX_[A-Za-z0-9_]*' | paste -sd, -)" "$@"
      '';
      # godot-host runs a devshell-built Godot with a window: the binary uses nixpkgs' glibc, so it cannot find the
      # host's GPU driver, Wayland or X11 libraries by itself. It links every host library except glibc's own into
      # ~/.cache/entities-godot/host-libs (made once) and puts that folder on LD_LIBRARY_PATH. The host libraries
      # need an older or equal glibc, which nixpkgs' newer one provides.
      godotHost = pkgs.writeShellScriptBin "godot-host" ''
        libs="''${XDG_CACHE_HOME:-$HOME/.cache}/entities-godot/host-libs"
        if [ ! -d "$libs" ]; then
          mkdir -p "$libs.tmp"
          for f in /usr/lib64/lib*.so* /usr/lib/x86_64-linux-gnu/lib*.so*; do
            [ -e "$f" ] || continue
            case "''${f##*/}" in
              libc.so*|libm.so*|libpthread.so*|libdl.so*|librt.so*|libresolv.so*|libutil.so*|libnss_*|libanl.so*|libmvec.so*) continue ;;
              libBrokenLocale.so*|libc_malloc_debug.so*|libthread_db.so*|libnsl.so*|libcrypt.so*|libgcc_s.so*|libstdc++.so*) continue ;;
            esac
            ln -sf "$f" "$libs.tmp/"
          done
          mv "$libs.tmp" "$libs"
        fi
        LD_LIBRARY_PATH="$libs''${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" exec "$@"
      '';
    in
    {
      packages.${system} = {
        linux-editor = linuxEditor;
        default = linuxEditor;
      };

      checks.${system}.unit-tests = unitTests;

      devShells.${system}.default = pkgs.mkShell {
        packages = sconsTools ++ [
          godotScons
          godotHost
        ];
      };

      formatter.${system} = pkgs.nixfmt;
    };
}
