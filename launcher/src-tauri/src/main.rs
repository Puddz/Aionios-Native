// SPDX-License-Identifier: GPL-3.0-or-later
//! Aionios: the launcher of Aionios Native (Xenoblade Chronicles 3 - Nintendo Switch 2 Edition, recompiled).
//!
//! All the real work is the setup engine (engine/xc3_setup.py, run by the bundled Python). This program is its face:
//!
//!   Aionios.exe                               the window: pick your .nup, build, change settings, play
//!   Aionios.exe --prepare --game=<.nup>       headless build, RecompLauncher's `prepare` step (progress lines)
//!   Aionios.exe --play                        start the game without the window (RecompLauncher's `start`)
//!   Aionios.exe --play --vault                the same for the standalone Heroes' Vault
//!   Aionios.exe --shaders                     translate the shaders the last run met for the first time
//!   Aionios.exe --quick                       the desktop shortcut: the game, or the window when it is needed first
//!   Aionios.exe --make-shortcut [--to <dir>]  make that shortcut on the desktop (or in <dir>)
//!   any of them: --data <folder>              default: $RECOMPLAUNCHER_DATA, else <this folder>/recompdata
//!
//! Both front ends use the same data folder, so a build made in one is the build the other plays.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod ini;
mod mods;
mod saves;
mod settings;
mod shortcut;

use std::collections::BTreeMap;
use std::io::{BufRead, BufReader};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::{Arc, Mutex};

use serde::Serialize;
use tauri::{AppHandle, Emitter, Manager, State};
use tauri_plugin_dialog::DialogExt;

#[cfg(windows)]
use std::os::windows::process::CommandExt;

const CREATE_NO_WINDOW: u32 = 0x0800_0000;

// ---- paths ------------------------------------------------------------------------------------------------------

#[derive(Clone)]
struct Paths {
    app: PathBuf,
    data: PathBuf,
}

impl Paths {
    fn new(data: Option<PathBuf>) -> Paths {
        let app = std::env::current_exe()
            .ok()
            .and_then(|p| p.parent().map(Path::to_path_buf))
            .unwrap_or_else(|| PathBuf::from("."));
        let data = data
            .or_else(|| std::env::var_os("RECOMPLAUNCHER_DATA").map(PathBuf::from))
            .unwrap_or_else(|| app.join("recompdata"));
        Paths { app, data }
    }
    fn python(&self) -> PathBuf {
        self.app.join("tools").join("python").join("python.exe")
    }
    fn engine(&self) -> PathBuf {
        self.app.join("engine").join("xc3_setup.py")
    }
    /// The engine with one of its commands; every command takes the same --data and --app.
    fn engine_cmd(&self, sub: &str, extra: &[String]) -> Command {
        let mut c = Command::new(self.python());
        c.arg("-u").arg(self.engine()).arg(sub).args(extra);
        c.arg("--data").arg(&self.data).arg("--app").arg(&self.app);
        c.current_dir(&self.app);
        c.env("PYTHONUTF8", "1");
        c
    }
}

// ---- command line (RecompLauncher) --------------------------------------------------------------------------------

#[cfg(windows)]
fn attach_parent_console() {
    // A GUI-subsystem exe has no console. When RecompLauncher runs us it hands over pipes, which the child inherits
    // as they are; only a run typed into a terminal needs the parent's console attached to show anything.
    extern "system" {
        fn GetStdHandle(n: u32) -> isize;
        fn AttachConsole(pid: u32) -> i32;
    }
    unsafe {
        let h = GetStdHandle(-11i32 as u32);
        if h == 0 || h == -1 {
            AttachConsole(u32::MAX);
        }
    }
}
#[cfg(not(windows))]
fn attach_parent_console() {}

