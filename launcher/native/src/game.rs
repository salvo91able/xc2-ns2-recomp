// SPDX-License-Identifier: GPL-3.0-or-later
//! Starts the native xc2_boot in the install folder, the way launcher/src-tauri/src/play.rs `package_command` does on
//! Windows, then translates the shaders it found missing and says how it ended.

use crate::config::expand;
use crate::ini::Ini;
use crate::proc::{self, Stopper};
use std::os::unix::process::ExitStatusExt;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::mpsc::Sender;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

pub const REPORT_FILES: [&str; 4] = ["fefw_crash.txt", "fefw_freeze.txt", "fefw_fatal.txt", "xc2_boot_freeze.txt"];

#[derive(Debug)]
pub struct Plan {
    /// The launch options' wrapper words (gamemoderun, mangohud, ...) followed by the game.
    pub argv: Vec<String>,
    pub env: Vec<(String, String)>,
    pub cwd: PathBuf,
    pub log: PathBuf,
}

pub enum Event {
    Started,
    FillingShaders,
    Ended(Outcome),
}

#[derive(Clone, Debug, Default)]
pub struct Outcome {
    pub ok: bool,
    pub stopped: bool,
    pub code: Option<i32>,
    pub signal: Option<i32>,
    /// the report files written during this run
    pub reports: Vec<PathBuf>,
    /// the first lines of the fatal report, or the last error lines of the log
    pub detail: Vec<String>,
    pub log: PathBuf,
    pub error: String,
}

/// Shell-like words: blanks separate them, "..." and '...' group them, a backslash takes the next character.
pub fn words(s: &str) -> Vec<String> {
    let (mut out, mut cur, mut any) = (Vec::new(), String::new(), false);
    let mut quote: Option<char> = None;
    let mut it = s.chars();
    while let Some(c) = it.next() {
        match (quote, c) {
            (Some(q), c) if c == q => quote = None,
            (Some('\''), c) => cur.push(c),
            (_, '\\') => {
                if let Some(n) = it.next() {
                    cur.push(n);
                }
            }
            (Some(_), c) => cur.push(c),
            (None, '"' | '\'') => {
                quote = Some(c);
                any = true;
            }
            (None, c) if c.is_whitespace() => {
                if any || !cur.is_empty() {
                    out.push(std::mem::take(&mut cur));
                }
                any = false;
            }
            (None, c) => cur.push(c),
        }
    }
    if any || !cur.is_empty() {
        out.push(cur);
    }
    out
}

#[derive(Debug, Default, PartialEq)]
pub struct Options {
    pub env: Vec<(String, String)>,
    pub wrapper: Vec<String>,
    pub args: Vec<String>,
}

/// Launch options as Steam writes them: `NAME=value wrapper %command% --arg`. Without %command% the words after the
/// variables are game arguments when the first one starts with '-', else a wrapper.
pub fn launch_options(text: &str) -> Options {
    let mut words = words(text).into_iter().peekable();
    let mut o = Options::default();
    while let Some(w) = words.peek() {
        match w.split_once('=') {
            Some((k, v)) if !k.is_empty() && !k.starts_with('-') && k.chars().all(|c| c.is_ascii_alphanumeric() || c == '_') => {
                o.env.push((k.to_string(), v.to_string()));
                words.next();
            }
            _ => break,
        }
    }
    let rest: Vec<String> = words.collect();
    if let Some(at) = rest.iter().position(|w| w == "%command%") {
        o.wrapper = rest[..at].to_vec();
        o.args = rest[at + 1..].to_vec();
    } else if rest.first().is_some_and(|w| w.starts_with('-')) {
        o.args = rest;
    } else {
        o.wrapper = rest;
    }
    o
}

fn read_ini(path: &Path) -> Ini {
    Ini::parse(&std::fs::read_to_string(path).unwrap_or_default())
}

fn launch_env(install: &Path) -> Vec<(String, String)> {
    std::fs::read_to_string(install.join("launch.env"))
        .unwrap_or_default()
        .lines()
        .filter(|l| !l.trim_start().starts_with('#'))
        .filter_map(|l| l.split_once('='))
        .map(|(k, v)| (k.trim().to_string(), v.trim().to_string()))
        .collect()
}

