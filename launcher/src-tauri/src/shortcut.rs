// SPDX-License-Identifier: GPL-3.0-or-later
//! The desktop shortcut and the start behind it, `Aionios.exe --quick`: the game without the launcher, but the launcher
//! when Shift is held, when there is a newer release the player has not seen yet (news.rs), when something has to be built
//! first, or when the game did not start.

use std::path::{Path, PathBuf};
use std::process::Stdio;

use crate::news::{Look, Pending};
use crate::Paths;

const NAME: &str = "Aionios Native";

/// The arguments of the shortcut. The data folder is named only when it is not the one beside the program.
pub fn arguments(app: &Path, data: &Path) -> String {
    if data == app.join("recompdata") {
        return "--quick".into();
    }
    // A backslash before the closing quote would escape it.
    format!("--quick --data \"{}\"", data.display().to_string().trim_end_matches(['\\', '/']))
}

/// Where the shortcut goes: over one this program made for the same copy of the game, else under a name that is free.
/// `target` says what an existing shortcut starts.
fn place(folder: &Path, exe: &Path, target: impl Fn(&Path) -> Option<PathBuf>) -> PathBuf {
    let same = |a: &Path| a.to_string_lossy().eq_ignore_ascii_case(&exe.to_string_lossy());
    let mut n = 1;
    loop {
        let p = folder.join(if n == 1 { format!("{NAME}.lnk") } else { format!("{NAME} ({n}).lnk") });
        if !p.exists() || target(&p).is_some_and(|t| same(&t)) {
            return p;
        }
        n += 1;
    }
}

/// What a start from the shortcut has to say when it cannot go straight into the game. None: it can.
/// `engine`: what the setup engine's `status` printed.
fn needs_launcher(engine: &serde_json::Value) -> Option<&'static str> {
    let yes = |k: &str| engine[k].as_bool().unwrap_or(false);
    if !yes("built") {
        return Some(if yes("exe") { "This version is new here: press Build once, then play." } else { "" });
    }
    if yes("patches_changed") {
        return Some("The code changes of your mods are not the ones the game was built with. Play builds them in first, which takes about a minute.");
    }
    None
}

/// Why the launcher opens, for its page.
#[derive(Default)]
pub struct Opening {
    /// A line beside Play.
    pub notice: String,
    /// The newer release it opens for.
    pub news: Option<serde_json::Value>,
    /// The look for updates this start began: the page does not ask a second time.
    pub look: Option<Pending>,
}

/// Starts the game from the shortcut and waits for it. None: played, nothing more to do. Some: open the launcher.
pub fn quick_start(p: &Paths) -> Option<Opening> {
    let say = |notice: String| Some(Opening { notice, ..Default::default() });
    if win::shift_held() || !p.python().is_file() || !p.engine().is_file() {
        return say(String::new());
    }
    let Some(_lock) = PlayLock::take(&p.data) else { return None };     // a second double-click while the game starts or runs
    let mut look = Look::start(p); // beside the engine's own look at the build, which takes a moment too
    let mut c = p.engine_cmd("status", &[]);
    win::no_console(&mut c);
    let engine = c.output().ok().and_then(|o| serde_json::from_slice(&o.stdout).ok()).unwrap_or(serde_json::Value::Null);
    if let Some(why) = needs_launcher(&engine) {
        return Some(Opening { notice: why.into(), news: None, look: look.and_then(|l| l.pending) });
    }
    let news = look.as_mut().and_then(|l| l.news());
    if news.is_some() || win::shift_held() {
        return Some(Opening { notice: String::new(), news, look: look.and_then(|l| l.pending) });
    }
    let mut c = p.engine_cmd("play", &[]);
    win::no_console(&mut c);
    match c.stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null()).status() {
        Ok(s) if s.success() => None,
        Ok(s) => say(format!("The game ended with code {}. The log is in the Logs folder.", s.code().unwrap_or(-1))),
        Err(e) => say(format!("The game could not be started: {e}")),
    }
}

