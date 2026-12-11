// SPDX-License-Identifier: GPL-3.0-or-later
//! The window: Play, Install, Settings, Log.

use crate::config::{self, expand, Config};
use crate::proc::Stopper;
use crate::settings::{self, Kind};
use crate::{game, setup};
use eframe::egui::{self, Color32, RichText};
use egui_file_dialog::FileDialog;
use std::collections::VecDeque;
use std::path::{Path, PathBuf};
use std::process::{Command, ExitStatus};
use std::sync::mpsc::{channel, Receiver};
use std::time::{Duration, Instant};

const ACCENT: Color32 = Color32::from_rgb(86, 190, 214);
const GOOD: Color32 = Color32::from_rgb(110, 200, 130);
const BAD: Color32 = Color32::from_rgb(235, 110, 100);
const KEPT_LINES: usize = 4000;

#[derive(Clone, Copy, PartialEq)]
struct Lang(bool);

impl Lang {
    fn t(self, it: &'static str, en: &'static str) -> &'static str {
        if self.0 { it } else { en }
    }
    fn pick(self, text: settings::Text) -> &'static str {
        self.t(text.0, text.1)
    }
}

#[derive(Clone, Copy, PartialEq)]
enum Tab {
    Play,
    Install,
    Settings,
    Log,
}

#[derive(Clone, Copy)]
enum Pick {
    Nup,
    Dump,
    Romfs,
    Install,
    Ryubing,
    Nxrecomp,
    Repo,
}

struct Picker {
    dialog: FileDialog,
    target: Option<Pick>,
}

impl Picker {
    fn open(&mut self, target: Pick, current: &str, folder: bool) {
        let current = expand(current);
        let start = current.ancestors().find(|p| p.is_dir() && !p.as_os_str().is_empty()).map(Path::to_path_buf);
        self.dialog.config_mut().initial_directory = start.unwrap_or_else(|| expand("~"));
        self.target = Some(target);
        if folder {
            self.dialog.pick_directory();
        } else {
            self.dialog.pick_file();
        }
    }

    /// "label  [path________] [Browse…]"
    fn row(&mut self, ui: &mut egui::Ui, l: Lang, label: &str, value: &mut String, target: Pick, folder: bool) {
        ui.label(label);
        ui.horizontal(|ui| {
            let width = (ui.available_width() - 100.0).max(160.0);
            ui.add(egui::TextEdit::singleline(value).desired_width(width));
            if ui.button(l.t("Sfoglia…", "Browse…")).clicked() {
                self.open(target, value, folder);
            }
        });
        ui.end_row();
    }
}

#[derive(Clone, Copy, PartialEq)]
enum Job {
    Check,
    Install,
    /// the system packages, through pacman
    Packages,
}

struct SetupRun {
    lines: Receiver<String>,
    done: Receiver<std::io::Result<ExitStatus>>,
    stopper: Stopper,
    job: Job,
}

/// The question after unpacking: delete the .nup or keep it.
struct AskDelete {
    nup: PathBuf,
    size: u64,
    /// packages still only in the .nup
    others: u32,
}

#[derive(Default)]
struct SetupView {
    run: Option<SetupRun>,
    log: VecDeque<String>,
    progress: (u32, u32),
    step: String,
    detail: String,
    detail_read: Option<Instant>,
    /// the .nup this run unpacks
    nup: Option<PathBuf>,
    /// (part, bytes done, bytes in all) of the extraction
    extract: Option<(String, u64, u64)>,
    /// packages of the .nup that the installation does not unpack
    others: u32,
    /// (ok, message) of the last run
    result: Option<(bool, String)>,
    /// the command to type, when the packages could not be installed from here
    manual: Option<String>,
}

struct PlayRun {
    events: Receiver<game::Event>,
    stopper: Stopper,
    status: &'static str,
}

#[derive(Default)]
struct LogView {
    files: Vec<PathBuf>,
    selected: Option<PathBuf>,
    lines: Vec<String>,
}

pub struct App {
    config: Config,
    saved: Config,
    repo: Option<PathBuf>,
    tab: Tab,
    picker: Picker,
    setup: SetupView,
    play: Option<PlayRun>,
    outcome: Option<game::Outcome>,
    page: settings::Page,
    page_error: Option<String>,
    log: LogView,
    has_pacman: bool,
    menu: Option<(bool, String)>,
    ask_delete: Option<AskDelete>,
    /// (ok, message) after the answer
    deleted: Option<(bool, String)>,
}