/// Runs one engine command with this process's own stdin/stdout, and exits with its code.
fn run_cli(args: &[String]) -> ! {
    attach_parent_console();
    let mut sub = "";
    let mut data: Option<PathBuf> = None;
    let mut extra: Vec<String> = Vec::new();
    let mut i = 0;
    while i < args.len() {
        let a = &args[i];
        match a.as_str() {
            "--prepare" => sub = "prepare",
            "--play" => sub = "play",
            "--shaders" => sub = "shaders",
            "--data" if i + 1 < args.len() => {
                data = Some(PathBuf::from(&args[i + 1]));
                i += 1;
            }
            _ if a.starts_with("--data=") => data = Some(PathBuf::from(&a[7..])),
            _ => extra.push(a.clone()),
        }
        i += 1;
    }
    let p = Paths::new(data);
    if !p.python().is_file() || !p.engine().is_file() {
        println!("error: this folder is not a complete Aionios Native release (no tools/python or engine/)");
        std::process::exit(4);
    }
    let status = p
        .engine_cmd(sub, &extra)
        .stdin(Stdio::null())
        .stdout(Stdio::inherit())
        .stderr(Stdio::inherit())
        .status();
    match status {
        Ok(s) => std::process::exit(s.code().unwrap_or(1)),
        Err(e) => {
            println!("error: could not start the setup engine: {e}");
            std::process::exit(1)
        }
    }
}

/// `--set id=value [--set ...]`, `--get-settings` and `--import-save <folder>`, with `--data <folder>`: the same code
/// the window uses, for scripts and the settings smoke test.
fn settings_cli(args: &[String]) -> ! {
    attach_parent_console();
    let mut data = None;
    let mut sets = Vec::new();
    let mut import = None;
    let mut mod_sets = Vec::new();
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--data" if i + 1 < args.len() => { data = Some(PathBuf::from(&args[i + 1])); i += 1; }
            "--set" if i + 1 < args.len() => { sets.push(args[i + 1].clone()); i += 1; }
            "--import-save" if i + 1 < args.len() => { import = Some(PathBuf::from(&args[i + 1])); i += 1; }
            "--mod" if i + 1 < args.len() => { mod_sets.push(args[i + 1].clone()); i += 1; }
            _ => {}
        }
        i += 1;
    }
    let p = Paths::new(data);
    let t = settings::table();
    let mut code = 0;
    for kv in &sets {
        let Some((id, v)) = kv.split_once('=') else { println!("error: --set wants id=value, got {kv}"); code = 2; continue };
        match t.set(&p.data, id, v) {
            Ok(()) => println!("set {id} = {v}"),
            Err(e) => { println!("error: {e}"); code = 2; }
        }
    }
    if let Some(src) = import {
        match saves::import(&p.data, &src) {
            Ok(m) => println!("{m}"),
            Err(e) => { println!("error: {e}"); code = 2; }
        }
    }
    for kv in &mod_sets {
        let Some((name, v)) = kv.rsplit_once('=') else { println!("error: --mod wants name=on|off, got {kv}"); code = 2; continue };
        match mods::set_enabled(&p.data, name, v == "on") {
            Ok(()) => println!("mod {name} {}", if v == "on" { "on" } else { "off" }),
            Err(e) => { println!("error: {e}"); code = 2; }
        }
    }
    if args.iter().any(|a| a == "--list-mods") {
        for m in mods::list(&p.data) {
            println!("{}\t{}\t{}{}{}", m.name, if m.enabled { "on" } else { "off" },
                     if m.romfs { "romfs " } else { "" }, if m.cheats { "cheats " } else { "" }, if m.iris { "native combat v1" } else if m.code { "code" } else { "" });
        }
    }
    if args.iter().any(|a| a == "--get-settings") {
        for (k, v) in t.values(&p.data) {
            println!("{k} = {v}");
        }
    }
    std::process::exit(code)
}

// ---- the window ---------------------------------------------------------------------------------------------------

struct AppState {
    paths: Paths,
    job: Arc<Mutex<Option<Child>>>,
    /// What the start from the desktop shortcut has to say beside Play; shown once.
    notice: Mutex<String>,
}

#[derive(Serialize, Clone)]
struct Line {
    job: String,
    line: String,
}

