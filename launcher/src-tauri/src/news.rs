// SPDX-License-Identifier: GPL-3.0-or-later
//! A newer release and the desktop shortcut: when the shortcut opens the launcher for it instead of the game.
//!
//! The shortcut asks GitHub while it does what it does at every start anyway, and waits for the answer no longer than
//! LIMIT. An answer that comes later is kept for the next start, and that start does not wait at all. Nothing is asked
//! twice within FRESH. What is remembered lies in `update-check.json` in the data folder; without it, or with a damaged
//! one, the shortcut only asks again.

use std::path::{Path, PathBuf};
use std::sync::mpsc::{channel, Receiver};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};

use crate::{settings, update, Paths};

type Answer = Result<serde_json::Value, String>;

/// How long the check may take, counted from its own start, before the game starts without it.
const LIMIT: Duration = Duration::from_millis(1500);
/// How long an answer counts, in seconds, and also how long a check that failed is not repeated.
const FRESH: u64 = 3600;

#[derive(Serialize, Deserialize, Default, Clone, Debug, PartialEq)]
#[serde(default)]
struct Memory {
    /// When GitHub was asked last (seconds since 1970).
    asked: u64,
    /// The release it named; empty when the check failed.
    latest: String,
    /// The size of its download; 0 when the launcher cannot fetch it itself.
    size: u64,
    /// The last check took longer than LIMIT.
    late: bool,
    /// The player has seen this version in the launcher and chose to play on.
    seen: String,
}

fn file(data: &Path) -> PathBuf {
    data.join("update-check.json")
}

fn load(data: &Path) -> Memory {
    std::fs::read(file(data)).ok().and_then(|b| serde_json::from_slice(&b).ok()).unwrap_or_default()
}

/// Read again right before it is written: the window and a running shortcut may both have something to add.
fn change(data: &Path, f: impl FnOnce(&mut Memory)) {
    let mut m = load(data);
    f(&mut m);
    let tmp = data.join(format!("update-check.{}.tmp", std::process::id()));
    let text = serde_json::to_string(&m).unwrap_or_default();
    if std::fs::write(&tmp, text).and_then(|_| std::fs::rename(&tmp, file(data))).is_err() {
        let _ = std::fs::remove_file(&tmp);
    }
}

fn now() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0)
}

/// 0.1.204 as numbers; None for anything else.
fn version(text: &str) -> Option<[u32; 3]> {
    let mut parts = text.trim().split('.').map(|s| s.parse().ok().filter(|_| s.bytes().all(|c| c.is_ascii_digit())));
    let v = [parts.next()??, parts.next()??, parts.next()??];
    parts.next().is_none().then_some(v)
}

/// Is `latest` a version to open the launcher for?
fn is_news(latest: &str, installed: &str, seen: &str) -> bool {
    match (version(latest), version(installed)) {
        (Some(l), Some(i)) => l > i && version(seen).is_none_or(|s| l > s),
        _ => false,
    }
}

/// Asks GitHub and remembers the answer. `quick`: for the shortcut, which wants to know whether waiting is worth it.
fn ask(p: &Paths, quick: bool) -> Answer {
    let t = Instant::now();
    let a = update::check(p);
    let took = t.elapsed();
    change(&p.data, |m| {
        m.asked = now();
        m.latest = a.as_ref().ok().and_then(|v| v["latest"].as_str()).unwrap_or("").into();
        m.size = a.as_ref().ok().and_then(|v| v["size"].as_u64()).unwrap_or(0);
        if quick {
            m.late = took > LIMIT;
        }
    });
    a
}

/// A check that was started and may not have ended yet.
pub struct Pending {
    answer: Receiver<Answer>,
    since: Instant,
    got: Option<Answer>,
}

