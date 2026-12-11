// SPDX-License-Identifier: GPL-3.0-or-later
//! The settings page: the keys of launcher/src/pages/settings.js that mean something on Linux, edited in place with
//! the same careful line editor, so comments and unknown keys survive. Only the fields the player changed are written.

use crate::ini::Ini;
use std::path::{Path, PathBuf};

/// (Italian, English)
pub type Text = (&'static str, &'static str);

#[derive(Clone, Copy, PartialEq, Debug)]
pub enum File {
    /// nxrt.ini, written by the setup
    Game,
    /// controls.ini, written by the game on its first run
    Controls,
}

impl File {
    pub fn path(self, install: &Path) -> PathBuf {
        install.join(match self {
            File::Game => "nxrt.ini",
            File::Controls => "controls.ini",
        })
    }
}

pub enum Kind {
    Choice(&'static [(&'static str, Text)]),
    Toggle,
    Number(u32, u32),
    Line,
}

pub struct Field {
    pub file: File,
    pub section: &'static str,
    pub key: &'static str,
    pub label: Text,
    pub hint: Option<Text>,
    pub kind: Kind,
    pub default: &'static str,
}

const fn field(file: File, section: &'static str, key: &'static str, label: Text, kind: Kind, default: &'static str) -> Field {
    Field { file, section, key, label, hint: None, kind, default }
}

const fn hint(mut f: Field, text: Text) -> Field {
    f.hint = Some(text);
    f
}

macro_rules! same {
    ($s:literal) => {
        ($s, ($s, $s))
    };
}

const RESOLUTIONS: &[(&str, Text)] = &[
    ("", ("Automatica", "Automatic")),
    same!("1280x720"),
    same!("1920x1080"),
    same!("2560x1440"),
    same!("3840x2160"),
    same!("1920x1200"),
    same!("2560x1600"),
    same!("2560x1080"),
    same!("3440x1440"),
    same!("3840x1600"),
    same!("5120x1440"),
];

const LANGUAGES: &[(&str, Text)] = &[
    ("auto", ("Come il sistema", "Same as the system")),
    ("Italian", ("Italiano", "Italian")),
    ("AmericanEnglish", ("Inglese (USA)", "English (US)")),
    ("BritishEnglish", ("Inglese (UK)", "English (UK)")),
    ("Japanese", ("Giapponese", "Japanese")),
    ("French", ("Francese", "French")),
    ("German", ("Tedesco", "German")),
    ("Spanish", ("Spagnolo", "Spanish")),
    ("LatinAmericanSpanish", ("Spagnolo (America Latina)", "Spanish (Latin America)")),
    ("SimplifiedChinese", ("Cinese semplificato", "Simplified Chinese")),
    ("TraditionalChinese", ("Cinese tradizionale", "Traditional Chinese")),
    ("Korean", ("Coreano", "Korean")),
];