#[derive(Serialize, Clone)]
struct Done {
    job: String,
    code: i32,
}

/// Starts an engine command in the background and streams what it prints to the page.
fn spawn_job(app: &AppHandle, st: &AppState, job: &str, sub: &str, extra: Vec<String>) -> Result<(), String> {
    let mut slot = st.job.lock().unwrap();
    if let Some(c) = slot.as_mut() {
        if c.try_wait().map(|s| s.is_none()).unwrap_or(false) {
            return Err("something is already running".into());
        }
    }
    let lock = if job == "play" {
        Some(shortcut::PlayLock::take(&st.paths.data).ok_or("the game is already running")?)
    } else {
        None
    };
    let mut cmd = st.paths.engine_cmd(sub, &extra);
    cmd.stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped());
    #[cfg(windows)]
    cmd.creation_flags(CREATE_NO_WINDOW);
    let mut child = cmd.spawn().map_err(|e| format!("could not start the setup engine: {e}"))?;
    let out = child.stdout.take();
    let err = child.stderr.take();
    *slot = Some(child);
    drop(slot);

    let (a2, j2) = (app.clone(), job.to_string());
    if let Some(err) = err {
        std::thread::spawn(move || {
            for line in BufReader::new(err).lines().map_while(Result::ok) {
                let _ = a2.emit("engine-line", Line { job: j2.clone(), line });
            }
        });
    }
    let (app, job, slot) = (app.clone(), job.to_string(), st.job.clone());
    std::thread::spawn(move || {
        if let Some(out) = out {
            for line in BufReader::new(out).lines().map_while(Result::ok) {
                let _ = app.emit("engine-line", Line { job: job.clone(), line });
            }
        }
        // Its output has ended, so it is exiting: take it out of the slot and wait without holding the lock.
        let child = slot.lock().unwrap().take();
        let code = child.and_then(|mut c| c.wait().ok()).and_then(|s| s.code()).unwrap_or(-1);
        drop(lock);
        if job == "play" {
            // the launcher was minimised when the game started (minimize_on_play): bring it back
            if let Some(w) = app.get_webview_window("main") {
                if w.is_minimized().unwrap_or(false) {
                    let _ = w.unminimize();
                    let _ = w.set_focus();
                }
            }
        }
        let _ = app.emit("engine-done", Done { job, code });
    });
    Ok(())
}

#[tauri::command]
fn status(st: State<AppState>) -> serde_json::Value {
    let p = &st.paths;
    let mut v = serde_json::json!({
        "app": p.app, "data": p.data, "release_ok": p.python().is_file() && p.engine().is_file(),
        "version": env!("CARGO_PKG_VERSION"), "busy": st.job.lock().unwrap().is_some(),
        "notice": std::mem::take(&mut *st.notice.lock().unwrap()),
    });
    if p.python().is_file() {
        let mut c = p.engine_cmd("status", &[]);
        #[cfg(windows)]
        c.creation_flags(CREATE_NO_WINDOW);
        if let Ok(out) = c.output() {
            if let Ok(s) = serde_json::from_slice::<serde_json::Value>(&out.stdout) {
                v["engine"] = s;
            }
        }
    }
    v
}

#[tauri::command]
async fn pick_nup(app: AppHandle) -> Option<String> {
    app.dialog()
        .file()
        .set_title("Choose your Xenoblade Chronicles 3 - Nintendo Switch 2 Edition .nup")
        .add_filter("Switch 2 package", &["nup"])
        .blocking_pick_file()
        .and_then(|f| f.into_path().ok())
        .map(|p| p.to_string_lossy().into_owned())
}

#[tauri::command]
fn prepare(app: AppHandle, st: State<AppState>, game: Option<String>, force: bool) -> Result<(), String> {
    let mut extra = Vec::new();
    if let Some(g) = game.filter(|g| !g.is_empty()) {
        extra.push(format!("--game={g}"));
    }
    if force {
        extra.push("--force".into());
    }
    // The setup card says that the first build downloads the Zig compiler; pressing Build is the player's go-ahead.
    extra.push("--fetch-zig".into());
    spawn_job(&app, &st, "prepare", "prepare", extra)
}