impl App {
    pub fn new(cc: &eframe::CreationContext<'_>) -> App {
        let mut visuals = egui::Visuals::dark();
        visuals.selection.bg_fill = ACCENT.gamma_multiply(0.45);
        visuals.hyperlink_color = ACCENT;
        cc.egui_ctx.set_visuals(visuals);
        cc.egui_ctx.set_zoom_factor(1.1);

        let config = Config::load();
        let repo = config::find_repo(&config.repo);
        let page = settings::Page::load(&config.install_dir());
        let tab = if game::exe_path(&config.install_dir()).is_file() { Tab::Play } else { Tab::Install };
        App {
            saved: config.clone(),
            config,
            repo,
            tab,
            picker: Picker { dialog: FileDialog::new(), target: None },
            setup: SetupView::default(),
            play: None,
            outcome: None,
            page,
            page_error: None,
            log: LogView::default(),
            has_pacman: Path::new("/usr/bin/pacman").is_file(),
            menu: None,
            ask_delete: None,
            deleted: None,
        }
    }

    fn lang(&self) -> Lang {
        Lang(self.config.lang == "it")
    }

    fn open_tab(&mut self, tab: Tab) {
        self.tab = tab;
        match tab {
            // the game may have rewritten its files since the page was read
            Tab::Settings if !self.page.changed() => self.page = settings::Page::load(&self.config.install_dir()),
            Tab::Log => self.refresh_logs(),
            _ => {}
        }
    }

    fn persist(&mut self) {
        if self.config != self.saved {
            if let Err(e) = self.config.save() {
                eprintln!("xc2-launcher: cannot save {}: {e}", config::config_file().display());
            }
            if self.config.install != self.saved.install {
                self.page = settings::Page::load(&self.config.install_dir());
                self.outcome = None;
            }
            if self.config.repo != self.saved.repo {
                self.repo = config::find_repo(&self.config.repo);
            }
            self.saved = self.config.clone();
        }
    }

    // ---- setup ----------------------------------------------------------------------------------------------------

    fn start_setup(&mut self, ctx: &egui::Context, check: bool) {
        let l = self.lang();
        let Some(repo) = self.repo.clone() else {
            let message = l.t("Non trovo la cartella del progetto: indicala in Avanzate.", "Cannot find the project folder: set it under Advanced.");
            self.setup.result = Some((false, message.into()));
            return;
        };
        let command = match setup::command(&repo, &self.config, check) {
            Ok(c) => c,
            Err(what) => {
                let message = if what == "nup" {
                    l.t("Scegli il file .nup della tua copia.", "Choose the .nup file of your copy.")
                } else {
                    l.t("Scegli la cartella del tuo dump.", "Choose the folder of your dump.")
                };
                self.setup.result = Some((false, message.into()));
                return;
            }
        };
        // a build must not outlive the launcher
        self.run(ctx, command, Stopper::tied(), if check { Job::Check } else { Job::Install });
        if !check && self.config.source == "nup" {
            self.setup.nup = Some(expand(&self.config.nup));
            self.deleted = None;
        }
    }

    fn start_packages(&mut self, ctx: &egui::Context) {
        let packages = self.repo.as_deref().map(setup::packages).unwrap_or_default();
        if packages.is_empty() {
            let l = self.lang();
            let message = l.t("Non trovo la cartella del progetto: indicala in Avanzate.", "Cannot find the project folder: set it under Advanced.");
            self.setup.result = Some((false, message.into()));
            return;
        }
        // never tied: pacman must not be interrupted halfway
        self.run(ctx, setup::packages_command(&packages), Stopper::default(), Job::Packages);
    }

    fn run(&mut self, ctx: &egui::Context, mut command: Command, stopper: Stopper, job: Job) {
        let (line_tx, lines) = channel();
        let (done_tx, done) = channel();
        let (thread_stopper, wake) = (stopper.clone(), ctx.clone());
        std::thread::spawn(move || {
            let repaint = wake.clone();
            let status = crate::proc::stream(&mut command, &thread_stopper, &line_tx, move || repaint.request_repaint());
            let _ = done_tx.send(status);
            wake.request_repaint();
        });
        self.setup = SetupView { run: Some(SetupRun { lines, done, stopper, job }), ..SetupView::default() };
    }

