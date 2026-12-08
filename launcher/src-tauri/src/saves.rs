// SPDX-License-Identifier: GPL-3.0-or-later
//! Importing a Switch save. XC3 keeps its saves as bf3game00a.sav, bf3game01..NN.sav (+ a .tmb thumbnail each) and
//! bf3system00.sav in the account save of the game's user. A Switch 1 save (v1.3.0) loads in the Switch 2 Edition
//! 3.0.0 as it is (checked in Aionios Native v0.1.3), so importing is copying those files to the right folder.
//!
//! The account folder is save/account/<user id>. The runtime writes <folder>.meta when the game first creates its
//! save and keeps the files already in the folder (services/fs.cpp create_save), so a save can be imported before
//! the game has ever started.

use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

/// The user id the runtime gives XC3's player (the title profile in the runtime): the account save's folder name.
const DEFAULT_ACCOUNT: &str = "0100000000000000635232534e334358";

fn is_save_file(name: &str) -> bool {
    let n = name.to_ascii_lowercase();
    (n.starts_with("bf3game") && (n.ends_with(".sav") || n.ends_with(".tmb"))) || (n.starts_with("bf3system") && n.ends_with(".sav"))
}

/// The save files under `dir`, looking a few folders deep (a downloaded save is often inside a folder or two).
fn find_saves(dir: &Path, depth: u32, out: &mut Vec<PathBuf>) {
    let Ok(rd) = std::fs::read_dir(dir) else { return };
    let mut subdirs = Vec::new();
    for e in rd.flatten() {
        let p = e.path();
        if p.is_dir() {
            subdirs.push(p);
        } else if p.file_name().and_then(|n| n.to_str()).is_some_and(is_save_file) {
            out.push(p);
        }
    }
    if out.is_empty() && depth > 0 {
        for d in subdirs {
            find_saves(&d, depth - 1, out);
            if !out.is_empty() {
                return; // the first folder that has them
            }
        }
    }
}

/// The account save folder: the one the game already uses, else the default user's.
fn account_dir(data: &Path) -> PathBuf {
    let root = data.join("save").join("account");
    if let Ok(rd) = std::fs::read_dir(&root) {
        for e in rd.flatten() {
            let p = e.path();
            let name = e.file_name().to_string_lossy().into_owned();
            if p.is_dir() && name.len() == 32 && name.chars().all(|c| c.is_ascii_hexdigit()) {
                return p;
            }
        }
    }
    root.join(DEFAULT_ACCOUNT)
}

/// Copies the save files found under `src` into the game's account save. What the folder held is moved to
/// save/backup-<unix time>/ first, so an import can be undone by hand. Returns a sentence for the player.
pub fn import(data: &Path, src: &Path) -> Result<String, String> {
    let mut files = Vec::new();
    find_saves(src, 3, &mut files);
    if !files.iter().any(|f| f.file_name().and_then(|n| n.to_str()).is_some_and(|n| n.to_ascii_lowercase().ends_with(".sav"))) {
        return Err(format!("no Xenoblade Chronicles 3 save in {} (looked for bf3game*.sav and bf3system*.sav)", src.display()));
    }
    let dest = account_dir(data);
    let mut moved = 0;
    if dest.is_dir() {
        let old: Vec<PathBuf> = std::fs::read_dir(&dest).map_err(|e| e.to_string())?.flatten().map(|e| e.path()).filter(|p| p.is_file()).collect();
        if !old.is_empty() {
            let t = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
            let backup = data.join("save").join(format!("backup-{t}"));
            std::fs::create_dir_all(&backup).map_err(|e| e.to_string())?;
            for p in old {
                let to = backup.join(p.file_name().unwrap());
                std::fs::rename(&p, &to).or_else(|_| std::fs::copy(&p, &to).and_then(|_| std::fs::remove_file(&p)))
                    .map_err(|e| format!("could not back up {}: {e}", p.display()))?;
                moved += 1;
            }
        }
    }
    std::fs::create_dir_all(&dest).map_err(|e| e.to_string())?;
    for f in &files {
        let to = dest.join(f.file_name().unwrap());
        std::fs::copy(f, &to).map_err(|e| format!("could not copy {}: {e}", f.display()))?;
    }
    let mut msg = format!("Imported {} save file(s).", files.len());
    if moved > 0 {
        msg += &format!(" The {moved} file(s) that were there are in save\\backup-….");
    }
    Ok(msg)
}
