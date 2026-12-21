// SPDX-License-Identifier: GPL-3.0-or-later
//! The mods page: the folders in `<data>/mods` and whether each one is loaded.
//!
//! The runtime does the loading (third_party/fefw-recomp/runtime/src/services/fs_romfs.cpp and core/cheats.cpp): every
//! folder in `mods` whose romfs it finds is laid over the game's files, and `[mods] disabled` in nxrt.ini names the
//! folders it skips. The optional Iris.zip uses the same [xc3] iris switch as Display and F1.
//! Code patches (`.pchtxt`, `.ips`, `exefs`) are built into the game by the setup when the game starts
//! (tools/mods/exefs_patch.py, `rebuild_code` in xc3_setup.py); they are reported so the page can say so.

use std::path::{Path, PathBuf};

use serde::Serialize;

use crate::ini::Ini;

#[derive(Serialize, Clone, Debug, PartialEq)]
pub struct Mod {
    pub name: String,
    pub iris: bool,
    pub enabled: bool,
    pub romfs: bool,       // has a romfs tree (or an `.ard` record folder) the runtime lays over the game's files
    pub cheats: bool,      // has cheat lists (`cheats/*.txt`)
    pub code: bool,        // has code patches, which the setup builds into the game at the next start
}

pub fn mods_dir(data: &Path) -> PathBuf {
    data.join("mods")
}

fn disabled(data: &Path) -> Vec<String> {
    let text = std::fs::read_to_string(data.join("nxrt.ini")).unwrap_or_default();
    Ini::parse(&text)
        .get("mods", "disabled")
        .unwrap_or_default()
        .split(',')
        .map(|s| s.trim().to_string())
        .filter(|s| !s.is_empty())
        .collect()
}

/// What a mod folder holds, looked for a few levels down (mods packed for Atmosphère nest it under contents/<title id>).
fn scan(dir: &Path, depth: u32, m: &mut Mod) {
    let Ok(rd) = std::fs::read_dir(dir) else { return };
    for e in rd.flatten() {
        let p = e.path();
        let name = e.file_name().to_string_lossy().to_lowercase();
        if p.is_dir() {
            match name.as_str() {
                "romfs" | ".ard" => m.romfs = true,
                "cheats" => {
                    if std::fs::read_dir(&p).map(|r| r.flatten().any(|f| f.path().extension().is_some_and(|x| x.eq_ignore_ascii_case("txt")))).unwrap_or(false) {
                        m.cheats = true;
                    }
                }
                "exefs" => m.code = true,
                _ => {}
            }
            if depth > 0 {
                scan(&p, depth - 1, m);
            }
        } else if name.ends_with(".pchtxt") || name.ends_with(".ips") {
            m.code = true;
        }
    }
}

pub fn list(data: &Path) -> Vec<Mod> {
    let off = disabled(data);
    let mut out = Vec::new();
    if mods_dir(data).join("Iris.zip").is_file() {
        let text = std::fs::read_to_string(data.join("nxrt.ini")).unwrap_or_default();
        let enabled = matches!(Ini::parse(&text).get("xc3", "iris").unwrap_or_default().to_ascii_lowercase().as_str(),
                               "true" | "1" | "yes" | "on");
        out.push(Mod { name: "Iris.zip".into(), iris: true, enabled, romfs: false, cheats: false, code: false });
    }
    let Ok(rd) = std::fs::read_dir(mods_dir(data)) else { return out };
    for e in rd.flatten() {
        let name = e.file_name().to_string_lossy().to_string();
        if name.starts_with('.') || !e.path().is_dir() {
            continue;   // .cheats_enabled.tsv, .mod_layers.tsv and other runtime files
        }
        let mut m = Mod { iris: false, enabled: !off.iter().any(|d| d.eq_ignore_ascii_case(&name)), name, romfs: false, cheats: false, code: false };
        scan(&e.path(), 4, &mut m);
        // Iris keeps history here after removal. It is not a second mod.
        if m.name.eq_ignore_ascii_case("Iris") && !m.romfs && !m.cheats && !m.code { continue; }
        out.push(m);
    }
    out.sort_by_key(|m| m.name.to_lowercase());
    out
}