    fn poll_setup(&mut self, ctx: &egui::Context) {
        let l = self.lang();
        let install = self.config.install_dir();
        let view = &mut self.setup;
        let Some(run) = &view.run else { return };
        // done first: the lines of a finished run are all in the channel already
        let done = run.done.try_recv().ok();
        let job = run.job;
        let check = job == Job::Check;
        let stopped = run.stopper.asked();
        for line in run.lines.try_iter() {
            match setup::parse(&line) {
                setup::Line::Progress(done, total) => {
                    view.progress = (done, total);
                    continue;
                }
                setup::Line::Extract { part, done, total } => {
                    view.extract = Some((part.to_string(), done, total));
                    continue;
                }
                setup::Line::Packages(others) => {
                    view.others = others;
                    continue;
                }
                setup::Line::Extracted => {
                    if let Some(nup) = view.nup.clone() {
                        let kept = nup.to_string_lossy() == self.config.keep_nup;
                        if let (false, Ok(meta)) = (kept, std::fs::metadata(&nup)) {
                            self.ask_delete = Some(AskDelete { nup, size: meta.len(), others: view.others });
                        }
                    }
                    continue;
                }
                setup::Line::Step(name) => {
                    view.step = name.to_string();
                    view.detail.clear();
                    view.extract = None;
                }
                setup::Line::Text => {}
            }
            if view.log.len() == KEPT_LINES {
                view.log.pop_front();
            }
            view.log.push_back(line);
        }
        if job == Job::Install && view.detail_read.is_none_or(|t| t.elapsed() > Duration::from_millis(500)) {
            view.detail = setup::detail(&install);
            view.detail_read = Some(Instant::now());
        }
        let Some(status) = done else {
            ctx.request_repaint_after(Duration::from_millis(600));
            return;
        };
        let ok = matches!(&status, Ok(s) if s.success());
        if job == Job::Packages {
            let message = if ok {
                l.t("Pacchetti installati: ora premi Installa.", "Packages installed: now press Install.")
            } else {
                view.manual = self.repo.as_deref().map(|repo| setup::packages_line(&setup::packages(repo)));
                l.t(
                    "Non sono riuscito a installarli da qui. Esegui questo comando in un terminale (se pacman non trova un file, prima: sudo pacman -Syu).",
                    "They could not be installed from here. Run this command in a terminal (if pacman cannot find a file, first: sudo pacman -Syu).",
                )
            };
            view.result = Some((ok, message.into()));
            view.run = None;
            return;
        }
        // the engine's own words about the step that failed (status.json is only this run's: setup.py rewrites it)
        let why = if ok || check || stopped { String::new() } else { setup::failure(&install) };
        let mut message = match status {
            _ if stopped => l.t("Interrotto.", "Stopped.").to_string(),
            Ok(s) if s.success() && check => l.t("Ci sono tutti gli strumenti.", "All the tools are there.").to_string(),
            Ok(s) if s.success() => l.t("Installazione completata: puoi giocare.", "Installed: you can play.").to_string(),
            Ok(_) if check && self.has_pacman && !self.repo.as_deref().is_some_and(setup::self_contained) => l
                .t("Manca qualcosa (vedi sotto): premi Installa pacchetti di sistema.", "Something is missing (see below): press Install system packages.")
                .to_string(),
            Ok(_) if check => l.t("Manca qualcosa: vedi sotto.", "Something is missing: see below.").to_string(),
            Ok(_) => l.t("Installazione non riuscita: vedi le ultime righe.", "The installation failed: see the last lines.").to_string(),
            Err(e) => format!("python3: {e}"),
        };
        if !why.is_empty() {
            message = format!("{}: {why}", l.t("Installazione non riuscita", "The installation failed"));
            if view.step == "translator" {
                message.push_str(l.t(
                    "\nSe l'hai già scaricato: Avanzate > Archivio Ryubing.",
                    "\nIf you already downloaded it: Advanced > Ryubing archive.",
                ));
            }
        }
        view.result = Some((ok, message));
        view.run = None;
        view.detail.clear();
        view.extract = None;
        if !check {
            self.page = settings::Page::load(&install);
        }
    }

    fn delete_question(&mut self, ctx: &egui::Context) {
        let l = self.lang();
        let Some(ask) = &self.ask_delete else { return };
        let mut answer = None;
        egui::Modal::new(egui::Id::unique("delete-nup")).show(ctx, |ui| {
            ui.set_width(460.0);
            ui.heading(l.t("Estrazione completata", "Unpacking finished"));
            ui.add_space(6.0);
            let size = setup::size_text(ask.size, l.0);
            ui.label(format!(
                "{} {size}.",
                l.t("Il gioco è stato estratto e verificato. Vuoi eliminare il file .nup? Libereresti", "The game is unpacked and verified. Delete the .nup file? That frees")
            ));
            ui.label(RichText::new(ask.nup.to_string_lossy()).weak().small());
            if ask.others > 0 {
                ui.add_space(6.0);
                ui.colored_label(
                    BAD,
                    format!(
                        "{} {}. {}",
                        l.t("Attenzione: il file contiene altri pacchetti non estratti (DLC compresi):", "Warning: the file holds other packages that were not unpacked (DLC among them):"),
                        ask.others,
                        l.t("Se lo elimini li perdi.", "Deleting it loses them.")
                    ),
                );
            }
            ui.add_space(10.0);
            ui.horizontal(|ui| {
                if ui.button(l.t("Tieni il file", "Keep the file")).clicked() {
                    answer = Some(false);
                }
                let delete = egui::Button::new(RichText::new(l.t("Elimina definitivamente", "Delete permanently")).color(BAD));
                if ui.add(delete).clicked() {
                    answer = Some(true);
                }
            });
        });
        let Some(delete) = answer else { return };
        let Some(ask) = self.ask_delete.take() else { return };
        if !delete {
            self.config.keep_nup = ask.nup.to_string_lossy().into_owned();
            return;
        }
        self.deleted = Some(match std::fs::remove_file(&ask.nup) {
            Ok(()) => {
                // the next Install / update goes on from the unpacked files
                self.config.source = "none".into();
                self.config.nup.clear();
                (true, l.t("File .nup eliminato.", "The .nup file was deleted.").to_string())
            }
            Err(e) => (false, format!("{}: {e}", l.t("Non riesco a eliminare il .nup", "The .nup could not be deleted"))),
        });
    }