#[tauri::command]
fn play(app: AppHandle, st: State<AppState>, vault: Option<bool>) -> Result<(), String> {
    // vault: the standalone Heroes' Vault. The engine sets the runtime's switch for this run only; no file changes.
    let extra = if vault.unwrap_or(false) { vec!["--vault".to_string()] } else { Vec::new() };
    spawn_job(&app, &st, "play", "play", extra)?;
    if settings::table().launcher_flag(&st.paths.data, "minimize_on_play") {
        if let Some(w) = app.get_webview_window("main") {
            let _ = w.minimize();
        }
    }
    Ok(())
}

/// Downloads NVIDIA's DLSS DLLs (from NVIDIA's own Streamline release, checksums pinned in the engine).
#[tauri::command]
fn get_dlss(app: AppHandle, st: State<AppState>) -> Result<(), String> {
    spawn_job(&app, &st, "dlss", "dlss", Vec::new())
}

/// Downloads AMD's FSR DLLs (from AMD's own FidelityFX SDK repository, checksums pinned in the engine).
#[tauri::command]
fn get_fsr(app: AppHandle, st: State<AppState>) -> Result<(), String> {
    spawn_job(&app, &st, "fsr", "fsr", Vec::new())
}

#[tauri::command]
fn cancel(st: State<AppState>) {
    if let Some(c) = st.job.lock().unwrap().as_mut() {
        // The engine runs the lifter, the compiler and the translator as children: end the whole tree.
        let mut k = Command::new("taskkill");
        k.args(["/PID", &c.id().to_string(), "/T", "/F"]);
        #[cfg(windows)]
        k.creation_flags(CREATE_NO_WINDOW);
        if k.status().is_err() {
            let _ = c.kill();
        }
    }
}

#[tauri::command]
fn open_folder(st: State<AppState>, which: String) -> Result<(), String> {
    let p = &st.paths;
    let dir = match which.as_str() {
        "save" => p.data.join("save"),
        "logs" => p.data.join("logs"),
        "data" => p.data.clone(),
        "mods" => mods::mods_dir(&p.data),
        "amiibo" => p.data.join("amiibo"),
        _ => p.app.clone(),
    };
    std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
    explorer(&dir, false).map_err(|e| e.to_string())
}

/// The command line Explorer gets: a folder to open, or a file to show selected in its folder. Explorer reads its command line by its own
/// rules: with the quotes round all of `/select,<path>` (what Rust makes of a path with a space in it), or with forward slashes, it opens
/// Documents instead.
fn explorer_args(path: &Path, select: bool) -> String {
    format!("{}\"{}\"", if select { "/select," } else { "" }, path.display().to_string().replace('/', "\\"))
}

fn explorer(path: &Path, select: bool) -> std::io::Result<()> {
    let mut c = Command::new("explorer");
    #[cfg(windows)]
    c.raw_arg(explorer_args(path, select));
    #[cfg(not(windows))]
    c.arg(explorer_args(path, select));
    c.spawn().map(|_| ())
}

/// The file in the engine's line `<path> (<n> files, <n> MB)`. The path itself may hold " (" (Program Files (x86)).
fn report_file(line: &str) -> &str {
    line.rsplit_once(" (").map_or(line, |(path, _)| path)
}

/// Puts a shortcut that starts the game on the desktop; its file name.
#[tauri::command]
async fn make_shortcut(st: State<'_, AppState>) -> Result<String, String> {
    let p = shortcut::make(&st.paths, None)?;
    Ok(p.file_stem().unwrap_or_default().to_string_lossy().into_owned())
}

#[tauri::command]
fn list_mods(st: State<AppState>) -> Vec<mods::Mod> {
    mods::list(&st.paths.data)
}