impl Pending {
    fn start(f: impl FnOnce() -> Answer + Send + 'static) -> Pending {
        let (tx, answer) = channel();
        std::thread::spawn(move || {
            let _ = tx.send(f());
        });
        Pending { answer, since: Instant::now(), got: None }
    }
    /// The answer, if it is there by `until` after the check began.
    fn by(&mut self, until: Duration) -> Option<&Answer> {
        if self.got.is_none() {
            self.got = self.answer.recv_timeout(until.saturating_sub(self.since.elapsed())).ok();
        }
        self.got.as_ref()
    }
}

/// What the shortcut knows about a newer release while it starts.
pub struct Look {
    memory: Memory,
    installed: String,
    pub pending: Option<Pending>,
}

impl Look {
    /// Starts the check, unless the last one is fresh. None: this copy does not look for updates by itself.
    /// On Windows only: the Linux AppImage cannot put an update in place.
    pub fn start(p: &Paths) -> Option<Look> {
        if !cfg!(windows) || update::kept_by_recomplauncher(p) || !settings::table().launcher_flag(&p.data, "check_updates") {
            return None;
        }
        let memory = load(&p.data);
        let fresh = now().checked_sub(memory.asked).is_some_and(|age| age < FRESH);
        let pending = (!fresh).then(|| {
            let p = p.clone();
            Pending::start(move || ask(&p, true))
        });
        let installed = std::fs::read_to_string(p.app.join("version.txt")).unwrap_or_default().trim().to_string();
        Some(Look { memory, installed, pending })
    }

    /// The release to open the launcher for, in the form of the engine's answer. None: play.
    pub fn news(&mut self) -> Option<serde_json::Value> {
        let m = &self.memory;
        let (latest, size) = match self.pending.as_mut().and_then(|a| a.by(if m.late { Duration::ZERO } else { LIMIT })) {
            Some(Ok(v)) => (v["latest"].as_str().unwrap_or("").to_string(), v["size"].as_u64().unwrap_or(0)),
            Some(Err(_)) => return None, // offline: nothing could be downloaded either
            None => (m.latest.clone(), m.size),
        };
        // without a size the release has no package yet: nothing to update to, and it must not count as seen
        (size > 0 && is_news(&latest, &self.installed, &m.seen))
            .then(|| serde_json::json!({ "current": self.installed, "latest": latest, "newer": true, "size": size }))
    }
}

/// The window's check: the one the shortcut began, when there is one, else a new one.
pub fn check(p: &Paths, begun: Option<Pending>) -> Answer {
    match begun {
        Some(mut b) => b.by(Duration::from_secs(20)).cloned().unwrap_or_else(|| Err("GitHub did not answer".into())),
        None => ask(p, false),
    }
}

