// SPDX-License-Identifier: GPL-3.0-or-later
//! Runs tools/linux/setup.py and follows it: its "@progress setup <done> <total>", "@step <name>" and extraction
//! lines on stdout, and the live detail of <install>/setup/status.json.

use crate::config::{expand, python, Config};
use std::path::Path;
use std::process::Command;

pub fn command(repo: &Path, config: &Config, check_only: bool) -> Result<Command, &'static str> {
    let mut c = python(repo);
    c.arg("-u").arg(repo.join("tools/linux/setup.py")).current_dir(repo);
    if check_only {
        c.arg("--check");
        return Ok(c);
    }
    c.arg("--install").arg(config.install_dir());
    match config.source.as_str() {
        "nup" => {
            let nup = expand(&config.nup);
            if config.nup.trim().is_empty() || !nup.is_file() {
                return Err("nup");
            }
            c.arg("--nup").arg(nup);
        }
        "dump" => {
            let dump = expand(&config.dump);
            if config.dump.trim().is_empty() || !dump.is_dir() {
                return Err("dump");
            }
            c.arg("--dump").arg(dump);
            if !config.romfs.trim().is_empty() {
                c.arg("--romfs").arg(expand(&config.romfs));
            }
        }
        _ => {}
    }
    for (flag, value) in [("--ryubing", &config.ryubing), ("--nxrecomp", &config.nxrecomp)] {
        if !value.trim().is_empty() {
            c.arg(flag).arg(expand(value));
        }
    }
    if config.jobs > 0 {
        c.arg("--jobs").arg(config.jobs.to_string());
    }
    Ok(c)
}

/// A release package brings compiler, libraries and Python with it: nothing has to be installed.
pub fn self_contained(repo: &Path) -> bool {
    repo.join("sdk/recipe.json").is_file()
}

/// The Arch packages the project lists. A source checkout also builds the shader translator, so it needs .NET.
pub fn packages(repo: &Path) -> Vec<String> {
    if self_contained(repo) {
        return Vec::new();
    }
    let text = std::fs::read_to_string(repo.join("tools/linux/arch-packages.txt")).unwrap_or_default();
    let mut list: Vec<String> =
        text.lines().map(str::trim).filter(|l| !l.is_empty() && !l.starts_with('#')).map(String::from).collect();
    if !list.is_empty() && !repo.join("tools/spirv_harness/PREBUILT").is_file() {
        list.push("dotnet-sdk".into());
    }
    list
}

/// pacman through polkit, which asks for the password in its own window.
pub fn packages_command(packages: &[String]) -> Command {
    let mut c = Command::new("pkexec");
    c.args(["pacman", "-S", "--needed", "--noconfirm"]).args(packages);
    c
}

/// The same installation as one line for a terminal, for systems without a polkit agent.
pub fn packages_line(packages: &[String]) -> String {
    format!("sudo pacman -S --needed {}", packages.join(" "))
}

#[derive(Debug, PartialEq)]
pub enum Line<'a> {
    Progress(u32, u32),
    Step(&'a str),
    /// bytes unpacked so far from the .nup, of one part of it ("exefs" or "romfs")
    Extract { part: &'a str, done: u64, total: u64 },
    /// how many packages of the .nup the installation leaves in it
    Packages(u32),
    /// the .nup has been unpacked and verified
    Extracted,
    Text,
}

pub fn parse(line: &str) -> Line<'_> {
    if let Some(rest) = line.strip_prefix("@progress setup ") {
        let mut it = rest.split_whitespace().map(str::parse::<u32>);
        if let (Some(Ok(done)), Some(Ok(total))) = (it.next(), it.next()) {
            return Line::Progress(done, total);
        }
    }
    if let Some(rest) = line.strip_prefix("@extract ") {
        let mut it = rest.split_whitespace();
        let part = it.next().unwrap_or_default();
        let mut bytes = it.map(str::parse::<u64>);
        if let (Some(Ok(done)), Some(Ok(total))) = (bytes.next(), bytes.next()) {
            return Line::Extract { part, done, total };
        }
    }
    if let Some(Ok(n)) = line.strip_prefix("@packages ").map(|n| n.trim().parse()) {
        return Line::Packages(n);
    }
    if line == "@extracted" {
        return Line::Extracted;
    }
    // "[12:00:00] @step build"
    if let Some((_, name)) = line.split_once("@step ") {
        return Line::Step(name.trim());
    }
    Line::Text
}

fn status(install: &Path) -> serde_json::Value {
    let text = std::fs::read_to_string(install.join("setup/status.json")).unwrap_or_default();
    serde_json::from_str(&text).unwrap_or_default()
}

/// The running step's detail line ("[12/40] building ..."), empty when there is none.
pub fn detail(install: &Path) -> String {
    status(install)["progress"]["detail"].as_str().unwrap_or_default().to_string()
}