/// (NXRT_XC2_FPS, NXRT_NVN_PRESENT_INTERVAL_HZ) of [xc2] fps; 0 and 30 keep the 30 Hz cadence.
fn fps_env(value: Option<&str>) -> (String, String) {
    match value.map(str::trim) {
        Some("0") | Some("30") => ("0".into(), "30".into()),
        Some(v) => match v.parse::<u32>() {
            Ok(n) if (31..=240).contains(&n) => (n.to_string(), n.to_string()),
            _ => ("60".into(), "60".into()),
        },
        None => ("60".into(), "60".into()),
    }
}

/// A folder named in nxrt.ini (relative to the install folder), or the default one.
fn folder(ini: &Ini, install: &Path, key: &str, default: &str) -> String {
    let value = ini.get("fs", key).unwrap_or_default();
    let path = if value.trim().is_empty() { install.join(default) } else { install.join(expand(&value)) };
    path.to_string_lossy().into_owned()
}

pub fn exe_path(install: &Path) -> PathBuf {
    install.join("xc2_boot")
}

pub fn plan(install: &Path, safe_mode: bool, options: &str, stamp: u64) -> Plan {
    let ini = read_ini(&install.join("nxrt.ini"));
    let options = launch_options(options);
    let log = install.join("work/logs").join(format!("play-{stamp}.log"));
    let text = |p: &Path| p.to_string_lossy().into_owned();

    let mut argv = options.wrapper;
    argv.push(text(&exe_path(install)));
    for a in ["--exefs", &text(&install.join("exefs")), "--link", "host", "--gfx", "window", "--log", &text(&log)] {
        argv.push(a.to_string());
    }
    argv.extend(options.args);

    let mut env = vec![("NXRT_LOG".to_string(), text(&log))];
    env.extend(launch_env(install));
    let mut set = |k: &str, v: String| env.push((k.to_string(), v));
    set("NXRT_INI", text(&install.join("nxrt.ini")));
    if let Some(lang) = ini.get("system", "language").filter(|v| !v.trim().is_empty()) {
        set("NXRT_SYSTEM_LANGUAGE", lang.trim().to_string());
    }
    let (fps, hz) = fps_env(ini.get("xc2", "fps").as_deref());
    set("NXRT_XC2_FPS", fps);
    set("NXRT_NVN_PRESENT_INTERVAL_HZ", hz);
    set("NXRT_FS_ROMFS", folder(&ini, install, "romfs", "romfs"));
    set("NXRT_FS_SAVE_DIR", folder(&ini, install, "save_dir", "save"));
    set("NXRT_NVN_SHADER_CACHE", text(&install.join("shader_cache/spirv")));
    set("NXRT_NVN_DUMP_MISSING", text(&install.join("work/missing")));
    let dlc = install.join("game/dlc-301");
    if dlc.is_dir() {
        set("NXRT_AOC_DIR", text(&dlc));
    }
    if safe_mode {
        // a folder that does not exist: no mods and no cheats, without touching nxrt.ini
        set("NXRT_FS_MODS", "__safe_mode_no_mods__".to_string());
    }
    // the player's own variables come last, so they win
    env.extend(options.env);
    Plan { argv, env, cwd: install.to_path_buf(), log }
}

fn has_missing_blocks(dir: &Path) -> bool {
    std::fs::read_dir(dir).is_ok_and(|rd| {
        rd.flatten().any(|e| {
            let name = e.file_name().to_string_lossy().into_owned();
            name.starts_with("code_") && name.ends_with(".bin")
        })
    })
}

/// The command that translates the blocks the game dumped because the shader cache had none ([nvn] dump_missing).
/// None when there is nothing to do or no translator.
pub fn fill_command(repo: &Path, install: &Path) -> Option<Command> {
    let missing = install.join("work/missing");
    let tool = ["tools/shader/cache/build_cache.py", "tools/shader-cache/build_cache.py"]
        .iter()
        .map(|p| repo.join(p))
        .find(|p| p.is_file())?;
    let harness = repo.join("tools/spirv_harness/spirv_harness");
    if !harness.is_file() || !has_missing_blocks(&missing) {
        return None;
    }
    let mut c = crate::config::python(repo);
    c.arg(tool)
        .arg("--blocks")
        .arg(missing)
        .arg("--cache")
        .arg(install.join("shader_cache/spirv"))
        .arg("--harness")
        .arg(harness)
        .args(["--jobs", "4", "--no-val"])
        .current_dir(install);
    Some(c)
}

