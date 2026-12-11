// SPDX-License-Identifier: GPL-3.0-or-later
//! The Linux launcher: a native egui window over tools/linux/setup.py and the native xc2_boot. No webview.

mod config;
mod game;
#[allow(dead_code)] // shared with the Tauri launcher, which uses the rest
#[path = "../../src-tauri/src/ini.rs"]
mod ini;
mod proc;
mod settings;
mod setup;
mod ui;

use eframe::egui;

const APP_ID: &str = "xc2-launcher";

/// A menu entry that starts this very binary.
fn install_desktop() -> std::io::Result<std::path::PathBuf> {
    let data = std::env::var_os("XDG_DATA_HOME")
        .filter(|v| !v.is_empty())
        .map(std::path::PathBuf::from)
        .unwrap_or_else(|| config::expand("~/.local/share"));
    let dir = data.join("applications");
    std::fs::create_dir_all(&dir)?;
    let exe = std::env::current_exe()?;
    // quoting of the Desktop Entry spec: a double-quoted argument with " ` $ \ escaped
    let mut quoted = String::new();
    for c in exe.to_string_lossy().chars() {
        if matches!(c, '"' | '`' | '$' | '\\') {
            quoted.push('\\');
        }
        quoted.push(c);
    }
    let file = dir.join(format!("{APP_ID}.desktop"));
    std::fs::write(
        &file,
        format!("[Desktop Entry]\nType=Application\nName=XC2 NS2 Launcher\nExec=\"{quoted}\"\nTerminal=false\nCategories=Game;\n"),
    )?;
    Ok(file)
}

fn main() -> eframe::Result {
    match std::env::args().nth(1).as_deref() {
        Some("--install-desktop") => {
            match install_desktop() {
                Ok(file) => println!("{}", file.display()),
                Err(e) => {
                    eprintln!("xc2-launcher: {e}");
                    std::process::exit(1);
                }
            }
            return Ok(());
        }
        Some("--help" | "-h") => {
            println!("xc2-launcher [--install-desktop]\n\nXC2_REPO names the checkout when the launcher is not inside it.");
            return Ok(());
        }
        _ => {}
    }
    config::bigger_driver_cache();   // before any thread starts
    proc::watch_signals();
    let options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_title("XC2 NS2 Launcher")
            .with_app_id(APP_ID)
            .with_inner_size([900.0, 680.0])
            .with_min_inner_size([640.0, 480.0]),
        ..Default::default()
    };
    eframe::run_native(APP_ID, options, Box::new(|cc| Ok(Box::new(ui::App::new(cc)))))
}