    // ---- play -----------------------------------------------------------------------------------------------------

    fn start_game(&mut self, ctx: &egui::Context) {
        let install = self.config.install_dir();
        let repo = self.repo.clone();
        let (safe_mode, options) = (self.config.safe_mode, self.config.launch_options.clone());
        let (tx, events) = channel();
        let stopper = Stopper::default();
        let (thread_stopper, wake) = (stopper.clone(), ctx.clone());
        std::thread::spawn(move || {
            game::run(&install, repo.as_deref(), safe_mode, &options, &thread_stopper, &tx, &|| wake.request_repaint());
        });
        self.outcome = None;
        let status = self.lang().t("Avvio…", "Starting…");
        self.play = Some(PlayRun { events, stopper, status });
    }

    fn poll_game(&mut self, ctx: &egui::Context) {
        let l = self.lang();
        let Some(run) = &mut self.play else { return };
        let mut ended = None;
        for event in run.events.try_iter() {
            match event {
                game::Event::Started => {
                    run.status = l.t("Il gioco è in esecuzione.", "The game is running.");
                    if self.config.minimize {
                        ctx.send_viewport_cmd(egui::ViewportCommand::Minimized(true));
                    }
                }
                game::Event::FillingShaders => {
                    run.status = l.t("Traduco gli shader mancanti…", "Translating the missing shaders…");
                }
                game::Event::Ended(outcome) => ended = Some(outcome),
            }
        }
        if let Some(outcome) = ended {
            if self.config.minimize {
                ctx.send_viewport_cmd(egui::ViewportCommand::Minimized(false));
                ctx.send_viewport_cmd(egui::ViewportCommand::Focus);
            }
            self.outcome = Some(outcome);
            self.play = None;
            // controls.ini appears on the first run
            if !self.page.changed() {
                self.page = settings::Page::load(&self.config.install_dir());
            }
        }
    }