/// Update the native or file replacement switch in nxrt.ini, preserving unrelated settings.
pub fn set_enabled(data: &Path, name: &str, on: bool) -> Result<(), String> {
    if !list(data).iter().any(|m| m.name == name) {
        return Err(format!("there is no mod folder named {name}"));
    }
    let path = data.join("nxrt.ini");
    let text = std::fs::read_to_string(&path).map_err(|_| "build the game first: nxrt.ini is written by the setup".to_string())?;
    if name == "Iris.zip" && mods_dir(data).join(name).is_file() {
        let mut ini = Ini::parse(&text);
        ini.set("xc3", "iris", if on { "true" } else { "false" });
        return std::fs::write(&path, ini.to_text()).map_err(|e| e.to_string());
    }
    let mut off: Vec<String> = disabled(data).into_iter().filter(|d| !d.eq_ignore_ascii_case(name)).collect();
    if !on {
        off.push(name.to_string());
    }
    let mut ini = Ini::parse(&text);
    ini.set("mods", "disabled", &off.join(","));
    std::fs::write(&path, ini.to_text()).map_err(|e| e.to_string())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tmp(tag: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("aionios-mods-{tag}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    #[test]
    fn iris_uses_the_display_setting_and_keeps_history_separate() {
        let d = tmp("iris");
        std::fs::create_dir_all(d.join("mods/Iris")).unwrap();
        std::fs::write(d.join("nxrt.ini"), "[mods]\ndisabled = Beta\n").unwrap();
        assert!(list(&d).is_empty());
        std::fs::write(d.join("mods/Iris.zip"), b"fixture").unwrap();
        assert!(!list(&d)[0].enabled);
        set_enabled(&d, "Iris.zip", true).unwrap();
        assert!(list(&d)[0].enabled);
        set_enabled(&d, "Iris.zip", false).unwrap();
        assert!(!list(&d)[0].enabled);
        assert_eq!(disabled(&d), ["Beta"]);
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn lists_and_toggles() {
        let d = tmp("toggle");
        std::fs::write(d.join("nxrt.ini"), "[am]\nresolution = 1920x1080\n").unwrap();
        std::fs::create_dir_all(d.join("mods/Beta/romfs/menu")).unwrap();
        std::fs::create_dir_all(d.join("mods/alpha/contents/0100000000000000/cheats")).unwrap();
        std::fs::write(d.join("mods/alpha/contents/0100000000000000/cheats/x.txt"), "[c]\n").unwrap();
        std::fs::create_dir_all(d.join("mods/Gamma/exefs")).unwrap();
        std::fs::write(d.join("mods/.cheats_enabled.tsv"), "").unwrap();
        let l = list(&d);
        assert_eq!(l.iter().map(|m| m.name.as_str()).collect::<Vec<_>>(), ["alpha", "Beta", "Gamma"]);
        assert!(l[0].cheats && !l[0].romfs && l[1].romfs && l[2].code && l.iter().all(|m| m.enabled));
        set_enabled(&d, "Beta", false).unwrap();
        set_enabled(&d, "Gamma", false).unwrap();
        assert_eq!(disabled(&d), ["Beta", "Gamma"]);
        set_enabled(&d, "Beta", true).unwrap();
        assert_eq!(disabled(&d), ["Gamma"]);
        let text = std::fs::read_to_string(d.join("nxrt.ini")).unwrap();
        assert!(text.contains("resolution = 1920x1080") && text.contains("[mods]"));
        assert!(set_enabled(&d, "Nope", false).is_err());
        let _ = std::fs::remove_dir_all(&d);
    }
}
