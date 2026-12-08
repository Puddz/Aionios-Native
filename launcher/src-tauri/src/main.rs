// SPDX-License-Identifier: GPL-3.0-or-later
//! Aionios: the launcher of Aionios Native (Xenoblade Chronicles 3 - Nintendo Switch 2 Edition, recompiled).
//!
//! All the real work is the setup engine (engine/xc3_setup.py, run by the bundled Python). This program is its face:
//!
//!   Aionios.exe                               the window: pick your .nup, build, change settings, play
//!   Aionios.exe --prepare --game=<.nup>       headless build, RecompLauncher's `prepare` step (progress lines)
//!   Aionios.exe --play                        start the game without the window (RecompLauncher's `start`)
//!   Aionios.exe --shaders                     translate the shaders the last run met for the first time
//!   any of them: --data <folder>              default: $RECOMPLAUNCHER_DATA, else <this folder>/recompdata
//!
//! Both front ends use the same data folder, so a build made in one is the build the other plays.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod ini;

use std::collections::BTreeMap;
use std::io::{BufRead, BufReader};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::{Arc, Mutex};

use serde::Serialize;
use tauri::{AppHandle, Emitter, State};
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
    fn ini(&self) -> PathBuf {
        self.data.join("nxrt.ini")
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

// ---- the window ---------------------------------------------------------------------------------------------------

struct AppState {
    paths: Paths,
    job: Arc<Mutex<Option<Child>>>,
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
    spawn_job(&app, &st, "prepare", "prepare", extra)
}

#[tauri::command]
fn play(app: AppHandle, st: State<AppState>) -> Result<(), String> {
    spawn_job(&app, &st, "play", "play", Vec::new())
}

/// Downloads NVIDIA's DLSS DLLs (from NVIDIA's own Streamline release, checksums pinned in the engine).
#[tauri::command]
fn get_dlss(app: AppHandle, st: State<AppState>) -> Result<(), String> {
    spawn_job(&app, &st, "dlss", "dlss", Vec::new())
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
        _ => p.app.clone(),
    };
    std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
    Command::new("explorer").arg(&dir).spawn().map_err(|e| e.to_string())?;
    Ok(())
}

/// The settings the page shows. Everything else stays in nxrt.ini and the in-game F1 overlay.
const SETTINGS: &[(&str, &str)] = &[
    ("am", "resolution"),
    ("am", "operation_mode"),
    ("upscale", "render_quality"),
    ("dlss", "upscaler"),
    ("gfx", "present_mode"),
    ("system", "language"),
];

#[tauri::command]
fn get_settings(st: State<AppState>) -> BTreeMap<String, String> {
    let text = std::fs::read_to_string(st.paths.ini()).unwrap_or_default();
    let ini = ini::Ini::parse(&text);
    SETTINGS
        .iter()
        .map(|(s, k)| (format!("{s}.{k}"), ini.get(s, k).unwrap_or_default()))
        .collect()
}

#[tauri::command]
fn set_setting(st: State<AppState>, key: String, value: String) -> Result<(), String> {
    let (s, k) = key.split_once('.').ok_or("bad key")?;
    if !SETTINGS.iter().any(|(a, b)| *a == s && *b == k) {
        return Err(format!("{key} is not a launcher setting"));
    }
    let path = st.paths.ini();
    let text = std::fs::read_to_string(&path).map_err(|_| "build the game first: nxrt.ini is written by the setup")?;
    let mut ini = ini::Ini::parse(&text);
    ini.set(s, k, &value);
    std::fs::write(&path, ini.to_text()).map_err(|e| e.to_string())
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--prepare" || a == "--play" || a == "--shaders") {
        run_cli(&args);
    }
    let mut data = None;
    if let Some(i) = args.iter().position(|a| a == "--data") {
        data = args.get(i + 1).map(PathBuf::from);
    }
    tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .manage(AppState { paths: Paths::new(data), job: Arc::new(Mutex::new(None)) })
        .invoke_handler(tauri::generate_handler![
            status,
            pick_nup,
            prepare,
            play,
            get_dlss,
            cancel,
            open_folder,
            get_settings,
            set_setting
        ])
        .run(tauri::generate_context!())
        .expect("error while running Aionios");
}
