# Native Linux build

The game is lifted, compiled and run as a Linux program: no Wine, no Proton. Nothing from the game is in this
repository; you need your own copy (the 3.0.1 `.nup`, or its extracted `exefs/` and `romfs/`).

**State: experimental.** The runtime test suite, the lifter, the build and the install steps run on Linux; booting
the retail game and the shader pipeline still need testing by someone with a dump (see "What is untested").

## Download

The `linux-v*` [releases of this fork](https://github.com/salvo91able/xc2-ns2-recomp-linux/releases) are ready packages with
nothing to install: the launcher, the shader translator, the runtime already compiled, and a Python with the compiler
(zig) in it. Extract one, run `./xc2-launcher`, choose your dump and press "Install / update". Only the game's own code
is compiled on your computer, and the install downloads nothing. The package needs glibc 2.38 or newer and your
graphics card's Vulkan driver. The sections below are for working from a clone.

## Requirements

x86-64, a Vulkan 1.3 GPU with its driver, 16 GB of RAM, about 60 GB of free disk.

Arch:

```sh
sudo pacman -S --needed $(grep -v '^#' tools/linux/arch-packages.txt) dotnet-sdk rust
```

A release package needs none of these. From a clone, the shader translator needs the .NET 10 SDK, the launcher needs
Rust, and SDL3 and the other C++ dependencies are fetched by CMake.

## With the launcher

```sh
cargo run --release --manifest-path launcher/native/Cargo.toml
```

See [launcher/native/README.md](../../launcher/native/README.md).

## From a terminal

```sh
python3 tools/linux/setup.py --check
python3 tools/linux/setup.py --nup "/path/to/your copy.nup"
python3 tools/linux/setup.py --dump /path/to/dump [--romfs /path/to/romfs]
```

The install folder is `~/.local/share/xc2recomp` (`--install` changes it): `xc2_boot`, `nxrt.ini`, `launch.env`,
`fonts/`, the shader cache and the saves. A dump given with `--dump` is linked, not copied. Running the command again
only redoes what changed.

To start the game without the launcher:

```sh
cd ~/.local/share/xc2recomp
set -a; . ./launch.env; set +a
./xc2_boot --exefs exefs --link host --gfx window
```

## Downloads

From a clone (a release package downloads nothing), the setup fetches two pinned archives named in `tools/setup/deps.lock.json` and checks their SHA-256: the lifter
(`nxrecomp`, from GitHub) and the Ryubing sources the shader translator is built from (git.ryujinx.app). NuGet and
CMake's FetchContent need the network too, and the build clones astc-encoder 5.7.0 for the texture transcoder. If an archive cannot be fetched, download it yourself and pass it with
`--nxrecomp <file>` or `--ryubing <file or folder>`.

## Pieces

- `setup.py`: the whole install. The shader and prefill steps are those of `tools/setup/xc2_setup.py`.
- `sdk.py`: the release package's precompiled runtime and the recipe to compile and link the game with zig.
- `package_release.py`, `test_package.sh`, `ci_step.sh`: build and try the release package
  (`.github/workflows/linux-release.yml`).
- `arch-packages.txt`: the Arch packages, one list for the launcher, the messages and the release test.
- `build_game.py`: lifts the seven modules and builds `xc2_boot`, with the CMake project in `xc2/linux` (a clone) or
  with the package's SDK.
- `fetch_nxrecomp.py`: the lifter alone.
- `make_fake_exefs.py`: seven tiny made-up modules, to test the lift, link and load chain without game data.
- `third_party/fefw-recomp/runtime/compat/linux`: the Win32 calls the runtime uses, on Linux.

## What is untested

- Booting and playing the retail game.
- Building the shader translator and filling the shader cache.
- Code-patch mods (`build/exefs-patched`): the Linux build compiles the unpatched `exefs/`.
- FSR 3, DLSS and frame generation use Windows DLLs and are not available.

Report problems with `setup/setup.log` and the newest `work/logs/play-*.log` of the install folder.