    fn play_tab(&mut self, ui: &mut egui::Ui) {
        let l = self.lang();
        let install = self.config.install_dir();
        let built = game::exe_path(&install).is_file();
        let checks = [
            (built, l.t("Gioco compilato per Linux", "Game built for Linux")),
            (install.join("nxrt.ini").is_file(), l.t("Impostazioni", "Settings")),
            (install.join("shader_cache/spirv/results.tsv").is_file(), l.t("Shader tradotti", "Shaders translated")),
        ];
        ui.add_space(12.0);
        ui.vertical_centered(|ui| {
            ui.heading("Xenoblade Chronicles 2 — Switch 2 Edition");
            ui.label(RichText::new(install.to_string_lossy()).weak());
            ui.add_space(16.0);
            let size = egui::vec2(240.0, 56.0);
            match &self.play {
                Some(run) => {
                    let stop = egui::Button::new(RichText::new(l.t("⏹  Ferma", "⏹  Stop")).size(22.0)).min_size(size);
                    if ui.add(stop).clicked() {
                        run.stopper.stop();
                    }
                    ui.add_space(8.0);
                    ui.horizontal(|ui| {
                        ui.add_space((ui.available_width() - 260.0).max(0.0) / 2.0);
                        ui.spinner();
                        ui.label(run.status);
                    });
                }
                None => {
                    let play = egui::Button::new(RichText::new(l.t("▶  Gioca", "▶  Play")).size(22.0).color(Color32::BLACK))
                        .fill(ACCENT)
                        .min_size(size);
                    let ready = built && self.setup.run.is_none();
                    if ui.add_enabled(ready, play).clicked() {
                        self.start_game(ui.ctx());
                    }
                    if !built {
                        ui.add_space(8.0);
                        if ui.link(l.t("Prima installa il gioco >", "Install the game first >")).clicked() {
                            self.open_tab(Tab::Install);
                        }
                    }
                }
            }
        });
        ui.add_space(16.0);
        ui.horizontal_wrapped(|ui| {
            for (ok, text) in checks {
                let (mark, color) = if ok { ("✔", GOOD) } else { ("✖", BAD) };
                ui.colored_label(color, mark);
                ui.label(text);
                ui.add_space(16.0);
            }
        });
        ui.separator();
        ui.checkbox(&mut self.config.safe_mode, l.t("Modalità sicura (senza mod e cheat)", "Safe mode (no mods or cheats)"));
        ui.checkbox(&mut self.config.minimize, l.t("Riduci il launcher a icona mentre giochi", "Minimise the launcher while playing"));
        ui.add_space(6.0);
        ui.label(l.t("Opzioni di avvio (come su Steam)", "Launch options (as in Steam)"));
        ui.add(
            egui::TextEdit::singleline(&mut self.config.launch_options)
                .hint_text("SDL_VIDEODRIVER=x11 gamemoderun mangohud %command%")
                .desired_width(f32::INFINITY),
        );
        ui.add_space(6.0);
        if ui.button(l.t("Aggiungi al menu delle applicazioni", "Add to the applications menu")).clicked() {
            self.menu = Some(match crate::install_desktop() {
                Ok(file) => (true, format!("{} {}", l.t("Voce creata:", "Entry created:"), file.display())),
                Err(e) => (false, e.to_string()),
            });
        }
        if let Some((ok, message)) = &self.menu {
            ui.colored_label(if *ok { GOOD } else { BAD }, message);
        }
        if let Some(outcome) = self.outcome.clone() {
            ui.add_space(12.0);
            self.outcome_box(ui, l, &outcome);
        }
    }

    fn outcome_box(&mut self, ui: &mut egui::Ui, l: Lang, o: &game::Outcome) {
        egui::Frame::group(ui.style()).show(ui, |ui| {
            ui.set_width(ui.available_width());
            let title = if !o.error.is_empty() {
                format!("{}: {}", l.t("Impossibile avviare il gioco", "The game could not be started"), o.error)
            } else if o.stopped {
                l.t("Gioco fermato.", "Game stopped.").to_string()
            } else if o.ok {
                l.t("Il gioco si è chiuso normalmente.", "The game closed normally.").to_string()
            } else if let Some(signal) = o.signal {
                format!("{} {signal}.", l.t("Il gioco è andato in crash: segnale", "The game crashed: signal"))
            } else {
                format!("{} {}.", l.t("Il gioco è uscito con errore, codice", "The game failed with code"), o.code.unwrap_or(-1))
            };
            ui.colored_label(if o.ok { GOOD } else { BAD }, title);
            for line in &o.detail {
                ui.label(RichText::new(line).monospace().small());
            }
            ui.horizontal_wrapped(|ui| {
                for path in o.reports.iter().chain([&o.log]) {
                    let name = path.file_name().unwrap_or_default().to_string_lossy().into_owned();
                    if path.is_file() && ui.button(name).clicked() {
                        self.open_tab(Tab::Log);
                        self.select_log(path.clone());
                    }
                }
            });
        });
    }

    // ---- install --------------------------------------------------------------------------------------------------