/// Held while the launcher or its shortcut runs the game with a data folder, so that the other does not start a second one on the
/// same saves. Windows lets go of it when the program ends, however it ends.
pub struct PlayLock(#[allow(dead_code)] win::Mutex);

impl PlayLock {
    pub fn take(data: &Path) -> Option<PlayLock> {
        // FNV-1a: the name of a Windows mutex may not hold a backslash
        let key = data.to_string_lossy().to_lowercase().replace('/', "\\");
        let h = key.bytes().fold(0xcbf29ce484222325u64, |h, b| (h ^ b as u64).wrapping_mul(0x100000001b3));
        win::Mutex::new(&format!("AioniosNative-play-{h:016x}")).map(PlayLock)
    }
}

/// Makes the shortcut on the desktop, or in `folder`, and returns where it is.
pub fn make(p: &Paths, folder: Option<PathBuf>) -> Result<PathBuf, String> {
    let exe = std::env::current_exe().map_err(|e| e.to_string())?;
    let data = std::path::absolute(&p.data).map_err(|e| e.to_string())?;
    let folder = match folder {
        Some(f) => f,
        None => win::desktop()?,
    };
    let link = place(&folder, &exe, win::target);
    win::write(&link, &exe, &arguments(&p.app, &data), &p.app)?;
    Ok(link)
}

#[cfg(windows)]
mod win {
    use std::os::windows::ffi::{OsStrExt, OsStringExt};
    use std::os::windows::process::CommandExt;
    use std::path::{Path, PathBuf};

    use windows::core::{Interface, HSTRING, PCWSTR};
    use windows::Win32::Foundation::{CloseHandle, GetLastError, ERROR_ALREADY_EXISTS, HANDLE};
    use windows::Win32::System::Com::{
        CoCreateInstance, CoInitializeEx, CoTaskMemFree, IPersistFile, CLSCTX_INPROC_SERVER, COINIT_APARTMENTTHREADED, STGM_READ,
    };
    use windows::Win32::System::Threading::CreateMutexW;
    use windows::Win32::UI::Input::KeyboardAndMouse::{GetAsyncKeyState, VK_SHIFT};
    use windows::Win32::UI::Shell::{FOLDERID_Desktop, IShellLinkW, SHGetKnownFolderPath, ShellLink, KF_FLAG_DEFAULT};

    pub fn no_console(c: &mut std::process::Command) {
        c.creation_flags(crate::CREATE_NO_WINDOW);
    }

    pub fn shift_held() -> bool {
        unsafe { GetAsyncKeyState(VK_SHIFT.0 as i32) < 0 }
    }

    pub struct Mutex(isize);

    impl Mutex {
        /// None when another program holds one of this name.
        pub fn new(name: &str) -> Option<Mutex> {
            unsafe {
                let h = CreateMutexW(None, false, &HSTRING::from(name)).ok()?;
                let taken = GetLastError() == ERROR_ALREADY_EXISTS;
                let m = Mutex(h.0 as isize);
                (!taken).then_some(m)
            }
        }
    }

    impl Drop for Mutex {
        fn drop(&mut self) {
            unsafe {
                let _ = CloseHandle(HANDLE(self.0 as *mut _));
            }
        }
    }

    /// The player's desktop, wherever it is kept (OneDrive moves it).
    pub fn desktop() -> Result<PathBuf, String> {
        unsafe {
            let s = SHGetKnownFolderPath(&FOLDERID_Desktop, KF_FLAG_DEFAULT, None).map_err(|e| e.message())?;
            let p = PathBuf::from(std::ffi::OsString::from_wide(s.as_wide()));
            CoTaskMemFree(Some(s.0 as *const _));
            Ok(p)
        }
    }

    fn link() -> windows::core::Result<IShellLinkW> {
        unsafe {
            let _ = CoInitializeEx(None, COINIT_APARTMENTTHREADED); // already done on this thread: fine
            CoCreateInstance(&ShellLink, None, CLSCTX_INPROC_SERVER)
        }
    }

    fn wide(p: &Path) -> HSTRING {
        HSTRING::from_wide(&p.as_os_str().encode_wide().collect::<Vec<_>>())
    }

    /// The program a shortcut starts.
    pub fn target(lnk: &Path) -> Option<PathBuf> {
        unsafe {
            let l = link().ok()?;
            l.cast::<IPersistFile>().ok()?.Load(&wide(lnk), STGM_READ).ok()?;
            let mut buf = [0u16; 1024];
            l.GetPath(&mut buf, std::ptr::null_mut(), 0).ok()?;
            let n = buf.iter().position(|c| *c == 0)?;
            (n > 0).then(|| PathBuf::from(std::ffi::OsString::from_wide(&buf[..n])))
        }
    }

    pub fn write(lnk: &Path, exe: &Path, args: &str, dir: &Path) -> Result<(), String> {
        let go = || -> windows::core::Result<()> {
            unsafe {
                let l = link()?;
                l.SetPath(&wide(exe))?;
                l.SetArguments(&HSTRING::from(args))?;
                l.SetWorkingDirectory(&wide(dir))?;
                l.SetIconLocation(&wide(exe), 0)?;
                l.SetDescription(&HSTRING::from("Starts the game. Hold Shift for the launcher."))?;
                l.cast::<IPersistFile>()?.Save(PCWSTR(wide(lnk).as_ptr()), true)
            }
        };
        go().map_err(|e| format!("the shortcut could not be made: {}", e.message()))
    }
}

#[cfg(not(windows))]
mod win {
    use std::path::{Path, PathBuf};
    pub fn no_console(_: &mut std::process::Command) {}
    pub fn shift_held() -> bool {
        false
    }
    pub struct Mutex;
    impl Mutex {
        pub fn new(_: &str) -> Option<Mutex> {
            Some(Mutex)
        }
    }
    pub fn desktop() -> Result<PathBuf, String> {
        Err("shortcuts are made on Windows only".into())
    }
    pub fn target(_: &Path) -> Option<PathBuf> {
        None
    }
    pub fn write(_: &Path, _: &Path, _: &str, _: &Path) -> Result<(), String> {
        desktop().map(|_| ())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_data_folder_is_named_only_when_it_is_elsewhere() {
        assert_eq!(arguments(Path::new(r"D:\Aionios Native"), Path::new(r"D:\Aionios Native\recompdata")), "--quick");
        assert_eq!(arguments(Path::new(r"D:\Aionios"), Path::new(r"E:\my data\")), r#"--quick --data "E:\my data""#);
    }

    #[test]
    fn only_a_built_game_starts_without_the_launcher() {
        let s = |t: &str| needs_launcher(&serde_json::from_str(t).unwrap());
        assert_eq!(s(r#"{"built": true, "exe": true, "patches_changed": false}"#), None);
        assert!(s(r#"{"built": false, "exe": true}"#).unwrap().contains("Build"));
        assert_eq!(s(r#"{"built": false, "exe": false}"#), Some(""));
        assert!(s(r#"{"built": true, "exe": true, "patches_changed": true}"#).unwrap().contains("mods"));
        assert_eq!(needs_launcher(&serde_json::Value::Null), Some(""));      // the engine said nothing
    }

    #[test]
    #[cfg(windows)]
    fn a_shortcut_is_replaced_only_when_it_starts_this_program() {
        let dir = std::env::temp_dir().join(format!("aionios-shortcut-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let (mine, other) = (std::env::current_exe().unwrap(), PathBuf::from(std::env::var_os("ComSpec").unwrap()));
        let first = place(&dir, &mine, win::target);
        assert_eq!(first, dir.join("Aionios Native.lnk"));
        win::write(&first, &mine, "--quick", &dir).unwrap();
        assert_eq!(place(&dir, &mine, win::target), first);
        win::write(&first, &other, "", &dir).unwrap();
        assert_eq!(place(&dir, &mine, win::target), dir.join("Aionios Native (2).lnk"));
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    #[cfg(windows)]
    fn one_game_for_each_data_folder() {
        let a = PlayLock::take(Path::new(r"X:\test-a")).expect("free");
        assert!(PlayLock::take(Path::new("x:/TEST-A")).is_none());
        assert!(PlayLock::take(Path::new(r"X:\test-b")).is_some());
        drop(a);
        assert!(PlayLock::take(Path::new(r"X:\test-a")).is_some());
    }
}
