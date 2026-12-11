<a id="english"></a>

<div align="center">

# Xenoblade Chronicles 2 · Nintendo Switch 2 Edition — Linux

**Static recompilation running natively on Linux x86-64 · Vulkan · No Wine, no Proton, no emulator**

[![License: GPL-3.0-or-later](https://img.shields.io/badge/License-GPL--3.0--or--later-blue.svg?style=flat-square)](LICENSE)
[![Platform: Linux x86-64](https://img.shields.io/badge/Platform-Linux%20x86--64-FCC624?style=flat-square)](#quick-start)
[![Graphics: Vulkan 1.3](https://img.shields.io/badge/Graphics-Vulkan%201.3-AC162C?style=flat-square)](#requirements)

**English** · [Italiano](#italiano) · [Releases](https://github.com/salvo91able/xc2-ns2-recomp-linux/releases) · [Linux details](tools/linux/README.md) · [Upstream project (Windows)](https://github.com/weile10000/xc2-ns2-recomp)

</div>

---

This is the **Linux build** of [weile10000/xc2-ns2-recomp](https://github.com/weile10000/xc2-ns2-recomp). The game's
ARM64 modules are lifted to C++, compiled **on your own computer**, and linked with a runtime that provides the Switch
system services and replays NVN/NVN2 on Vulkan.

> [!WARNING]
> **Experimental.** The release package is tested automatically on a bare Arch Linux with made-up modules, and the
> retail game has been installed and played on one Arch Linux PC. Expect a few visual glitches, and short stutters the
> first time a new effect has to be compiled.

> [!IMPORTANT]
> **This repository contains no game code, game assets or cryptographic keys, and nothing here decrypts anything.**
> You need your own legally acquired copy of the game. The compiled game and its translated shaders are made on your
> computer and are never distributed.

## Quick start

1. Download `xc2-ns2-linux-<version>-x86_64.tar.gz` from [Releases](https://github.com/salvo91able/xc2-ns2-recomp-linux/releases)
   (the `linux-v*` ones) and extract it.
2. Run `./xc2-launcher`. On the **Install** tab, choose your own 3.0.1 `.nup` or dump folder and press
   **Install / update**.
3. Press **Play**.

**There is nothing to install.** The compiler (zig), Python, the libraries and the shader translator are in the
package. The runtime is already compiled, so only the game's own code is built on your computer.

### Requirements

| | |
|---|---|
| System | x86-64 Linux with glibc 2.38 or newer, an X11 or Wayland desktop (tested on Arch Linux only) |
| GPU | Vulkan 1.3, with its driver |
| Memory and disk | 16 GB of RAM, about 60 GB free |
| Game | Retail 3.0.1: a `.nup`, or a folder with the extracted `exefs/` and `romfs/` |

The install goes to `~/.local/share/xc2recomp`. If something fails, look at the launcher's **Log** tab and at
`setup/setup.log` in that folder.

## Compared with the Windows version

| Part | On Linux |
|---|---|
| Graphics | The same Vulkan 1.3 renderer, including the built-in TAAU and the **F1** overlay |
| Movies | NVDEC or Vulkan Video through FFmpeg, `dav1d` in software otherwise |
| Audio and input | SDL3 |
| Launcher | Native, written in Rust: no webview |
| Not available | FSR 3/4, DLSS and frame generation (they are Windows DLLs); code-patch mods are not applied |

## How it works

```
your dump (NSO) ──nxrecomp──▶ C++ ──zig (in the package)──▶ module libraries ──┐
                                                                               ├──▶ xc2_boot
precompiled runtime (NVN/NVN2, audio, input, files, kernel, F1 menu) ──────────┘
```

## Build from a clone

See [tools/linux/README.md](tools/linux/README.md). The Linux parts are in:

| Path | What |
|---|---|
| [`tools/linux/`](tools/linux/README.md) | Setup, build, release package and its test |
| [`launcher/native/`](launcher/native/README.md) | The Rust launcher |
| `xc2/linux/` | The CMake project of the game executable |
| `third_party/fefw-recomp/runtime/compat/linux/` | The Win32 calls the runtime uses, on Linux |

The rest of the tree comes from upstream, and the documents in [`docs/`](docs/) describe its Windows build.

<a id="credits"></a><a id="credits--legal-notice"></a>

## Credits and licence

* **[weile10000/xc2-ns2-recomp](https://github.com/weile10000/xc2-ns2-recomp)** and its contributors: the
  recompilation this fork ports
* **[nxrecomp](https://github.com/drakolordx7/nxrecomp)**: the static ARM64 → C++ recompiler
* `Goldoire/fefw-recomp`: the base Switch runtime and NVN → Vulkan replay (vendored with its changes listed in
  [`third_party/fefw-recomp/`](third_party/fefw-recomp/MODIFICATIONS.md))
* **Ryujinx** (MIT): the shader translator
* **[@capibawa](https://github.com/capibawa)**, **[AksharDP/xc2-recomp](https://github.com/AksharDP/xc2-recomp)** and
  **[Lichii](https://github.com/zortos293/Lichii)**: findings used upstream
* SDL3, Vulkan-Headers, volk, VMA, dav1d, libvpx, libvorbis, FFmpeg, Dear ImGui, zstd, astc-encoder, zig
  ([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md))
* The upstream project credits AI assistance in its development: [deepseek.md](deepseek.md), [gemini.md](gemini.md)

Project code is licensed under **GPL-3.0-or-later** ([LICENSE](LICENSE)); third-party parts keep their own licences.
No licence here grants any rights to Nintendo's game code or assets.

Independent, non-commercial fan project, not affiliated with or endorsed by Nintendo or MONOLITH SOFT. *Xenoblade
Chronicles* and *Nintendo Switch* are trademarks of their owners.

---

<a id="italiano"></a>

## Italiano

**Build nativa per Linux** della ricompilazione statica di *Xenoblade Chronicles 2 – Nintendo Switch 2 Edition*:
niente Wine, Proton o emulatore.

1. Scarica `xc2-ns2-linux-<versione>-x86_64.tar.gz` dalle
   [Release](https://github.com/salvo91able/xc2-ns2-recomp-linux/releases) ed estrailo.
2. Avvia `./xc2-launcher`, nella scheda **Installazione** scegli il tuo `.nup` 3.0.1 o la cartella del dump e premi
   **Installa / aggiorna**.
3. Premi **Gioca**.

**Non devi installare nulla**: compilatore, Python, librerie e traduttore degli shader sono nel pacchetto. Servono
Linux x86-64 con glibc 2.38 o più recente, una GPU Vulkan 1.3 con il suo driver, 16 GB di RAM e circa 60 GB liberi.

> **Sperimentale:** il pacchetto è provato in automatico su un Arch Linux spoglio con moduli finti, e il gioco vero è
> stato installato e giocato su un PC con Arch Linux. Aspettati qualche difetto grafico e brevi scatti la prima volta
> che va compilato un effetto nuovo.

Il gioco non è incluso: serve la tua copia, ottenuta legalmente, e viene compilata solo sul tuo computer.