    fn install_tab(&mut self, ui: &mut egui::Ui) {
        let l = self.lang();
        let busy = self.setup.run.is_some() || self.play.is_some();
        ui.add_enabled_ui(!busy, |ui| {
            ui.horizontal(|ui| {
                ui.label(l.t("Da dove:", "Source:"));
                for (value, label) in [
                    ("nup", l.t("File .nup", ".nup file")),
                    ("dump", l.t("Cartella del dump", "Dump folder")),
                    ("none", l.t("Già estratto", "Already unpacked")),
                ] {
                    ui.selectable_value(&mut self.config.source, value.to_string(), label);
                }
            });
            egui::Grid::new("sources").num_columns(2).spacing([12.0, 8.0]).show(ui, |ui| {
                match self.config.source.as_str() {
                    "nup" => self.picker.row(ui, l, l.t("File .nup", ".nup file"), &mut self.config.nup, Pick::Nup, false),
                    "dump" => {
                        self.picker.row(ui, l, l.t("Dump (exefs)", "Dump (exefs)"), &mut self.config.dump, Pick::Dump, true);
                        self.picker.row(ui, l, l.t("romfs (se altrove)", "romfs (if elsewhere)"), &mut self.config.romfs, Pick::Romfs, true);
                    }
                    _ => {}
                }
                self.picker.row(ui, l, l.t("Installa in", "Install into"), &mut self.config.install, Pick::Install, true);
            });
            egui::CollapsingHeader::new(l.t("Avanzate", "Advanced")).show(ui, |ui| {
                ui.label(
                    RichText::new(l.t(
                        "Se un download è bloccato, scarica l'archivio indicato in tools/setup/deps.lock.json e selezionalo qui.",
                        "If a download is blocked, fetch the archive named in tools/setup/deps.lock.json and select it here.",
                    ))
                    .weak(),
                );
                egui::Grid::new("advanced").num_columns(2).spacing([12.0, 8.0]).show(ui, |ui| {
                    self.picker.row(ui, l, l.t("Archivio Ryubing", "Ryubing archive"), &mut self.config.ryubing, Pick::Ryubing, false);
                    self.picker.row(ui, l, l.t("Archivio nxrecomp", "nxrecomp archive"), &mut self.config.nxrecomp, Pick::Nxrecomp, false);
                    self.picker.row(ui, l, l.t("Cartella del progetto", "Project folder"), &mut self.config.repo, Pick::Repo, true);
                    ui.label(l.t("Processi di build (0 = auto)", "Build jobs (0 = auto)"));
                    ui.add(egui::DragValue::new(&mut self.config.jobs).range(0..=128));
                    ui.end_row();
                });
                if let Some(repo) = &self.repo {
                    ui.label(RichText::new(repo.to_string_lossy()).weak().small());
                }
            });
        });
        ui.add_space(8.0);
        ui.horizontal(|ui| {
            if self.has_pacman && !self.repo.as_deref().is_some_and(setup::self_contained) {
                let button = egui::Button::new(l.t("Installa pacchetti di sistema", "Install system packages"));
                if ui.add_enabled(!busy, button).clicked() {
                    self.start_packages(ui.ctx());
                }
            }
            if ui.add_enabled(!busy, egui::Button::new(l.t("Controlla requisiti", "Check requirements"))).clicked() {
                self.start_setup(ui.ctx(), true);
            }
            let install = egui::Button::new(RichText::new(l.t("Installa / aggiorna", "Install / update")).color(Color32::BLACK)).fill(ACCENT);
            if ui.add_enabled(!busy, install).clicked() {
                self.start_setup(ui.ctx(), false);
            }
            if let Some(run) = &self.setup.run {
                // no way out of a pacman transaction
                if run.job != Job::Packages && ui.button(l.t("Annulla", "Cancel")).clicked() {
                    run.stopper.stop();
                }
                ui.spinner();
            }
        });
        let view = &self.setup;
        let (done, total) = view.progress;
        if total > 0 {
            let name = match view.step.as_str() {
                "ingest" => l.t("estrazione", "unpacking"),
                "build" => l.t("compilazione del gioco", "building the game"),
                "translator" => l.t("traduttore degli shader", "shader translator"),
                "settings" => l.t("impostazioni", "settings"),
                "shaders" => l.t("shader (il passo più lungo)", "shaders (the long step)"),
                other => other,
            };
            let running = view.run.is_some();
            let (text, fraction) = if running || done < total {
                let step = format!("{} {}/{total} · {name}", l.t("passo", "step"), (done + 1).min(total));
                (step, (done as f32 + setup::fraction(&view.detail)) / total as f32)
            } else {
                (format!("{done}/{total} · {name}"), done as f32 / total as f32)
            };
            let (mut text, mut fraction) = (text, fraction);
            if let Some((part, bytes, all)) = &view.extract {
                text = format!(
                    "{text} · {part}: {} / {} ({}%)",
                    setup::size_text(*bytes, l.0),
                    setup::size_text(*all, l.0),
                    *bytes * 100 / (*all).max(1)
                );
                // the exefs is a sliver of the step: the bar follows the romfs
                if part == "romfs" && *all > 0 {
                    fraction = (done as f32 + *bytes as f32 / *all as f32) / total as f32;
                }
            }
            ui.add(egui::ProgressBar::new(fraction).text(text).animate(running));
            if !view.detail.is_empty() {
                ui.label(RichText::new(&view.detail).monospace().small().weak());
            }
        }
        if let Some((ok, message)) = &view.result {
            ui.colored_label(if *ok { GOOD } else { BAD }, message);
        }
        if let Some((ok, message)) = &self.deleted {
            ui.colored_label(if *ok { GOOD } else { BAD }, message);
        }
        if let Some(line) = &view.manual {
            ui.horizontal_wrapped(|ui| {
                if ui.button(l.t("Copia", "Copy")).clicked() {
                    ui.ctx().copy_text(line.clone());
                }
                ui.label(RichText::new(line).monospace().small());
            });
        }
        if !view.log.is_empty() {
            ui.separator();
            let height = ui.text_style_height(&egui::TextStyle::Small);
            egui::ScrollArea::both().auto_shrink([false, false]).stick_to_bottom(true).show_rows(ui, height, view.log.len(), |ui, rows| {
                for line in view.log.range(rows) {
                    ui.add(egui::Label::new(RichText::new(line).monospace().small()).extend());
                }
            });
        }
    }