pub const SECTIONS: &[(Text, &[Field])] = &[
    (
        ("Immagine", "Picture"),
        &[
            field(File::Game, "am", "resolution", ("Risoluzione", "Resolution"), Kind::Choice(RESOLUTIONS), "1920x1080"),
            field(
                File::Game, "upscale", "render_quality", ("Qualità di rendering", "Render quality"),
                Kind::Choice(&[
                    ("native", ("Nativa", "Native")),
                    ("quality", ("Qualità", "Quality")),
                    ("balanced", ("Bilanciata", "Balanced")),
                    ("performance", ("Prestazioni", "Performance")),
                    ("ultra_performance", ("Prestazioni massime", "Ultra performance")),
                    ("console", ("Come la console", "Console")),
                ]),
                "native",
            ),
            hint(
                field(File::Game, "upscale", "lock_render_size", ("Blocca la risoluzione 3D", "Lock the 3D resolution"), Kind::Toggle, "1"),
                ("Impedisce al gioco di abbassarla nelle scene pesanti.", "Keeps the game from lowering it in heavy scenes."),
            ),
            field(
                File::Game, "am", "operation_mode", ("Modalità console", "Console mode"),
                Kind::Choice(&[("docked", ("Docked", "Docked")), ("handheld", ("Portatile", "Handheld"))]), "docked",
            ),
            field(
                File::Game, "xc2", "ultrawide", ("Schermi larghi (21:9, 16:10)", "Wide screens (21:9, 16:10)"),
                Kind::Choice(&[("auto", ("Automatico", "Automatic")), ("off", ("Disattivato", "Off"))]), "auto",
            ),
            field(
                File::Controls, "display", "window_mode", ("Finestra", "Window"),
                Kind::Choice(&[
                    ("windowed", ("In finestra", "Windowed")),
                    ("borderless", ("Schermo intero senza bordi", "Borderless fullscreen")),
                    ("exclusive", ("Schermo intero esclusivo", "Exclusive fullscreen")),
                ]),
                "windowed",
            ),
            field(
                File::Controls, "display", "anisotropy", ("Filtro anisotropico", "Anisotropic filtering"),
                Kind::Choice(&[same!("1"), same!("2"), same!("4"), same!("8"), same!("16")]), "16",
            ),
        ],
    ),
    (
        ("Fluidità", "Frame rate"),
        &[
            hint(
                field(
                    File::Game, "xc2", "fps", ("Fotogrammi al secondo", "Frames per second"),
                    Kind::Choice(&[("0", ("30 (originale)", "30 (original)")), same!("60"), same!("90"), same!("120")]), "60",
                ),
                ("90 e 120 sono sperimentali; i filmati restano a 60.", "90 and 120 are experimental; cutscenes stay at 60."),
            ),
            field(
                File::Game, "gfx", "present_mode", ("Sincronizzazione verticale", "Vertical sync"),
                Kind::Choice(&[
                    ("fifo", ("Attiva (FIFO)", "On (FIFO)")),
                    ("fifo_relaxed", ("Adattiva (FIFO relaxed)", "Adaptive (FIFO relaxed)")),
                    ("mailbox", ("Mailbox", "Mailbox")),
                    ("immediate", ("Disattivata", "Off")),
                ]),
                "fifo",
            ),
            field(File::Game, "latency", "vsync_cap", ("Riduci il ritardo con la V-Sync", "Lower the lag with V-Sync"), Kind::Toggle, "1"),
        ],
    ),
    (
        ("Gioco", "Game"),
        &[
            hint(
                field(File::Game, "system", "language", ("Lingua dei testi", "Text language"), Kind::Choice(LANGUAGES), "auto"),
                ("Le voci restano in giapponese o inglese.", "Voices stay Japanese or English."),
            ),
            field(File::Game, "xc2", "nav_overlay", ("Indicatori 3D degli obiettivi (F3)", "3D objective markers (F3)"), Kind::Toggle, "1"),
            hint(
                field(
                    File::Game, "xc2", "nav_delay", ("Ritardo degli indicatori 3D", "3D marker delay"),
                    Kind::Choice(&[("0", ("Nessuno", "None")), ("1", ("1 fotogramma", "1 frame")), ("2", ("2 fotogrammi", "2 frames"))]), "0",
                ),
                ("Cambialo solo se la linea resta indietro o anticipa quando giri la visuale.", "Change it only if the line trails or leads while you turn the view."),
            ),
            field(
                File::Game, "xc2", "nav_color", ("Colore degli indicatori", "Marker colour"),
                Kind::Choice(&[
                    ("aegis", ("Aegis", "Aegis")),
                    ("crimson", ("Cremisi", "Crimson")),
                    ("cyan", ("Ciano", "Cyan")),
                    ("auto", ("Automatico", "Automatic")),
                ]),
                "aegis",
            ),
            field(File::Game, "xc2", "voice_subtitles", ("Sottotitoli delle battute del party", "Party chatter subtitles"), Kind::Toggle, "1"),
            field(
                File::Game, "xc2", "voice_density", ("Quante battute mostrare", "How much chatter to show"),
                Kind::Choice(&[("full", ("Tutte", "All")), ("balanced", ("Medie", "Balanced")), ("minimal", ("Poche", "Few"))]),
                "full",
            ),
            hint(
                field(File::Game, "xc2", "voice_lang", ("Pacchetto sottotitoli", "Subtitle pack"), Kind::Line, "zh_hans"),
                ("Nome del file voice_subtitles/<nome>.json accanto al gioco.", "The stem of voice_subtitles/<name>.json beside the game."),
            ),
        ],
    ),
    (
        ("Audio e controller", "Sound and controller"),
        &[
            field(File::Controls, "audio", "device", ("Dispositivo audio", "Audio device"), Kind::Line, "default"),
            field(
                File::Game, "audio", "channels", ("Canali", "Channels"),
                Kind::Choice(&[("2", ("Stereo", "Stereo")), ("6", ("Surround 5.1", "5.1 surround"))]), "2",
            ),
            field(File::Game, "audio", "out_latency_ms", ("Latenza audio (ms)", "Audio latency (ms)"), Kind::Number(5, 200), "30"),
            hint(
                field(File::Controls, "pad", "label_abxy", ("A/B/X/Y secondo le lettere", "A/B/X/Y by their letters"), Kind::Toggle, "1"),
                ("Spento: i tasti seguono la posizione sul pad.", "Off: the buttons follow their position on the pad."),
            ),
            field(File::Controls, "pad", "rumble", ("Vibrazione", "Rumble"), Kind::Toggle, "1"),
            field(File::Controls, "pad", "gyro", ("Giroscopio", "Gyro"), Kind::Toggle, "1"),
        ],
    ),
    (
        ("Cartelle", "Folders"),
        &[
            field(File::Game, "fs", "save_dir", ("Salvataggi", "Saves"), Kind::Line, "save"),
            field(File::Game, "fs", "mods", ("Mod", "Mods"), Kind::Line, "mods"),
        ],
    ),
];

