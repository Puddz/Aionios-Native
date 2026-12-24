// SPDX-License-Identifier: GPL-3.0-or-later
//! The launcher's settings, read from launcher/settings.json (compiled in): which file each one lives in, its key, its
//! choices or slider range and its default. The page builds its panel from the same file, and
//! tools/build/gen_launcher_manifest.py turns it into recomplauncher.json, so the three never disagree.

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

use serde::Deserialize;

use crate::ini::Ini;

pub const TABLE_JSON: &str = include_str!("../../settings.json");

#[derive(Deserialize, Clone)]
pub struct Config {
    pub id: String,
    pub file: String,
}

#[derive(Deserialize, Clone)]
pub struct Choice {
    pub value: String,
}

#[derive(Deserialize, Clone)]
pub struct Slider {
    pub min: f64,
    pub max: f64,
}

#[derive(Deserialize, Clone)]
pub struct Setting {
    pub id: String,
    #[serde(rename = "in")]
    pub config: String,
    pub key: String,
    #[serde(default)]
    pub default: String,
    #[serde(default)]
    pub choices: Vec<Choice>,
    pub slider: Option<Slider>,
    pub dynamic: Option<String>,
}

#[derive(Deserialize)]
pub struct Table {
    pub configs: Vec<Config>,
    pub settings: Vec<Setting>,
}

pub fn table() -> Table {
    serde_json::from_str(TABLE_JSON).expect("launcher/settings.json does not parse")
}

impl Table {
    fn file_of(&self, data: &Path, config: &str) -> Option<PathBuf> {
        self.configs.iter().find(|c| c.id == config).map(|c| data.join(&c.file))
    }

    /// Every setting's value: what its file says, else its default.
    pub fn values(&self, data: &Path) -> BTreeMap<String, String> {
        let mut cache: BTreeMap<String, Ini> = BTreeMap::new();
        let mut out = BTreeMap::new();
        for s in &self.settings {
            let ini = cache.entry(s.config.clone()).or_insert_with(|| {
                let text = self.file_of(data, &s.config).and_then(|p| std::fs::read_to_string(p).ok()).unwrap_or_default();
                Ini::parse(&text)
            });
            let (sec, key) = s.key.split_once('/').unwrap_or(("", &s.key));
            let v = ini.get(sec, key).filter(|v| !v.is_empty()).unwrap_or_else(|| s.default.clone());
            out.insert(s.id.clone(), v);
        }
        out
    }

    /// Checks `value` against the setting's choices or range and writes it, leaving every other line of the file alone.
    /// nxrt.ini must exist (the setup writes it); controls.ini and launcher.ini are created when missing - the game fills
    /// in the rest of controls.ini on its first start.
    pub fn set(&self, data: &Path, id: &str, value: &str) -> Result<(), String> {
        let s = self.settings.iter().find(|s| s.id == id).ok_or_else(|| format!("{id} is not a launcher setting"))?;
        if let Some(sl) = &s.slider {
            let x: f64 = value.parse().map_err(|_| format!("{id}: {value} is not a number"))?;
            if !(sl.min..=sl.max).contains(&x) {
                return Err(format!("{id}: {value} is outside {}..{}", sl.min, sl.max));
            }
        } else if s.dynamic.is_none() && !s.choices.iter().any(|c| c.value == value) {
            return Err(format!("{id}: {value} is not one of its choices"));
        } else if value.contains(['\n', '\r']) {
            return Err(format!("{id}: a value cannot span lines"));
        }
        let path = self.file_of(data, &s.config).ok_or("unknown settings file")?;
        let text = match std::fs::read_to_string(&path) {
            Ok(t) => t,
            Err(_) if s.config == "main" => return Err("build the game first: nxrt.ini is written by the setup".into()),
            Err(_) => String::new(),
        };
        let mut ini = Ini::parse(&text);
        let (sec, key) = s.key.split_once('/').unwrap_or(("", &s.key));
        ini.set(sec, key, value);
        if let Some(dir) = path.parent() {
            std::fs::create_dir_all(dir).map_err(|e| e.to_string())?;
        }
        std::fs::write(&path, ini.to_text()).map_err(|e| e.to_string())
    }

    /// The launcher's own switch (launcher.ini), "1" unless set otherwise.
    pub fn launcher_flag(&self, data: &Path, id: &str) -> bool {
        self.values(data).get(id).map(|v| v != "0").unwrap_or(true)
    }
}

// ---- choices filled in on this PC -------------------------------------------------------------------------------

/// Active audio outputs by their Windows name ("Speakers (Realtek(R) Audio)"). The runtime takes part of a device's
/// name for [audio] device (services/audio_devices.cpp matches PKEY_Device_FriendlyName), so the name is the value.
#[cfg(windows)]
pub fn audio_devices() -> Vec<String> {
    use winreg::enums::HKEY_LOCAL_MACHINE;
    use winreg::RegKey;
    const RENDER: &str = r"SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Render";
    const DESC: &str = "{a45c254e-df1c-4efd-8020-67d146a850e0},2"; // PKEY_Device_DeviceDesc ("Speakers")
    const IFACE: &str = "{b3f8fa53-0004-438e-9003-51a46e139bfc},6"; // PKEY_DeviceInterface_FriendlyName ("Realtek(R) Audio")
    let mut out = Vec::new();
    let Ok(render) = RegKey::predef(HKEY_LOCAL_MACHINE).open_subkey(RENDER) else { return out };
    for name in render.enum_keys().map_while(Result::ok) {
        let Ok(dev) = render.open_subkey(&name) else { continue };
        let state: u32 = dev.get_value("DeviceState").unwrap_or(0);
        if state != 1 {
            continue; // 1 = DEVICE_STATE_ACTIVE
        }
        let Ok(props) = dev.open_subkey("Properties") else { continue };
        let desc: String = props.get_value(DESC).unwrap_or_default();
        let iface: String = props.get_value(IFACE).unwrap_or_default();
        let full = match (desc.is_empty(), iface.is_empty()) {
            (false, false) => format!("{desc} ({iface})"),
            (false, true) => desc,
            (true, false) => iface,
            _ => continue,
        };
        if !out.contains(&full) {
            out.push(full);
        }
    }
    out.sort();
    out
}

#[cfg(not(windows))]
pub fn audio_devices() -> Vec<String> {
    Vec::new()
}

/// The files in the data folder's amiibo folder that have the size of a dump (runtime/src/services/amiibo_file.cpp checks the rest).
pub fn amiibo_files(data: &Path) -> Vec<String> {
    let mut out: Vec<String> = std::fs::read_dir(data.join("amiibo"))
        .into_iter()
        .flatten()
        .flatten()
        .filter(|e| e.metadata().is_ok_and(|m| m.is_file() && matches!(m.len(), 532 | 540 | 572)))
        .filter_map(|e| e.file_name().into_string().ok())
        .collect();
    out.sort();
    out
}