    // ---- settings -------------------------------------------------------------------------------------------------

    fn settings_tab(&mut self, ui: &mut egui::Ui) {
        let l = self.lang();
        let install = self.config.install_dir();
        ui.horizontal(|ui| {
            let changed = self.page.changed();
            if ui.add_enabled(changed, egui::Button::new(l.t("Salva", "Save"))).clicked() {
                self.page_error = self.page.save(&install).err().map(|e| e.to_string());
            }
            if ui.add_enabled(changed, egui::Button::new(l.t("Annulla modifiche", "Discard"))).clicked() {
                self.page = settings::Page::load(&install);
            }
            if ui.button(l.t("Apri la cartella", "Open folder")).clicked() {
                open_folder(&install);
            }
        });
        if let Some(e) = &self.page_error {
            ui.colored_label(BAD, e);
        }
        if !self.page.has_game {
            ui.label(l.t("Le impostazioni compaiono dopo l'installazione.", "Settings appear after the installation."));
            return;
        }
        if !self.page.has_controls {
            ui.label(
                RichText::new(l.t(
                    "Le voci in grigio si attivano dopo il primo avvio del gioco (controls.ini).",
                    "The greyed entries unlock after the first run of the game (controls.ini).",
                ))
                .weak(),
            );
        }
        egui::ScrollArea::vertical().auto_shrink([false, false]).show(ui, |ui| {
            let mut index = 0;
            for (title, fields) in settings::SECTIONS {
                ui.add_space(10.0);
                ui.label(RichText::new(l.pick(*title)).heading().color(ACCENT));
                egui::Grid::new(title.1).num_columns(2).spacing([16.0, 8.0]).min_col_width(260.0).show(ui, |ui| {
                    for field in *fields {
                        let enabled = self.page.available(field.file);
                        let label = ui.label(l.pick(field.label));
                        if let Some(hint) = field.hint {
                            label.on_hover_text(l.pick(hint));
                        }
                        ui.add_enabled_ui(enabled, |ui| {
                            let response = widget(ui, l, field, &mut self.page.values[index]);
                            if let Some(hint) = field.hint {
                                response.on_hover_text(l.pick(hint));
                            }
                        });
                        ui.end_row();
                        index += 1;
                    }
                });
            }
        });
    }

    // ---- log ------------------------------------------------------------------------------------------------------

    fn refresh_logs(&mut self) {
        let install = self.config.install_dir();
        let mut files: Vec<PathBuf> = std::fs::read_dir(install.join("work/logs"))
            .map(|rd| rd.flatten().map(|e| e.path()).filter(|p| p.is_file()).collect())
            .unwrap_or_default();
        files.sort_by_key(|p| std::cmp::Reverse(std::fs::metadata(p).and_then(|m| m.modified()).ok()));
        files.truncate(30);
        let fixed = game::REPORT_FILES.iter().copied().chain(["setup/setup.log", "setup/prefill.log", "setup/prepare.log"]);
        files.extend(fixed.map(|n| install.join(n)).filter(|p| p.is_file()));
        let keep = self.log.selected.clone().filter(|p| p.is_file());
        self.log.files = files;
        if let Some(path) = keep.or_else(|| self.log.files.first().cloned()) {
            self.select_log(path);
        } else {
            self.log = LogView::default();
        }
    }

    fn select_log(&mut self, path: PathBuf) {
        self.log.lines = game::tail(&path, 2000);
        self.log.selected = Some(path);
    }

    fn log_tab(&mut self, ui: &mut egui::Ui) {
        let l = self.lang();
        let name = |p: &Path| p.file_name().unwrap_or_default().to_string_lossy().into_owned();
        let mut chosen = None;
        ui.horizontal(|ui| {
            egui::ComboBox::from_id_salt("log_file")
                .width(300.0)
                .selected_text(self.log.selected.as_deref().map(name).unwrap_or_else(|| "—".into()))
                .show_ui(ui, |ui| {
                    for path in &self.log.files {
                        if ui.selectable_label(Some(path) == self.log.selected.as_ref(), name(path)).clicked() {
                            chosen = Some(path.clone());
                        }
                    }
                });
            if ui.button(l.t("Aggiorna", "Refresh")).clicked() {
                self.refresh_logs();
            }
            if ui.button(l.t("Copia", "Copy")).clicked() {
                ui.ctx().copy_text(self.log.lines.join("\n"));
            }
            if ui.button(l.t("Apri la cartella", "Open folder")).clicked() {
                open_folder(&self.config.install_dir());
            }
        });
        if let Some(path) = chosen {
            self.select_log(path);
        }
        ui.separator();
        let height = ui.text_style_height(&egui::TextStyle::Small);
        egui::ScrollArea::both().auto_shrink([false, false]).stick_to_bottom(true).show_rows(ui, height, self.log.lines.len(), |ui, rows| {
            for line in &self.log.lines[rows] {
                ui.add(egui::Label::new(RichText::new(line).monospace().small()).extend());
            }
        });
    }
}