/// The player saw this version and plays on with theirs: the shortcut does not stop for it again.
pub fn seen(p: &Paths, latest: &str) {
    if version(latest).is_some() {
        change(&p.data, |m| m.seen = latest.into());
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const MS: Duration = Duration::from_millis(1);

    fn found(latest: &str) -> Answer {
        Ok(serde_json::json!({ "latest": latest, "size": 5 }))
    }
    /// A start of version 0.1.5 that remembers `latest`; the check, if any, answers after `wait`.
    fn start(latest: &str, seen: &str, late: bool, check: Option<(Duration, Answer)>) -> (Option<String>, Duration) {
        let pending = check.map(|(wait, a)| {
            Pending::start(move || {
                std::thread::sleep(wait);
                a
            })
        });
        if late {
            std::thread::sleep(100 * MS); // what the start does meanwhile
        }
        let memory = Memory { asked: 1, latest: latest.into(), size: 1, late, seen: seen.into() };
        let t = Instant::now();
        let n = Look { memory, installed: "0.1.5".into(), pending }.news();
        (n.map(|v| v["latest"].as_str().unwrap().to_string()), t.elapsed())
    }

    #[test]
    fn versions_are_numbers() {
        assert_eq!(version("0.1.204\r\n"), Some([0, 1, 204]));
        for bad in ["", "0.1", "0.1.2.3", "v0.1.2", "0.1.+2", "0.1.x", "0..1", "0.1.99999999999"] {
            assert_eq!(version(bad), None, "{bad}");
        }
    }

    #[test]
    fn only_a_version_not_seen_yet_is_news() {
        assert!(is_news("0.1.10", "0.1.9", ""));
        assert!(!is_news("0.1.9", "0.1.9", "") && !is_news("0.1.8", "0.1.9", ""));
        assert!(!is_news("0.1.10", "0.1.9", "0.1.10"));
        assert!(is_news("0.1.11", "0.1.9", "0.1.10"));
        assert!(!is_news("", "0.1.9", "") && !is_news("0.1.10", "", ""));
    }

    #[test]
    fn an_answer_in_time_counts() {
        assert_eq!(start("", "", false, Some((50 * MS, found("0.1.6")))).0.as_deref(), Some("0.1.6"));
        assert_eq!(start("0.1.6", "", false, Some((50 * MS, found("0.1.5")))).0, None); // that one was taken back
        assert_eq!(start("0.1.6", "", false, Some((50 * MS, Err("offline".into())))).0, None);
        let bare = Ok(serde_json::json!({ "latest": "0.1.6", "size": 0 })); // published without its package
        assert_eq!(start("", "", false, Some((50 * MS, bare))).0, None);
    }

    #[test]
    fn a_slow_answer_costs_the_limit_once() {
        let slow = || Some((5000 * MS, found("0.1.7")));
        let (n, t) = start("", "", false, slow());
        assert!(n.is_none() && t >= LIMIT - 50 * MS && t < LIMIT + 500 * MS, "{t:?}");
        let (n, t) = start("", "", true, slow());
        assert!(n.is_none() && t < 50 * MS, "{t:?}");
        assert_eq!(start("0.1.6", "", true, slow()).0.as_deref(), Some("0.1.6")); // what the last start learned
        assert_eq!(start("", "", true, Some((MS, found("0.1.7")))).0.as_deref(), Some("0.1.7")); // quick again
    }

    #[test]
    fn a_fresh_answer_is_not_asked_for_again() {
        let (n, t) = start("0.1.6", "", false, None);
        assert!(n.as_deref() == Some("0.1.6") && t < 50 * MS);
        assert_eq!(start("0.1.6", "0.1.6", false, None).0, None);
    }

    #[test]
    fn the_window_takes_over_the_check() {
        let p = Paths { app: PathBuf::from("none"), data: std::env::temp_dir().join("aionios-none") };
        let mut b = Pending::start(|| found("0.1.6"));
        assert!(b.by(LIMIT).is_some());
        assert_eq!(check(&p, Some(b)).unwrap()["latest"], "0.1.6");
    }

    #[test]
    fn what_is_remembered() {
        let data = std::env::temp_dir().join(format!("aionios-news-{}", std::process::id()));
        std::fs::create_dir_all(&data).unwrap();
        assert_eq!(load(&data), Memory::default());
        let p = Paths { app: data.clone(), data: data.clone() };
        change(&data, |m| m.latest = "0.1.6".into());
        seen(&p, "0.1.6");
        seen(&p, "nonsense");
        let m = load(&data);
        assert_eq!((m.latest.as_str(), m.seen.as_str()), ("0.1.6", "0.1.6"));
        assert!(ask(&p, true).is_err()); // no engine there
        let m = load(&data);
        assert!(m.asked > 0 && m.latest.is_empty() && m.seen == "0.1.6");
        for damaged in ["", "{", "7", r#"{"asked": -1}"#] {
            std::fs::write(file(&data), damaged).unwrap();
            assert_eq!(load(&data), Memory::default());
        }
        assert_eq!(std::fs::read_dir(&data).unwrap().count(), 1);
        std::fs::remove_dir_all(&data).unwrap();
    }
}
