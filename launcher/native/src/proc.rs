// SPDX-License-Identifier: GPL-3.0-or-later
//! Child processes: each one leads its own process group, so "stop" reaches the compilers and wrappers under it.

use std::io::{BufRead, BufReader, Read};
use std::os::unix::process::CommandExt;
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicI32, Ordering};
use std::sync::mpsc::Sender;
use std::sync::Arc;
use std::time::Duration;

/// The group of the running tied child (0: none), where a signal handler can read it.
static TIED_GROUP: AtomicI32 = AtomicI32::new(0);

extern "C" fn end_with_launcher(sig: libc::c_int) {
    let group = TIED_GROUP.load(Ordering::SeqCst);
    // SAFETY: killpg, signal and raise are async-signal-safe.
    unsafe {
        if group > 0 {
            libc::killpg(group, libc::SIGTERM);
        }
        libc::signal(sig, libc::SIG_DFL);
        libc::raise(sig);
    }
}

/// Ctrl+C, a closed terminal or a logout must not leave a tied child (the build) running on its own.
pub fn watch_signals() {
    for sig in [libc::SIGINT, libc::SIGTERM, libc::SIGHUP] {
        // SAFETY: the handler only touches an atomic and async-signal-safe calls.
        unsafe {
            libc::signal(sig, end_with_launcher as extern "C" fn(libc::c_int) as libc::sighandler_t);
        }
    }
}

/// A handle to stop a child from the UI thread while another thread waits for it.
#[derive(Clone, Default)]
pub struct Stopper {
    group: Arc<AtomicI32>,
    asked: Arc<AtomicBool>,
    tied: bool,
}

impl Stopper {
    /// For a child that must not outlive the launcher.
    pub fn tied() -> Stopper {
        Stopper { tied: true, ..Stopper::default() }
    }

    pub fn asked(&self) -> bool {
        self.asked.load(Ordering::SeqCst)
    }

    /// SIGTERM now, SIGKILL five seconds later if the same group is still running.
    pub fn stop(&self) {
        self.asked.store(true, Ordering::SeqCst);
        let group = self.group.load(Ordering::SeqCst);
        if group <= 0 {
            return;
        }
        signal(group, libc::SIGTERM);
        let current = self.group.clone();
        std::thread::spawn(move || {
            std::thread::sleep(Duration::from_secs(5));
            if current.load(Ordering::SeqCst) == group {
                signal(group, libc::SIGKILL);
            }
        });
    }

    /// SIGKILL at once, for when the launcher itself is closing.
    pub fn kill(&self) {
        self.asked.store(true, Ordering::SeqCst);
        let group = self.group.load(Ordering::SeqCst);
        if group > 0 {
            signal(group, libc::SIGKILL);
        }
    }
}

fn signal(group: i32, sig: i32) {
    // SAFETY: killpg only takes two integers; a group that is already gone is an ESRCH we ignore.
    unsafe {
        libc::killpg(group, sig);
    }
}

/// Starts `command` as a group leader that `stopper` can reach. Fails if a stop was asked before it started.
pub fn spawn(command: &mut Command, stopper: &Stopper) -> std::io::Result<Child> {
    if stopper.asked() {
        return Err(std::io::Error::other("stopped"));
    }
    let child = command.process_group(0).stdin(Stdio::null()).spawn()?;
    stopper.group.store(child.id() as i32, Ordering::SeqCst);
    if stopper.tied {
        TIED_GROUP.store(child.id() as i32, Ordering::SeqCst);
    }
    Ok(child)
}

pub fn wait(child: &mut Child, stopper: &Stopper) -> std::io::Result<std::process::ExitStatus> {
    let status = child.wait();
    stopper.group.store(0, Ordering::SeqCst);
    if stopper.tied {
        TIED_GROUP.store(0, Ordering::SeqCst);
    }
    status
}

fn forward(pipe: impl Read + Send + 'static, tx: Sender<String>, wake: impl Fn() + Send + 'static) -> std::thread::JoinHandle<()> {
    std::thread::spawn(move || {
        let mut reader = BufReader::new(pipe);
        let mut buf = Vec::new();
        loop {
            buf.clear();
            match reader.read_until(b'\n', &mut buf) {
                Ok(0) | Err(_) => break,
                Ok(_) => {
                    let line = String::from_utf8_lossy(&buf);
                    if tx.send(line.trim_end_matches(['\r', '\n']).to_string()).is_err() {
                        break;
                    }
                    wake();
                }
            }
        }
    })
}

/// Runs `command` to the end, sending every line of stdout and stderr to `tx`.
pub fn stream(
    command: &mut Command,
    stopper: &Stopper,
    tx: &Sender<String>,
    wake: impl Fn() + Send + Clone + 'static,
) -> std::io::Result<std::process::ExitStatus> {
    let mut child = spawn(command.stdout(Stdio::piped()).stderr(Stdio::piped()), stopper)?;
    let readers = [
        child.stdout.take().map(|p| forward(p, tx.clone(), wake.clone())),
        child.stderr.take().map(|p| forward(p, tx.clone(), wake)),
    ];
    let status = wait(&mut child, stopper);
    for reader in readers.into_iter().flatten() {
        let _ = reader.join();
    }
    status
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::mpsc::channel;

    #[test]
    fn lines_of_both_pipes_arrive() {
        let (tx, rx) = channel();
        let mut c = Command::new("sh");
        c.args(["-c", "echo out; echo err >&2"]);
        assert!(stream(&mut c, &Stopper::default(), &tx, || {}).unwrap().success());
        let mut got: Vec<String> = rx.try_iter().collect();
        got.sort();
        assert_eq!(got, ["err", "out"]);
    }

    #[test]
    fn stop_ends_the_whole_group() {
        let stopper = Stopper::default();
        let other = stopper.clone();
        let (tx, _rx) = channel();
        std::thread::spawn(move || {
            std::thread::sleep(Duration::from_millis(300));
            other.stop();
        });
        let started = std::time::Instant::now();
        let mut c = Command::new("sh");
        // the grandchild keeps the pipe open: stream() only returns when it is gone too
        c.args(["-c", "sleep 30 & wait"]);
        assert!(!stream(&mut c, &stopper, &tx, || {}).unwrap().success());
        assert!(started.elapsed() < Duration::from_secs(10));
    }
}