/// The widget of one settings field; the value stays the ini's own spelling until the player changes it.
fn widget(ui: &mut egui::Ui, l: Lang, field: &settings::Field, value: &mut String) -> egui::Response {
    match field.kind {
        Kind::Choice(options) => {
            let current = options.iter().find(|o| o.0.eq_ignore_ascii_case(value)).map(|o| l.pick(o.1).to_string());
            egui::ComboBox::from_id_salt((field.section, field.key))
                .width(260.0)
                .selected_text(current.unwrap_or_else(|| value.clone()))
                .show_ui(ui, |ui| {
                    for (stored, label) in options {
                        if ui.selectable_label(stored.eq_ignore_ascii_case(value), l.pick(*label)).clicked() {
                            *value = stored.to_string();
                        }
                    }
                })
                .response
        }
        Kind::Toggle => {
            let mut on = settings::is_on(value);
            let response = ui.checkbox(&mut on, "");
            if response.changed() {
                *value = settings::toggled(value, on);
            }
            response
        }
        Kind::Number(low, high) => {
            let mut n = value.trim().parse::<u32>().unwrap_or(low);
            let response = ui.add(egui::DragValue::new(&mut n).range(low..=high));
            if response.changed() {
                *value = n.to_string();
            }
            response
        }
        Kind::Line => ui.add(egui::TextEdit::singleline(value).desired_width(260.0)),
    }
}

fn open_folder(dir: &Path) {
    if let Ok(mut child) = Command::new("xdg-open").arg(dir).spawn() {
        std::thread::spawn(move || child.wait());
    }
}

impl eframe::App for App {
    fn logic(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        self.poll_setup(ctx);
        self.poll_game(ctx);
    }

    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        let l = self.lang();
        egui::Panel::top("tabs").show(ui, |ui| {
            ui.add_space(4.0);
            ui.horizontal(|ui| {
                for (tab, label) in [
                    (Tab::Play, l.t("Gioca", "Play")),
                    (Tab::Install, l.t("Installazione", "Install")),
                    (Tab::Settings, l.t("Impostazioni", "Settings")),
                    (Tab::Log, "Log"),
                ] {
                    if ui.selectable_label(self.tab == tab, RichText::new(label).size(16.0)).clicked() {
                        self.open_tab(tab);
                    }
                }
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    ui.selectable_value(&mut self.config.lang, "en".to_string(), "EN");
                    ui.selectable_value(&mut self.config.lang, "it".to_string(), "IT");
                });
            });
            ui.add_space(2.0);
        });
        egui::CentralPanel::default().show(ui, |ui| match self.tab {
            Tab::Play => self.play_tab(ui),
            Tab::Install => self.install_tab(ui),
            Tab::Settings => self.settings_tab(ui),
            Tab::Log => self.log_tab(ui),
        });
        self.delete_question(ui.ctx());

        self.picker.dialog.update(ui.ctx());
        if let Some(path) = self.picker.dialog.take_picked() {
            let path = path.to_string_lossy().into_owned();
            let slot = self.picker.target.take().map(|t| match t {
                Pick::Nup => &mut self.config.nup,
                Pick::Dump => &mut self.config.dump,
                Pick::Romfs => &mut self.config.romfs,
                Pick::Install => &mut self.config.install,
                Pick::Ryubing => &mut self.config.ryubing,
                Pick::Nxrecomp => &mut self.config.nxrecomp,
                Pick::Repo => &mut self.config.repo,
            });
            if let Some(slot) = slot {
                *slot = path;
            }
        }
        // not while a path is being typed: half a path is not a folder to read settings from
        if !ui.ctx().egui_wants_keyboard_input() {
            self.persist();
        }
    }

    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        self.persist();
        // a build without a window to report to is stopped; a running game is the player's and keeps going
        if let Some(run) = self.setup.run.as_ref().filter(|r| r.job != Job::Packages) {
            run.stopper.kill();
        }
    }
}