fn fresh_reports(dir: &Path, started: SystemTime) -> Vec<PathBuf> {
    REPORT_FILES
        .iter()
        .map(|n| dir.join(n))
        .filter(|p| {
            std::fs::metadata(p)
                .and_then(|m| m.modified())
                .is_ok_and(|m| m + Duration::from_secs(2) >= started)
        })
        .collect()
}

/// The first lines of the fatal report; else the last error lines of the log.
fn explain(reports: &[PathBuf], log: &Path) -> Vec<String> {
    let fatal = reports.iter().find(|p| p.ends_with("fefw_fatal.txt"));
    if let Some(text) = fatal.and_then(|p| std::fs::read_to_string(p).ok()) {
        let lines: Vec<String> = text.lines().map(str::trim).filter(|l| !l.is_empty()).take(6).map(String::from).collect();
        if !lines.is_empty() {
            return lines;
        }
    }
    let mut errors: Vec<String> = tail(log, 400).into_iter().filter(|l| l.contains(" E ")).collect();
    errors.drain(..errors.len().saturating_sub(5));
    errors
}

/// The last `max` lines of a file, reading at most its last 256 KiB.
pub fn tail(path: &Path, max: usize) -> Vec<String> {
    use std::io::{Read, Seek, SeekFrom};
    let Ok(mut f) = std::fs::File::open(path) else { return Vec::new() };
    let len = f.metadata().map(|m| m.len()).unwrap_or(0);
    let from = len.saturating_sub(256 * 1024);
    let mut bytes = Vec::new();
    if f.seek(SeekFrom::Start(from)).is_err() || f.read_to_end(&mut bytes).is_err() {
        return Vec::new();
    }
    let text = String::from_utf8_lossy(&bytes);
    let mut lines: Vec<String> = text.lines().map(String::from).collect();
    if from > 0 && !lines.is_empty() {
        lines.remove(0); // cut in the middle
    }
    lines.drain(..lines.len().saturating_sub(max));
    lines
}

