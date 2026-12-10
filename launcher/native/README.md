# Linux launcher

A native window (Rust, [egui](https://github.com/emilk/egui); no webview) for the native Linux build. It runs
`tools/linux/setup.py` and starts the `xc2_boot` that script installs. It ships no game files.

```sh
cargo build --release --manifest-path launcher/native/Cargo.toml
launcher/native/target/release/xc2-launcher
launcher/native/target/release/xc2-launcher --install-desktop   # adds it to the application menu
```

Rust 1.95 or newer. It finds the checkout from its own location; set `XC2_REPO`, or "Project folder" under
Advanced, when the binary is moved elsewhere.

- **Play**: start and stop the game, safe mode (no mods or cheats), Steam-style launch options
  (`SDL_VIDEODRIVER=x11 gamemoderun mangohud %command%`), the reason when it fails. After a session it translates the
  shaders the game found missing.
- **Install**: from a `.nup` or a dump folder, with progress and the engine's log; Cancel stops the whole build.
- **Settings**: `nxrt.ini` and `controls.ini`. Only the entries you change are written; comments stay. The line editor
  is the one of the Windows launcher (`../src-tauri/src/ini.rs`).
- **Log**: the setup, play and crash reports.

Its own settings are in `~/.config/xc2-launcher/config.ini`. The interface is in Italian and English.

`cargo test --manifest-path launcher/native/Cargo.toml` runs the unit tests.