#[tauri::command]
fn set_mod_enabled(st: State<AppState>, name: String, enabled: bool) -> Result<(), String> {
    mods::set_enabled(&st.paths.data, &name, enabled)
}

#[tauri::command]
fn get_settings(st: State<AppState>) -> BTreeMap<String, String> {
    settings::table().values(&st.paths.data)
}

#[tauri::command]
fn set_setting(st: State<AppState>, id: String, value: String) -> Result<(), String> {
    settings::table().set(&st.paths.data, &id, &value)
}

#[derive(Serialize)]
struct ChoiceOut {
    value: String,
    label: String,
}

/// The choices only this PC knows: its monitors, its audio outputs and the player's amiibo files.
#[tauri::command]
fn dynamic_choices(app: AppHandle, st: State<AppState>) -> BTreeMap<String, Vec<ChoiceOut>> {
    let mut out = BTreeMap::new();
    let mut mons = vec![ChoiceOut { value: "auto".into(), label: "Main monitor".into() }];
    if let Some(w) = app.get_webview_window("main") {
        let primary = w.primary_monitor().ok().flatten().map(|m| *m.position());
        for (i, m) in w.available_monitors().unwrap_or_default().iter().enumerate() {
            let sz = m.size();
            let main = if Some(*m.position()) == primary { ", main" } else { "" };
            mons.push(ChoiceOut { value: (i + 1).to_string(), label: format!("Monitor {} ({} × {}{main})", i + 1, sz.width, sz.height) });
        }
    }
    out.insert("monitors".to_string(), mons);
    let mut audio = vec![ChoiceOut { value: "default".into(), label: "Windows default".into() }];
    for name in settings::audio_devices() {
        audio.push(ChoiceOut { value: name.clone(), label: name });
    }
    out.insert("audio_devices".to_string(), audio);
    let mut amiibo = vec![ChoiceOut { value: String::new(), label: "None".into() }];
    amiibo.extend(settings::amiibo_files(&st.paths.data).into_iter().map(|name| ChoiceOut { value: name.clone(), label: name }));
    out.insert("amiibo_files".to_string(), amiibo);
    out
}

#[tauri::command]
async fn install_iris(app: AppHandle, st: State<'_, AppState>) -> Result<bool, String> {
    let Some(src) = app.dialog().file().set_title("Choose a trusted Iris mod ZIP")
        .add_filter("Iris package", &["zip"]).blocking_pick_file().and_then(|f| f.into_path().ok())
    else { return Ok(false); };
    let job = st.job.lock().unwrap();
    if job.is_some() { return Err("close the game first".into()); }
    let mut cmd = st.paths.engine_cmd("install-iris", &[format!("--iris-zip={}", src.display())]);
    #[cfg(windows)]
    cmd.creation_flags(CREATE_NO_WINDOW);
    let output = cmd.stdin(Stdio::null()).output().map_err(|e| e.to_string())?;
    if !output.status.success() {
        return Err(String::from_utf8_lossy(&output.stdout).trim().to_string());
    }
    Ok(true)
}

/// Copies a Switch save (bf3game*.sav / .tmb, bf3system*.sav) from a folder the player picks into the game's save
/// folder. What is there already is moved to save/backup-<time> first.
#[tauri::command]
async fn import_save(app: AppHandle, st: State<'_, AppState>) -> Result<String, String> {
    if st.job.lock().unwrap().is_some() {
        return Err("close the game first".into());
    }
    let Some(src) = app
        .dialog()
        .file()
        .set_title("Choose the folder with your Xenoblade Chronicles 3 save (bf3game00.sav ...)")
        .blocking_pick_folder()
        .and_then(|f| f.into_path().ok())
    else {
        return Ok(String::new());
    };
    saves::import(&st.paths.data, &src)
}