/// What the failed step said about itself, empty when none did.
pub fn failure(install: &Path) -> String {
    let status = status(install);
    let steps = status["steps"].as_array().into_iter().flatten();
    steps.filter(|s| s["state"] == "failed").filter_map(|s| s["note"].as_str()).collect::<Vec<_>>().join("; ")
}

/// "3.2 GB", "540 MB": decimal units, with the decimal mark of the language.
pub fn size_text(bytes: u64, italian: bool) -> String {
    if bytes < 1_000_000_000 {
        return format!("{} MB", bytes / 1_000_000);
    }
    let text = format!("{:.1} GB", bytes as f64 / 1e9);
    if italian { text.replace('.', ",") } else { text }
}

/// How far into the step a "[70/136] Building ..." detail is, 0 when it does not say.
pub fn fraction(detail: &str) -> f32 {
    let counts = detail.strip_prefix('[').and_then(|d| d.split_once(']')).and_then(|(n, _)| n.split_once('/'));
    match counts.map(|(a, b)| (a.trim().parse::<f32>(), b.trim().parse::<f32>())) {
        Some((Ok(a), Ok(b))) if b > 0.0 => (a / b).clamp(0.0, 1.0),
        _ => 0.0,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::ini::Ini;

    #[test]
    fn engine_lines() {
        assert_eq!(parse("@progress setup 2 5"), Line::Progress(2, 5));
        assert_eq!(parse("[10:00:00] @step shaders"), Line::Step("shaders"));
        assert_eq!(parse("==> lift main"), Line::Text);
        assert_eq!(parse("@extract romfs 5 20"), Line::Extract { part: "romfs", done: 5, total: 20 });
        assert_eq!(parse("@extract romfs x"), Line::Text);
        assert_eq!(parse("@packages 7"), Line::Packages(7));
        assert_eq!(parse("@extracted"), Line::Extracted);
    }

    #[test]
    fn sizes() {
        assert_eq!(size_text(540_000_000, true), "540 MB");
        assert_eq!(size_text(3_240_000_000, true), "3,2 GB");
        assert_eq!(size_text(3_240_000_000, false), "3.2 GB");
    }

    #[test]
    fn failed_step_note() {
        let dir = std::env::temp_dir().join(format!("xc2-launcher-status-{}", std::process::id()));
        std::fs::create_dir_all(dir.join("setup")).unwrap();
        let status = r#"{"steps":[{"name":"build","state":"done","note":""},{"name":"translator","state":"failed","note":"no sources"}]}"#;
        std::fs::write(dir.join("setup/status.json"), status).unwrap();
        assert_eq!(failure(&dir), "no sources");
        assert_eq!(failure(&dir.join("nowhere")), "");
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn detail_counts() {
        assert_eq!(fraction("[34/136] Building CXX object a.o"), 0.25);
        assert_eq!(fraction("prefill: 3 block(s) collected"), 0.0);
        assert_eq!(fraction("[x/0]"), 0.0);
    }

    #[test]
    fn package_list() {
        let repo = std::env::temp_dir().join(format!("xc2-launcher-packages-{}", std::process::id()));
        std::fs::create_dir_all(repo.join("tools/linux")).unwrap();
        std::fs::write(repo.join("tools/linux/arch-packages.txt"), "# comment\nclang\n\n ninja \n").unwrap();
        assert_eq!(packages(&repo), ["clang", "ninja", "dotnet-sdk"]);
        std::fs::create_dir_all(repo.join("tools/spirv_harness")).unwrap();
        std::fs::write(repo.join("tools/spirv_harness/PREBUILT"), "").unwrap();
        assert_eq!(packages(&repo), ["clang", "ninja"]);
        assert_eq!(packages_line(&packages(&repo)), "sudo pacman -S --needed clang ninja");
        // a release package needs nothing from the system and runs its own Python
        std::fs::create_dir_all(repo.join("sdk")).unwrap();
        std::fs::write(repo.join("sdk/recipe.json"), "{}").unwrap();
        std::fs::create_dir_all(repo.join("python/bin")).unwrap();
        std::fs::write(repo.join("python/bin/python3"), "").unwrap();
        assert!(packages(&repo).is_empty());
        assert_eq!(command(&repo, &Config::from_ini(&Ini::parse("")), true).unwrap().get_program(), repo.join("python/bin/python3"));
        assert!(packages(Path::new("/nowhere")).is_empty());
        std::fs::remove_dir_all(repo).unwrap();
    }

    #[test]
    fn arguments() {
        let mut config = Config::from_ini(&Ini::parse(""));
        config.install = "/i".into();
        config.source = "dump".into();
        config.dump = "/".into();
        config.jobs = 3;
        let c = command(Path::new("/r"), &config, false).unwrap();
        let args: Vec<_> = c.get_args().map(|a| a.to_string_lossy().into_owned()).collect();
        assert_eq!(args, ["-u", "/r/tools/linux/setup.py", "--install", "/i", "--dump", "/", "--jobs", "3"]);
        config.source = "nup".into();
        assert_eq!(command(Path::new("/r"), &config, false).err(), Some("nup"));
    }
}
