{
  description = "Godot 4.8 CI toolchains: a shell per build lane, and a Linux editor with the unit tests";

  # Public sources only: nixpkgs from FlakeHub's public flake, binaries from cache.nixos.org and the public
  # nix-community Cachix cache. Nothing logs in to a cache of ours.
  inputs.nixpkgs.url = "https://flakehub.com/f/NixOS/nixpkgs/0.1";

  nixConfig = {
    extra-substituters = [ "https://nix-community.cachix.org" ];
    extra-trusted-public-keys = [
      "nix-community.cachix.org-1:mB9FSh9qf2dCimDSUo8Zy7bkq5CX+/rkCWyvRCYg3Fs="
    ];
  };

  outputs =
    { self, nixpkgs }:
    let
      system = "x86_64-linux";
      pkgs = import nixpkgs {
        inherit system;
        config = {
          allowUnfree = true;
          android_sdk.accept_license = true;
        };
      };
      lib = pkgs.lib;
      version = "0.0.0-${self.shortRev or "dirty"}";

      sconsTools = [
        pkgs.scons
        pkgs.python3
        # SConstruct asks pkg-config about every platform while it reads the build files.
        pkgs.pkg-config
        pkgs.git
        # Compiler cache: SCons' own cache_path keys on build signatures that a branch switch or a fresh tree
        # changes, so objects come back from sccache instead.
        pkgs.sccache
      ];
      # sccache through Godot's compiler-launcher options, its cache directory passed into SCons' environment.
      # Every machine (CI, the desks) keys objects the same way: Nix pins the compilers to the same store
      # paths, and the git working tree's root is stripped from paths, so checkouts at different places hit
      # each other's objects. Local disk is the first level; when a shared bucket is configured
      # (SCCACHE_BUCKET, SCCACHE_ENDPOINT and its keys), it is the second, and every object written goes to
      # both. A remote that cannot be reached never fails a build. The flake's builds talk to their own
      # sccache server, so its configuration is never another server's.
      sccacheSetup = ''
        export SCCACHE_DIR="''${SCCACHE_DIR:-''${XDG_CACHE_HOME:-$HOME/.cache}/sccache}"
        export SCCACHE_CACHE_SIZE="''${SCCACHE_CACHE_SIZE:-50G}"
        export SCCACHE_BASEDIRS_GIT_ROOT=1
        export SCCACHE_MULTILEVEL_WRITE_ERROR_POLICY=ignore
        # A server keeps the configuration it started with, so local-only and bucket-backed builds use
        # different servers: a server started without the bucket is never reused with it.
        if [ -n "''${SCCACHE_BUCKET:-}" ]; then
          export SCCACHE_MULTILEVEL_CHAIN="''${SCCACHE_MULTILEVEL_CHAIN:-disk,s3}"
          export SCCACHE_SERVER_PORT="''${SCCACHE_SERVER_PORT:-4228}"
        else
          export SCCACHE_SERVER_PORT="''${SCCACHE_SERVER_PORT:-4227}"
        fi
        mkdir -p "$SCCACHE_DIR"
        sccache --start-server >/dev/null 2>&1 || true
      '';
      sccacheArguments = "c_compiler_launcher=sccache cpp_compiler_launcher=sccache";

      # SCons gives the compiler a clean environment, and the Nix compiler wrappers read NIX_*, so every
      # lane runs scons through this: `nix-scons platform=... target=...`.
      # NIX_HARDENING_ENABLE stays behind: the wrapper's _FORTIFY_SOURCE, stack clash protection and the like
      # break -O0 dev builds and add GCC warnings that -Werror stops on, and Godot picks its own flags.
      nixScons = pkgs.writeShellScriptBin "nix-scons" ''
        unset NIX_HARDENING_ENABLE
        ${sccacheSetup}
        exec scons ${sccacheArguments} import_env_vars="$(env | grep -o '^\(NIX\|SCCACHE\)_[A-Za-z0-9_]*' | paste -sd, -)" "$@"
      '';

      # --- Linux --------------------------------------------------------------------------------------
      # nixpkgs' clang links compiler-rt's runtimes into its resource dir but not compiler-rt's headers, so
      # sanitizer/tsan_interface.h (core/templates/rid_owner.h, use_tsan) is missing. Only clang gets them:
      # GCC ships its own sanitizer headers.
      clangSanitizers = pkgs.clang.override (old: {
        extraBuildCommands = (old.extraBuildCommands or "") + ''
          echo "-isystem ${pkgs.llvmPackages.compiler-rt.dev}/include" >> "$out/nix-support/cc-cflags"
        '';
      });
      # GCC is the default compiler; clang, lld and mold serve the use_llvm and linker= jobs. .NET 8 builds
      # the C# glue and assemblies of the Mono jobs.
      # Godot loads X11, Wayland, fontconfig, D-Bus, audio, Vulkan and GL at run time (use_sowrap). A binary
      # built here runs on nixpkgs' glibc and cannot load the runner's copies, so the editor fails to open a
      # display under xvfb-run. godot-run gives only the Godot process nixpkgs' libraries, with Mesa's software
      # renderers (lavapipe for Vulkan, llvmpipe for GL); other programs, such as Xvfb, keep the runner's.
      godotRuntimeLibs = [
        pkgs.libx11
        pkgs.libxcursor
        pkgs.libxinerama
        pkgs.libxext
        pkgs.libxrandr
        pkgs.libxrender
        pkgs.libxi
        pkgs.libxkbcommon
        pkgs.wayland
        pkgs.libdecor
        pkgs.fontconfig
        pkgs.dbus
        pkgs.alsa-lib
        pkgs.libpulseaudio
        pkgs.udev
        pkgs.libGL
        pkgs.vulkan-loader
        pkgs.mesa
      ];
      godotRun = pkgs.writeShellScriptBin "godot-run" ''
        export LD_LIBRARY_PATH="${lib.makeLibraryPath godotRuntimeLibs}''${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
        export VK_DRIVER_FILES="${pkgs.mesa}/share/vulkan/icd.d/lvp_icd.x86_64.json"
        export LIBGL_DRIVERS_PATH="${pkgs.mesa}/lib/dri"
        export __EGL_VENDOR_LIBRARY_FILENAMES="${pkgs.mesa}/share/glvnd/egl_vendor.d/50_mesa.json"
        exec "$@"
      '';
      linuxShell = pkgs.mkShell {
        packages = sconsTools ++ [
          nixScons
          godotRun
          # Wayland's protocol headers are generated at build time; without the scanner the build drops Wayland.
          pkgs.wayland-scanner
          clangSanitizers
          pkgs.lld
          pkgs.llvm
          pkgs.mold
          pkgs.clang-tools
          pkgs.dotnet-sdk_10
        ];
        DOTNET_NOLOGO = "1";
        DOTNET_CLI_TELEMETRY_OPTOUT = "1";
      };

      # The oldest versions SConstruct accepts (EnsureSConsVersion 4.4, EnsurePythonVersion 3.10). Python
      # 3.10 has left nixpkgs, so the oldest one it still has stands in.
      sconsLegacy = pkgs.python311.pkgs.buildPythonApplication {
        pname = "scons";
        version = "4.4.0";
        src = pkgs.fetchurl {
          url = "https://files.pythonhosted.org/packages/source/S/SCons/SCons-4.4.0.tar.gz";
          hash = "sha256-dwPE6dIgC0hUoxgAwdvUWH4fqG519YeVx0C8+n7Kfqo=";
        };
        pyproject = true;
        build-system = [ pkgs.python311.pkgs.setuptools ];
        # Python 3.14 compresses with compression.zstd; before it, methods.py needs the zstandard module.
        dependencies = [ pkgs.python311.pkgs.zstandard ];
        doCheck = false;
      };
      linuxLegacyShell = linuxShell.overrideAttrs (old: {
        nativeBuildInputs =
          builtins.filter (p: p != pkgs.scons && p != pkgs.python3) (old.nativeBuildInputs or [ ])
          ++ [
            sconsLegacy
            pkgs.python311
          ];
      });

      # --- Static checks ------------------------------------------------------------------------------
      checksShell = pkgs.mkShell {
        packages = [
          pkgs.prek
          pkgs.git
          pkgs.python3
          pkgs.nodejs
          pkgs.dotnet-sdk_10
        ];
      };

      # --- Web ----------------------------------------------------------------------------------------
      # The store copy of emscripten's cache is read only, and emcc writes the libraries it builds on
      # demand, so the shell copies it once to a writable place.
      # platform/web runs `node <dir of emcc>/node_modules/.bin/google-closure-compiler`, emsdk's layout. In
      # nixpkgs emcc is a wrapper in bin/ and that .bin entry is a copy of the package directory, which node
      # loads as a library and exits 0 without writing anything. This puts emscripten's commands next to a
      # node_modules/.bin entry that is the compiler's CLI script.
      emscriptenTools = pkgs.runCommand "emscripten-tools-${pkgs.emscripten.version}" { } ''
        mkdir -p "$out/bin/node_modules/.bin"
        ln -s ${pkgs.emscripten}/bin/* "$out/bin/"
        ln -s ${pkgs.emscripten}/share/emscripten/node_modules/google-closure-compiler/cli.js \
          "$out/bin/node_modules/.bin/google-closure-compiler"
      '';
      webShell = pkgs.mkShell {
        packages = sconsTools ++ [
          nixScons
          emscriptenTools
          pkgs.nodejs
        ];
        shellHook = ''
          export EM_CACHE="''${EM_CACHE:-''${XDG_CACHE_HOME:-$HOME/.cache}/godot-emscripten-${pkgs.emscripten.version}}"
          if [ ! -d "$EM_CACHE" ]; then
            cp -r --no-preserve=mode ${pkgs.emscripten}/share/emscripten/cache "$EM_CACHE"
          fi
        '';
      };

      # --- Windows, cross-built from Linux -------------------------------------------------------------
      # MinGW GCC with the UCRT runtime, as nixpkgs builds it. Its thread model is mcf: libstdc++'s
      # gthr-default.h includes mcfgthread/gthr.h and links libmcfgthread.
      mingw = pkgs.pkgsCross.mingw-ucrt-x86_64;
      mingwShell = mingw.mkShell {
        nativeBuildInputs = sconsTools ++ [ nixScons ];
        buildInputs = [
          mingw.windows.pthreads
          mingw.windows.mcfgthreads
        ];
      };

      # llvm-mingw, the release the desk uses, patched to run from the store.
      llvmMingwVersion = "20260922";
      llvmMingw = pkgs.stdenv.mkDerivation {
        pname = "llvm-mingw";
        version = llvmMingwVersion;
        src = pkgs.fetchurl {
          url = "https://github.com/mstorsjo/llvm-mingw/releases/download/${llvmMingwVersion}/llvm-mingw-${llvmMingwVersion}-ucrt-ubuntu-22.04-x86_64.tar.xz";
          hash = "sha256-u3u3ZUsz1aqHEqy4N8ljsuDFY1JWDHYQUnCjJoxmXCE=";
        };
        nativeBuildInputs = [ pkgs.autoPatchelfHook ];
        buildInputs = [
          pkgs.stdenv.cc.cc.lib
          pkgs.zlib
          pkgs.zstd
          pkgs.libxml2_13
          pkgs.xz
          pkgs.ncurses
          pkgs.python3
        ];
        dontConfigure = true;
        dontBuild = true;
        dontStrip = true;
        installPhase = ''
          mkdir -p "$out"
          cp -a . "$out/"
        '';
      };
      llvmMingwShell = pkgs.mkShellNoCC {
        packages = sconsTools ++ [
          nixScons
          llvmMingw
        ];
        shellHook = ''
          export MINGW_PREFIX=${llvmMingw}
        '';
      };

      # --- Android ------------------------------------------------------------------------------------
      # The SDK platform, build tools and NDK that platform/android pins.
      androidComposition = pkgs.androidenv.composeAndroidPackages {
        platformVersions = [ "36" ];
        # 36.1.0 is versions.buildTools; modules that set no buildToolsVersion (dataLib) get the Android Gradle
        # plugin's default, 35.0.0. The SDK is read only in the store, so Gradle cannot fetch it itself.
        buildToolsVersions = [
          "36.1.0"
          "35.0.0"
        ];
        includeNDK = true;
        ndkVersions = [ "29.0.14206865" ];
        cmdLineToolsVersion = "latest";
      };
      androidSdk = androidComposition.androidsdk;
      androidShell = pkgs.mkShell {
        packages = sconsTools ++ [
          nixScons
          pkgs.jdk17
          androidSdk
        ];
        shellHook = ''
          export ANDROID_HOME=${androidSdk}/libexec/android-sdk
          export ANDROID_SDK_ROOT="$ANDROID_HOME"
          export ANDROID_NDK_ROOT="$ANDROID_HOME/ndk/29.0.14206865"
          export JAVA_HOME=${pkgs.jdk17.home}
        '';
      };

      # --- Apple, cross-built from Linux with osxcross ------------------------------------------------
      # osxcross's llvm flavor wraps this clang and ld64.lld. Its SDKs come from the private
      # repository-apple-sdks release, so osxcross itself is built in the job (misc/nix/osxcross.sh), not
      # here. gcc builds osxcross's own tools; the unwrapped clang compiles for Apple targets, where the
      # Linux wrapper's flags do not belong.
      # MoltenVK's static universal library: the macOS build links it as Vulkan (vulkan_sdk_path).
      moltenvk = pkgs.stdenvNoCC.mkDerivation {
        pname = "moltenvk-macos";
        version = "1.4.2";
        src = pkgs.fetchurl {
          url = "https://github.com/KhronosGroup/MoltenVK/releases/download/v1.4.2/MoltenVK-macos.tar";
          hash = "sha256-+VdlpiKct7kVmQookM4S6+NqcwsCFUXT1SrmnOTEAk4=";
        };
        sourceRoot = ".";
        dontBuild = true;
        installPhase = ''
          mkdir -p "$out"
          cp -r MoltenVK/MoltenVK/static/MoltenVK.xcframework "$out/"
        '';
      };
      # Godot compiles drivers/apple_embedded's Swift for iOS and visionOS. A Linux Swift's resource dir
      # (lib/swift) carries swift-corelibs' Linux CoreFoundation, dispatch and os headers, which shadow the
      # SDK's and break its Foundation, and Godot's osxcross path points -resource-dir at an Xcode.app that is
      # not here. swiftc-apple drops any -resource-dir and gives one with only clang's headers and the Swift
      # shims, also as SwiftShims/, where clang finds that module when it builds Swift from the SDK's interface.
      swiftDarwinResources = pkgs.runCommand "swift-darwin-resources-${pkgs.swift.version}" { } ''
        mkdir -p "$out"
        ln -s ${pkgs.swift}/lib/swift/clang "$out/clang"
        ln -s ${pkgs.swift}/lib/swift/shims "$out/shims"
        ln -s ${pkgs.swift}/lib/swift/shims "$out/SwiftShims"
      '';
      # The SDK ships its frameworks as Swift interfaces, which the compiler rebuilds. With Godot's
      # -cxx-interoperability-mode those rebuilds inherit C++ interop, and visionOS's RealityFoundation then
      # fails ("C++ APIs from imported module 'simd' do not support library evolution"). Xcode avoids this with
      # prebuilt modules built without C++ interop, so swiftc-apple makes them: once per SDK and target it
      # typechecks the sources' imports without C++ interop and lays the modules out as a prebuilt cache
      # (SWIFTC_APPLE_CACHE, default ~/.cache/swiftc-apple, or /tmp/.cache/swiftc-apple without HOME).
      swiftcApple = pkgs.writeShellScriptBin "swiftc-apple" ''
        set -euo pipefail
        swiftc=${pkgs.swift}/bin/swiftc
        resources=${swiftDarwinResources}
        args=()
        sources=()
        target=
        sdk=
        while [ $# -gt 0 ]; do
          case "$1" in
            -resource-dir) shift 2; continue ;;
            -target) target=$2 ;;
            -sdk) sdk=$2 ;;
            *.swift) sources+=("$1") ;;
          esac
          args+=("$1")
          shift
        done
        prebuilt=()
        if [ -n "$target" ] && [ -n "$sdk" ] && [ ''${#sources[@]} -gt 0 ]; then
          # arm64-apple-xros26.0 -> arm64-apple-xros, arm64-apple-ios15.0-simulator -> arm64-apple-ios-simulator
          triple=$(printf '%s' "$target" | sed -E 's/^([^-]+-apple-[a-z]+)[0-9.]*(.*)$/\1\2/')
          key=$(printf '%s %s %s' "$(readlink -f "$sdk")" "$target" "$swiftc" | sha256sum | cut -c1-16)
          # SCons runs commands with a clean environment, so HOME may be unset.
          cache="''${SWIFTC_APPLE_CACHE:-''${XDG_CACHE_HOME:-''${HOME:-/tmp}/.cache}/swiftc-apple}/$key"
          if [ ! -e "$cache/done" ]; then
            work=$(mktemp -d)
            sed -nE 's/^[[:space:]]*(@_exported[[:space:]]+)?import[[:space:]]+([A-Za-z_][A-Za-z0-9_]*)[[:space:]]*$/import \2/p' \
              "''${sources[@]}" | sort -u > "$work/imports.swift"
            "$swiftc" -typecheck "$work/imports.swift" -target "$target" -sdk "$sdk" -resource-dir "$resources" \
              -module-cache-path "$work/cache" -swift-version 6 >&2
            rm -rf "$cache.tmp"
            mkdir -p "$cache.tmp"
            for module in "$work"/cache/*-*.swiftmodule; do
              name=$(basename "$module" .swiftmodule)
              name=''${name%-*}
              mkdir -p "$cache.tmp/$name.swiftmodule"
              cp "$module" "$cache.tmp/$name.swiftmodule/$triple.swiftmodule"
            done
            touch "$cache.tmp/done"
            rm -rf "$cache" "$work"
            mv "$cache.tmp" "$cache"
          fi
          prebuilt=(-Xfrontend -prebuilt-module-cache-path -Xfrontend "$cache" -module-cache-path "$cache.modules")
        fi
        exec "$swiftc" "''${args[@]}" "''${prebuilt[@]}" -resource-dir "$resources"
      '';
      # The ObjC++ that includes the generated <module>-Swift.h needs swiftToCxx/_SwiftCxxInteroperability.h,
      # which Xcode's clang finds beside its resource dir. Only that directory: the rest of a Linux lib/swift
      # carries Linux CoreFoundation headers. apple-toolchain.sh puts it on the iOS and visionOS clang wrappers.
      swiftCxxHeaders = pkgs.runCommand "swift-cxx-headers-${pkgs.swift.version}" { } ''
        mkdir -p "$out"
        ln -s ${pkgs.swift}/lib/swift/swiftToCxx "$out/swiftToCxx"
      '';
      llvmApple = pkgs.llvmPackages_21;
      appleShell = pkgs.mkShellNoCC {
        packages = sconsTools ++ [
          nixScons
          swiftcApple
          llvmApple.clang-unwrapped
          llvmApple.lld
          llvmApple.llvm
          pkgs.gcc
          pkgs.cmake
          pkgs.gnumake
          pkgs.xz
          pkgs.bzip2
          pkgs.patch
          pkgs.cpio
          pkgs.which
          pkgs.gh
        ];
        MOLTENVK_XCFRAMEWORK = "${moltenvk}/MoltenVK.xcframework";
        SWIFT_CXX_INCLUDE = "${swiftCxxHeaders}";
      };

      # --- Pure build: the Linux editor and its unit tests ---------------------------------------------
      editorFlags = [
        "platform=linuxbsd"
        "target=editor"
        "tests=yes"
      ];
      linuxEditor = pkgs.stdenv.mkDerivation {
        pname = "godot.linuxbsd.editor.x86_64";
        inherit version;
        src = self;
        nativeBuildInputs = sconsTools ++ [ pkgs.wayland-scanner ];
        enableParallelBuilding = true;
        dontStrip = true;
        buildPhase = ''
          runHook preBuild
          scons -j"$NIX_BUILD_CORES" ${lib.escapeShellArgs editorFlags} \
            import_env_vars="$(env | grep -o '^NIX_[A-Za-z0-9_]*' | paste -sd, -)"
          runHook postBuild
        '';
        installPhase = ''
          runHook preInstall
          install -Dm755 bin/godot.linuxbsd.editor.x86_64 "$out/bin/godot"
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
        export HOME="$TMPDIR" XDG_CACHE_HOME="$TMPDIR/cache" XDG_DATA_HOME="$TMPDIR/data" XDG_CONFIG_HOME="$TMPDIR/config"
        ${linuxEditor}/bin/godot --headless --test --force-colors 2>&1 | tee "$TMPDIR/test.log"
        status=''${PIPESTATUS[0]}
        if ! grep -Eq 'test cases: *[1-9]' "$TMPDIR/test.log"; then
          echo "error: no test cases ran" >&2
          exit 1
        fi
        if [ "$status" -ne 0 ]; then
          echo "error: the unit tests exited with $status" >&2
          exit "$status"
        fi
        grep -E '^\[doctest\] (test cases|assertions):' "$TMPDIR/test.log" > "$out"
      '';

      # godot-scons and godot-host: local builds of any branch with a shared object cache, and running the
      # result with a window on a non-NixOS host.
      godotScons = pkgs.writeShellScriptBin "godot-scons" ''
        cache="''${GODOT_SCONS_CACHE:-''${XDG_CACHE_HOME:-$HOME/.cache}/entities-godot/scons}"
        mkdir -p "$cache"
        unset NIX_HARDENING_ENABLE
        ${sccacheSetup}
        exec scons platform=linuxbsd cache_path="$cache" ${sccacheArguments} \
          import_env_vars="$(env | grep -o '^\(NIX\|SCCACHE\)_[A-Za-z0-9_]*' | paste -sd, -)" "$@"
      '';
      godotHost = pkgs.writeShellScriptBin "godot-host" ''
        libs="''${XDG_CACHE_HOME:-$HOME/.cache}/entities-godot/host-libs"
        # A system update (a new GPU driver) removes libraries the cache links to; build the cache again then.
        if [ -d "$libs" ] && [ -n "$(find "$libs" -xtype l -print -quit)" ]; then
          rm -rf "$libs"
        fi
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
        llvm-mingw = llvmMingw;
        android-sdk = androidSdk;
        moltenvk = moltenvk;
        default = linuxEditor;
      };

      checks.${system}.unit-tests = unitTests;

      devShells.${system} = {
        default = linuxShell.overrideAttrs (old: {
          nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [
            godotScons
            godotHost
          ];
        });
        linux = linuxShell;
        linux-legacy = linuxLegacyShell;
        checks = checksShell;
        web = webShell;
        mingw = mingwShell;
        llvm-mingw = llvmMingwShell;
        android = androidShell;
        apple = appleShell;
      };

      formatter.${system} = pkgs.nixfmt;
    };
}