/// Runs the engine's `report`: one zip with the saves, the settings, the last logs, crash reports and F8 marks.
fn make_report(p: &Paths, note: &str) -> Result<String, String> {
    if !p.python().is_file() || !p.engine().is_file() {
        return Err("this folder is not a complete Aionios Native release".into());
    }
    let mut extra = Vec::new();
    if !note.is_empty() {
        extra.push("--note".to_string());
        extra.push(note.to_string());
    }
    let mut c = p.engine_cmd("report", &extra);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        c.creation_flags(0x0800_0000); // CREATE_NO_WINDOW
    }
    let out = c.stdin(Stdio::null()).output().map_err(|e| format!("could not start the setup engine: {e}"))?;
    let text = String::from_utf8_lossy(&out.stdout);
    match text.lines().rev().find_map(|l| l.strip_prefix("report: ")) {
        Some(l) => Ok(l.to_string()),
        None => Err(format!("no report was made: {}", String::from_utf8_lossy(&out.stderr).lines().last().unwrap_or("the engine said nothing"))),
    }
}

/// Makes the report and shows it in Explorer. Works while the game runs (the files are read, nothing is changed).
#[tauri::command]
async fn bug_report(st: State<'_, AppState>, note: String) -> Result<String, String> {
    let line = make_report(&st.paths, note.trim())?;
    let _ = explorer(Path::new(report_file(&line)), true);
    Ok(line)
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--bug-report") {
        attach_parent_console();
        let data = args.iter().position(|a| a == "--data").and_then(|i| args.get(i + 1)).map(PathBuf::from);
        match make_report(&Paths::new(data), "") {
            Ok(l) => { println!("report: {l}"); std::process::exit(0) }
            Err(e) => { println!("error: {e}"); std::process::exit(1) }
        }
    }
    if args.iter().any(|a| a == "--prepare" || a == "--play" || a == "--shaders") {
        run_cli(&args);
    }
    if args.iter().any(|a| a == "--set" || a == "--get-settings" || a == "--import-save" || a == "--mod" || a == "--list-mods") {
        settings_cli(&args);
    }
    let mut data = None;
    if let Some(i) = args.iter().position(|a| a == "--data") {
        data = args.get(i + 1).map(PathBuf::from);
    }
    let paths = Paths::new(data);
    if args.iter().any(|a| a == "--make-shortcut") {
        attach_parent_console();
        let to = args.iter().position(|a| a == "--to").and_then(|i| args.get(i + 1)).map(PathBuf::from);
        match shortcut::make(&paths, to) {
            Ok(p) => { println!("shortcut: {}", p.display()); std::process::exit(0) }
            Err(e) => { println!("error: {e}"); std::process::exit(1) }
        }
    }
    let mut notice = String::new();
    if args.iter().any(|a| a == "--quick") {
        match shortcut::quick_start(&paths) {
            Some(why) => notice = why,
            None => return,
        }
    }
    tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .manage(AppState { paths, job: Arc::new(Mutex::new(None)), notice: Mutex::new(notice) })
        .invoke_handler(tauri::generate_handler![
            status,
            pick_nup,
            prepare,
            play,
            get_dlss,
            get_fsr,
            cancel,
            open_folder,
            get_settings,
            set_setting,
            dynamic_choices,
            import_save,
            bug_report,
            make_shortcut,
            install_iris,
            list_mods,
            set_mod_enabled
        ])
        .run(tauri::generate_context!())
        .expect("error while running Aionios");
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn explorer_gets_only_the_path_in_quotes() {
        assert_eq!(explorer_args(Path::new(r"D:\Aionios Native\recompdata\reports\a.zip"), true), r#"/select,"D:\Aionios Native\recompdata\reports\a.zip""#);
        assert_eq!(explorer_args(Path::new("D:/games/data"), false), r#""D:\games\data""#);
    }

    #[test]
    fn the_report_line_keeps_a_path_with_brackets() {
        assert_eq!(report_file(r"C:\Program Files (x86)\Aionios\report.zip (9 files, 1.2 MB)"), r"C:\Program Files (x86)\Aionios\report.zip");
        assert_eq!(report_file(r"D:\a.zip"), r"D:\a.zip");
    }
}
