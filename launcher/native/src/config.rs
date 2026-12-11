// SPDX-License-Identifier: GPL-3.0-or-later
//! The launcher's own settings (~/.config/xc2-launcher/config.ini) and the places it works with.

use crate::ini::Ini;
use std::path::{Path, PathBuf};
use std::process::Command;

const SECTION: &str = "launcher";

#[derive(Clone, PartialEq)]
pub struct Config {
    pub lang: String,
    pub install: String,
    pub repo: String,
    /// "nup", "dump" or "none" (already unpacked into the install folder)
    pub source: String,
    pub nup: String,
    /// the .nup the player chose to keep after unpacking: no need to ask again
    pub keep_nup: String,
    pub dump: String,
    pub romfs: String,
    pub ryubing: String,
    pub nxrecomp: String,
    pub jobs: u32,
    pub safe_mode: bool,
    pub minimize: bool,
    pub launch_options: String,
}

fn home() -> PathBuf {
    std::env::var_os("HOME").map(PathBuf::from).unwrap_or_else(|| PathBuf::from("/"))
}

fn xdg(var: &str, fallback: &str) -> PathBuf {
    std::env::var_os(var).filter(|v| !v.is_empty()).map(PathBuf::from).unwrap_or_else(|| home().join(fallback))
}

/// Same default as tools/linux/build_game.py.
/// The graphics drivers keep 1 GB of compiled shaders on disk by default, shared by everything on the system; what falls out of
/// it is compiled again in the middle of play. The setup and the game inherit these; the player's own values stay.
pub fn bigger_driver_cache() {
    for (name, value) in [("MESA_SHADER_CACHE_MAX_SIZE", "10G"), ("__GL_SHADER_DISK_CACHE_SIZE", "10737418240")] {
        if std::env::var_os(name).is_none() {
            std::env::set_var(name, value);
        }
    }
}

pub fn default_install() -> PathBuf {
    xdg("XDG_DATA_HOME", ".local/share").join("xc2recomp")
}

pub fn config_file() -> PathBuf {
    xdg("XDG_CONFIG_HOME", ".config").join("xc2-launcher").join("config.ini")
}

/// "~/x" -> the home folder; surrounding blanks (a pasted path) removed.
pub fn expand(path: &str) -> PathBuf {
    let path = path.trim();
    if path == "~" {
        return home();
    }
    match path.strip_prefix("~/") {
        Some(rest) => home().join(rest),
        None => PathBuf::from(path),
    }
}

/// The interpreter the project's scripts run with: a release package carries its own, a checkout uses the system's.
pub fn python(repo: &Path) -> Command {
    let bundled = repo.join("python/bin/python3");
    if !bundled.is_file() {
        return Command::new("python3");
    }
    let mut c = Command::new(bundled);
    // the user's own Python settings must not reach into the package's
    c.env_remove("PYTHONHOME").env_remove("PYTHONPATH");
    c
}

pub fn is_repo(dir: &Path) -> bool {
    dir.join("tools/linux/setup.py").is_file()
}

/// The checkout the setup runs from: XC2_REPO, the saved one, a parent of the executable or of the working folder,
/// else the tree this launcher was compiled in.
pub fn find_repo(saved: &str) -> Option<PathBuf> {
    let env = std::env::var_os("XC2_REPO").map(PathBuf::from);
    if let Some(dir) = env.filter(|d| is_repo(d)) {
        return Some(dir);
    }
    if !saved.trim().is_empty() && is_repo(&expand(saved)) {
        return Some(expand(saved));
    }
    let starts = [std::env::current_exe().ok(), std::env::current_dir().ok()];
    for start in starts.into_iter().flatten() {
        if let Some(dir) = start.ancestors().find(|d| is_repo(d)) {
            return Some(dir.to_path_buf());
        }
    }
    Path::new(env!("CARGO_MANIFEST_DIR")).ancestors().find(|d| is_repo(d)).map(Path::to_path_buf)
}

fn system_lang() -> String {
    let var = ["LC_ALL", "LC_MESSAGES", "LANG"]
        .iter()
        .find_map(|k| std::env::var(k).ok().filter(|v| !v.is_empty()))
        .unwrap_or_default();
    if var.starts_with("it") { "it".into() } else { "en".into() }
}

impl Config {
    pub fn from_ini(ini: &Ini) -> Config {
        let get = |k: &str, d: &str| ini.get(SECTION, k).filter(|v| !v.is_empty()).unwrap_or_else(|| d.to_string());
        let flag = |k: &str, d: bool| ini.get(SECTION, k).map_or(d, |v| v == "1");
        Config {
            lang: get("lang", &system_lang()),
            install: get("install", &default_install().to_string_lossy()),
            repo: get("repo", ""),
            source: get("source", "nup"),
            nup: get("nup", ""),
            keep_nup: get("keep_nup", ""),
            dump: get("dump", ""),
            romfs: get("romfs", ""),
            ryubing: get("ryubing", ""),
            nxrecomp: get("nxrecomp", ""),
            jobs: get("jobs", "0").parse().unwrap_or(0),
            safe_mode: flag("safe_mode", false),
            minimize: flag("minimize", true),
            launch_options: get("launch_options", ""),
        }
    }

    pub fn write_to(&self, ini: &mut Ini) {
        let jobs = self.jobs.to_string();
        let flag = |b: bool| if b { "1" } else { "0" };
        for (k, v) in [
            ("lang", self.lang.as_str()),
            ("install", &self.install),
            ("repo", &self.repo),
            ("source", &self.source),
            ("nup", &self.nup),
            ("keep_nup", &self.keep_nup),
            ("dump", &self.dump),
            ("romfs", &self.romfs),
            ("ryubing", &self.ryubing),
            ("nxrecomp", &self.nxrecomp),
            ("jobs", &jobs),
            ("safe_mode", flag(self.safe_mode)),
            ("minimize", flag(self.minimize)),
            ("launch_options", &self.launch_options),
        ] {
            ini.set(SECTION, k, v);
        }
    }

    pub fn load() -> Config {
        let text = std::fs::read_to_string(config_file()).unwrap_or_default();
        Config::from_ini(&Ini::parse(&text))
    }

    pub fn save(&self) -> std::io::Result<()> {
        let path = config_file();
        std::fs::create_dir_all(path.parent().expect("the config file has a parent"))?;
        let mut ini = Ini::parse(&std::fs::read_to_string(&path).unwrap_or_default());
        self.write_to(&mut ini);
        std::fs::write(path, ini.to_text())
    }

    pub fn install_dir(&self) -> PathBuf {
        if self.install.trim().is_empty() { default_install() } else { expand(&self.install) }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_trip() {
        let mut c = Config::from_ini(&Ini::parse(""));
        c.install = "/games/xc2 # one".into();
        c.safe_mode = true;
        c.minimize = false;
        c.launch_options = "gamemoderun %command% --x \"a b\"".into();
        let mut ini = Ini::parse("");
        c.write_to(&mut ini);
        assert!(Config::from_ini(&Ini::parse(&ini.to_text())) == c);
    }

    #[test]
    fn tilde_is_the_home_folder() {
        assert_eq!(expand("~/x"), home().join("x"));
        assert_eq!(expand(" /a/b "), PathBuf::from("/a/b"));
    }
}