pub fn fields() -> impl Iterator<Item = &'static Field> {
    SECTIONS.iter().flat_map(|(_, f)| f.iter())
}

pub fn is_on(value: &str) -> bool {
    matches!(value.trim().to_ascii_lowercase().as_str(), "1" | "true" | "on" | "yes")
}

/// "true"/"false" files stay that way; everything else is written as 1/0.
pub fn toggled(old: &str, on: bool) -> String {
    let words = matches!(old.trim().to_ascii_lowercase().as_str(), "true" | "false");
    match (words, on) {
        (true, true) => "true",
        (true, false) => "false",
        (false, true) => "1",
        (false, false) => "0",
    }
    .to_string()
}

/// The page's values, in the order of `fields()`.
pub struct Page {
    pub values: Vec<String>,
    pub loaded: Vec<String>,
    pub has_game: bool,
    pub has_controls: bool,
}

impl Page {
    pub fn load(install: &Path) -> Page {
        let read = |f: File| std::fs::read_to_string(f.path(install)).ok();
        let (game, controls) = (read(File::Game), read(File::Controls));
        let (has_game, has_controls) = (game.is_some(), controls.is_some());
        let game = Ini::parse(&game.unwrap_or_default());
        let controls = Ini::parse(&controls.unwrap_or_default());
        let values: Vec<String> = fields()
            .map(|f| {
                let ini = if f.file == File::Game { &game } else { &controls };
                ini.get(f.section, f.key).unwrap_or_else(|| f.default.to_string())
            })
            .collect();
        Page { loaded: values.clone(), values, has_game, has_controls }
    }

    pub fn available(&self, file: File) -> bool {
        match file {
            File::Game => self.has_game,
            File::Controls => self.has_controls,
        }
    }

    pub fn changed(&self) -> bool {
        self.values != self.loaded
    }

    /// Writes the changed fields into their files, re-reading each one first: the game may have rewritten it.
    pub fn save(&mut self, install: &Path) -> std::io::Result<()> {
        for file in [File::Game, File::Controls] {
            let changes: Vec<(&Field, &String)> = fields()
                .zip(self.values.iter().zip(&self.loaded))
                .filter(|(f, (new, old))| f.file == file && new != old)
                .map(|(f, (new, _))| (f, new))
                .collect();
            if changes.is_empty() {
                continue;
            }
            let path = file.path(install);
            let mut ini = Ini::parse(&std::fs::read_to_string(&path)?);
            for (f, value) in changes {
                ini.set(f.section, f.key, value);
            }
            let tmp = path.with_extension("ini.tmp");
            std::fs::write(&tmp, ini.to_text())?;
            std::fs::rename(&tmp, &path)?;
        }
        *self = Page::load(install);
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_changed_fields_are_written() {
        let dir = std::env::temp_dir().join(format!("xc2-launcher-settings-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let before = "; keep me\n[xc2]\nfps = 60 ; comment\nnav_overlay = true\n";
        std::fs::write(dir.join("nxrt.ini"), before).unwrap();
        let mut page = Page::load(&dir);
        assert!(page.has_game && !page.has_controls && !page.changed());
        let at = |key: &str| fields().position(|f| f.key == key).unwrap();
        page.values[at("fps")] = "120".into();
        page.values[at("nav_overlay")] = toggled(&page.values[at("nav_overlay")], false);
        page.save(&dir).unwrap();
        let after = std::fs::read_to_string(dir.join("nxrt.ini")).unwrap();
        assert_eq!(after, "; keep me\n[xc2]\nfps = 120 ; comment\nnav_overlay = false\n");
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn every_default_is_one_of_its_choices() {
        for f in fields() {
            if let Kind::Choice(options) = f.kind {
                assert!(options.iter().any(|o| o.0 == f.default), "{}", f.key);
            }
        }
    }
}