/// Runs one game session on the calling thread.
pub fn run(install: &Path, repo: Option<&Path>, safe_mode: bool, options: &str, stopper: &Stopper, tx: &Sender<Event>, wake: &dyn Fn()) {
    let started = SystemTime::now();
    let stamp = started.duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
    let plan = plan(install, safe_mode, options, stamp);
    let send = |e: Event| {
        let _ = tx.send(e);
        wake();
    };
    let failed = |error: String| Outcome { error, log: plan.log.clone(), ..Outcome::default() };

    let logs = install.join("work/logs");
    if let Err(e) = std::fs::create_dir_all(&logs) {
        return send(Event::Ended(failed(e.to_string())));
    }
    // The preload pack is read before the loose .spv files: an old one hides replaced shaders (as on Windows).
    for pack in ["spirv.preload.pack", "spirv.preload.pack.new"] {
        let _ = std::fs::remove_file(install.join("shader_cache").join(pack));
    }
    let mut command = Command::new(&plan.argv[0]);
    command.args(&plan.argv[1..]).current_dir(&plan.cwd).envs(plan.env.iter().map(|(k, v)| (k, v)));
    // The runtime writes its own log; stdout and stderr carry what cannot reach it (a start-up abort).
    let out = logs.join(format!("play-{stamp}.out.txt"));
    if let Ok(file) = std::fs::File::create(&out) {
        if let Ok(second) = file.try_clone() {
            command.stdout(Stdio::from(second));
        }
        command.stderr(Stdio::from(file));
    }
    let mut child = match proc::spawn(&mut command, stopper) {
        Ok(c) => c,
        Err(e) => return send(Event::Ended(failed(format!("{}: {e}", plan.argv[0])))),
    };
    send(Event::Started);
    let status = match proc::wait(&mut child, stopper) {
        Ok(s) => s,
        Err(e) => return send(Event::Ended(failed(e.to_string()))),
    };
    let stopped = stopper.asked();

    // This is the only way the cache grows past the archive scan: those variants are built by the game at run time.
    if let Some(mut fill) = repo.and_then(|r| fill_command(r, install)) {
        send(Event::FillingShaders);
        if let Ok(file) = std::fs::File::create(logs.join("fill-cache.log")) {
            if let Ok(second) = file.try_clone() {
                fill.stdout(Stdio::from(second));
            }
            fill.stderr(Stdio::from(file));
        }
        let _ = fill.status();
    }

    let reports = fresh_reports(install, started);
    let crashed = !stopped && (!status.success() || !reports.is_empty());
    let mut detail = if crashed { explain(&reports, &plan.log) } else { Vec::new() };
    if crashed && detail.is_empty() {
        detail = tail(&out, 6);
    }
    send(Event::Ended(Outcome {
        ok: !crashed,
        stopped,
        code: status.code(),
        signal: status.signal(),
        reports,
        detail,
        log: plan.log.clone(),
        error: String::new(),
    }));
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("xc2-launcher-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        dir
    }

    fn value<'a>(plan: &'a Plan, key: &str) -> Option<&'a str> {
        plan.env.iter().rev().find(|(k, _)| k == key).map(|(_, v)| v.as_str())
    }

    #[test]
    fn launch_options_like_steam() {
        let o = launch_options("DXVK_HUD=1 SDL_VIDEODRIVER=x11 gamemoderun mangohud %command% --flag \"a b\"");
        assert_eq!(o.env.len(), 2);
        assert_eq!(o.wrapper, ["gamemoderun", "mangohud"]);
        assert_eq!(o.args, ["--flag", "a b"]);
        assert_eq!(launch_options("--x=1 2").args, ["--x=1", "2"]);
        assert_eq!(launch_options("mangohud").wrapper, ["mangohud"]);
        assert_eq!(launch_options(""), Options::default());
    }

    #[test]
    fn plan_reads_the_install_folder() {
        let dir = temp("plan");
        std::fs::write(dir.join("launch.env"), "# c\nNXRT_XC2_FPS=60\nNXRT_X=1\n").unwrap();
        std::fs::write(dir.join("nxrt.ini"), "[xc2]\nfps = 30\n[system]\nlanguage = Italian\n[fs]\nsave_dir = my saves\n").unwrap();
        let p = plan(&dir, true, "NXRT_X=2 gamemoderun", 7);
        assert_eq!(p.argv[0], "gamemoderun");
        assert!(p.argv[1].ends_with("/xc2_boot"));
        assert_eq!(value(&p, "NXRT_XC2_FPS"), Some("0"));
        assert_eq!(value(&p, "NXRT_NVN_PRESENT_INTERVAL_HZ"), Some("30"));
        assert_eq!(value(&p, "NXRT_SYSTEM_LANGUAGE"), Some("Italian"));
        assert_eq!(value(&p, "NXRT_X"), Some("2"));
        assert_eq!(value(&p, "NXRT_FS_MODS"), Some("__safe_mode_no_mods__"));
        assert_eq!(value(&p, "NXRT_FS_SAVE_DIR"), Some(dir.join("my saves").to_str().unwrap()));
        assert_eq!(value(&p, "NXRT_FS_ROMFS"), Some(dir.join("romfs").to_str().unwrap()));
        assert!(p.log.ends_with("work/logs/play-7.log"));
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn a_session_reports_its_end() {
        use std::os::unix::fs::PermissionsExt;
        let dir = temp("run");
        let exe = exe_path(&dir);
        std::fs::write(&exe, "#!/bin/sh\necho 'cannot start: test' > fefw_fatal.txt\nexit 4\n").unwrap();
        std::fs::set_permissions(&exe, std::fs::Permissions::from_mode(0o755)).unwrap();
        let (tx, rx) = std::sync::mpsc::channel();
        run(&dir, None, false, "", &Stopper::default(), &tx, &|| {});
        let end = rx.try_iter().find_map(|e| match e {
            Event::Ended(o) => Some(o),
            _ => None,
        });
        let end = end.expect("an end event");
        assert!(!end.ok);
        assert_eq!(end.code, Some(4));
        assert_eq!(end.detail, ["cannot start: test"]);
        std::fs::remove_dir_all(dir).unwrap();
    }
}
