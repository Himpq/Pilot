use chrono::{DateTime, Local};
use serde::{Deserialize, Serialize};
use serde_json::{Map, Value};
use sha2::{Digest, Sha256};
use std::collections::{BTreeMap, BTreeSet};
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct PilotModuleItem {
    pub name: String,
    pub enabled: bool,
    pub in_config: bool,
    pub on_disk: bool,
    pub size_bytes: u64,
    pub sha256: String,
    pub sha256_short: String,
    pub modified_at: String,
    pub has_module_log: bool,
    pub module_log_bytes: u64,
    pub version: String,
    pub version_source: String,
    pub meta_caps: String,
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct InstalledModuleRecord {
    #[serde(default)]
    version: String,
    #[serde(default)]
    sha256: String,
    #[serde(default)]
    module_id: String,
}

const INSTALLED_META_FILE: &str = ".pilot_installed.json";

/* Frozen legacy release SHA-256 bridge for pre-PILOT_MODULE_META builds;
 * future releases embed @PILOT_META@ directly inside the .so .rodata section. */
const LEGACY_MODULE_VERSIONS: &[(&str, &str, &str)] = &[
    ("pilot_6k.so", "d082a9539bdcbe349184bc7cc325f73eeba19177a4b1896986418f60703a193d", "0.1.0"),
    ("pilot_canvas.so", "40faa04b68aa5989bd26a58af3edb840db66f492b4b25eae6917b6b57aa40ced", "0.3.0"),
    ("pilot_canvas.so", "be03f1dc591e49dad95a37d9f84a65cb49a292b227fb7c17d3f7c8396b9b2324", "0.4.0"),
    ("pilot_desqueeze.so", "60624785a37a5d8c2ec735def0518bdea160c2d8f497485edecc2d2050387260", "0.1.0"),
    ("pilot_handheld_assist.so", "db9a99207631aa92d3ab95b2b76486aac3d5a4db89b5e587232d93368f44b314", "0.1.0-test.1"),
    ("pilot_live_nd.so", "be386aa89c3215a86b923170708599ce3b4a71dbac3361b5cc11a6fe033d8446", "0.1.0-test.1"),
    ("pilot_live_nd.so", "a1aa4b3097f9dc95f5215977284370d16390aca72e5493ece58a28793166dd29", "0.1.0-test.1"),
    ("pilot_live_nd.so", "b50eff34f972ce11ca4fc70c0e564a8340d8191cb6b368c582433a0e3e4c0a55", "0.1.0-test.1"),
    ("pilot_menu_ui.so", "c9695aa158f80cfc61bd2a8dfffa76db2b3ca298dfa6e3014ce29dd409da3ac6", "0.3.1"),
    ("pilot_menu_ui.so", "12537d3a172cc73e474db7b6054452f04be4c7d2cde9b7ecc62b6b91ce1efec4", "0.4.0"),
    ("pilot_pplut_still.so", "e151de77671b5cad18926ba4bae9225254ea44be92c4cc8315819a0419d8ae2f", "0.1.0-test.1"),
    ("pilot_shutter_angle_ap.so", "bd2df1c731198912d0a5fb86b8c45f788631d86e799fa1ab344940c4f8489751", "0.1.0-test.1"),
    ("pilot_utils.so", "0593acbecc9ab8ed2beccee83a79cb724e29caee7301b13fbbadb35ca6038692", "0.1.0"),
    ("pilot_utils.so", "5dc390c86050d05aa62ff6e75c6aad026c6d68718a8303cd29b7ce353f56b7d0", "0.1.1"),
    ("pilot_utils.so", "a6979fff0c7688150b6717c34014f7c354ce030042bac2e0a5a51cbb41808500", "0.1.1"),
    ("pilot_video_modes.so", "8d8782f81fdb40a4c34df7f47003d3b4c23ea865e4fc0a7bd365a3917f98e66c", "0.1.3"),
    ("pilot_video_modes.so", "7a9ccb29b933a391e0c438cd3590faf3f6a0414d8501595261b416b0095aec1a", "0.1.4"),
];

fn pilot_dir_from_drive(drive: &str) -> PathBuf {
    crate::camera::resolve_drive_root(drive).join("pilot")
}

fn load_modules_map(pilot_dir: &Path) -> Result<Map<String, Value>, String> {
    let cfg_path = pilot_dir.join("modules.json");
    let text = match fs::read_to_string(&cfg_path) {
        Ok(text) => text,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(Map::new()),
        Err(e) => return Err(format!("读取 modules.json 失败: {e}")),
    };
    parse_manifest(&text)
}

#[path = "module_limits.rs"]
pub(crate) mod limits;
use limits::*;

fn prepare_local(dir: &Path, mods: &Map<String, Value>, incoming: Option<(&str, u64)>) -> Result<String, String> {
    prepare_manifest(mods, incoming, |name| {
        fs::metadata(dir.join(name)).map_err(|e| format!("无法读取模块 {name}: {e}"))
            .and_then(|m| if m.is_file() { Ok(m.len()) } else { Err(format!("模块不是文件: {name}")) })
    })
}

fn save_modules_map(pilot_dir: &Path, mods: &Map<String, Value>) -> Result<(), String> {
    let content = prepare_local(pilot_dir, mods, None)?;
    write_manifest(pilot_dir, &content)
}

fn write_manifest(pilot_dir: &Path, content: &str) -> Result<(), String> {
    fs::create_dir_all(pilot_dir).map_err(|e| format!("创建 pilot 目录失败: {e}"))?;
    let cfg_path = pilot_dir.join("modules.json");
    if cfg_path.is_file() {
        let bak_path = pilot_dir.join("modules.json.bak");
        fs::copy(&cfg_path, &bak_path).map_err(|e| format!("备份配置失败: {e}"))?;
    }
    fs::write(&cfg_path, content)
        .map_err(|e| format!("写入 modules.json 失败: {e}"))?;
    Ok(())
}

fn sha256_bytes_hex(bytes: &[u8]) -> String {
    format!("{:x}", Sha256::digest(bytes))
}

fn valid_semver_token(ver: &str) -> bool {
    !ver.is_empty()
        && ver
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'.' | b'-' | b'+'))
}

fn parse_embedded_meta(bytes: &[u8]) -> Option<(String, String)> {
    const PREFIX: &[u8] = b"@PILOT_META@";
    let mut i = 0usize;
    while i + PREFIX.len() < bytes.len() {
        let Some(rel) = bytes[i..].windows(PREFIX.len()).position(|w| w == PREFIX) else {
            break;
        };
        let start = i + rel + PREFIX.len();
        let max_end = (start + 256).min(bytes.len());
        let mut end = None;
        for (off, &b) in bytes[start..max_end].iter().enumerate() {
            if b == b'@' {
                end = Some(start + off);
                break;
            }
            if !(0x20..=0x7e).contains(&b) {
                break;
            }
        }
        if let Some(end_idx) = end {
            if let Ok(payload) = std::str::from_utf8(&bytes[start..end_idx]) {
                let mut ver = String::new();
                let mut caps = String::new();
                for part in payload.split(';') {
                    if let Some((k, v)) = part.split_once('=') {
                        match k.trim() {
                            "ver" => ver = v.trim().to_string(),
                            "caps" => caps = v.trim().to_string(),
                            _ => {}
                        }
                    }
                }
                if valid_semver_token(&ver) {
                    return Some((ver, caps));
                }
            }
        }
        i = start;
    }
    None
}

fn lookup_legacy_version(file_name: &str, sha256: &str) -> Option<&'static str> {
    if sha256.is_empty() {
        return None;
    }
    LEGACY_MODULE_VERSIONS
        .iter()
        .find(|(f, h, _)| *f == file_name && h.eq_ignore_ascii_case(sha256))
        .map(|(_, _, v)| *v)
}

fn load_installed_meta(pilot_dir: &Path) -> BTreeMap<String, InstalledModuleRecord> {
    let path = pilot_dir.join(INSTALLED_META_FILE);
    let Ok(raw) = fs::read_to_string(&path) else {
        return BTreeMap::new();
    };
    serde_json::from_str::<BTreeMap<String, InstalledModuleRecord>>(&raw).unwrap_or_default()
}

fn save_installed_meta(pilot_dir: &Path, map: &BTreeMap<String, InstalledModuleRecord>) {
    let path = pilot_dir.join(INSTALLED_META_FILE);
    if map.is_empty() {
        let _ = fs::remove_file(&path);
        return;
    }
    if let Ok(text) = serde_json::to_string_pretty(map) {
        let _ = fs::write(&path, format!("{text}\n"));
    }
}

fn record_installed_meta_at(
    pilot_dir: &Path,
    file_name: &str,
    version: &str,
    sha256: &str,
    module_id: Option<&str>,
) {
    if file_name.trim().is_empty() || version.trim().is_empty() || sha256.trim().is_empty() {
        return;
    }
    let mut map = load_installed_meta(pilot_dir);
    map.insert(
        file_name.to_string(),
        InstalledModuleRecord {
            version: version.trim().to_string(),
            sha256: sha256.trim().to_lowercase(),
            module_id: module_id.unwrap_or("").trim().to_string(),
        },
    );
    save_installed_meta(pilot_dir, &map);
}

fn remove_installed_meta_at(pilot_dir: &Path, file_name: &str) {
    let mut map = load_installed_meta(pilot_dir);
    if map.remove(file_name).is_some() {
        save_installed_meta(pilot_dir, &map);
    }
}

pub fn record_installed_meta(
    drive: &str,
    file_name: &str,
    version: &str,
    sha256: &str,
    module_id: Option<&str>,
) {
    let pilot_dir = pilot_dir_from_drive(drive);
    if pilot_dir.is_dir() {
        record_installed_meta_at(&pilot_dir, file_name, version, sha256, module_id);
    }
}

fn resolve_module_version(
    file_name: &str,
    bytes: &[u8],
    sha256: &str,
    installed_meta: &BTreeMap<String, InstalledModuleRecord>,
) -> (String, String, String) {
    let embedded = parse_embedded_meta(bytes);
    let meta_caps = embedded
        .as_ref()
        .map(|(_, caps)| caps.clone())
        .unwrap_or_default();

    if let Some((ver, _)) = embedded {
        return (ver, "embedded".to_string(), meta_caps);
    }
    if let Some(rec) = installed_meta.get(file_name) {
        if !rec.version.is_empty() && rec.sha256.eq_ignore_ascii_case(sha256) {
            return (rec.version.clone(), "installed_meta".to_string(), meta_caps);
        }
    }
    if let Some(ver) = lookup_legacy_version(file_name, sha256) {
        return (ver.to_string(), "legacy_hash".to_string(), meta_caps);
    }
    (String::new(), String::new(), meta_caps)
}

pub fn quick_module_counts(pilot_dir: &Path) -> (usize, usize) {
    let enabled = load_modules_map(pilot_dir)
        .map(|m| m.values().filter(|v| v.as_bool() == Some(true)).count())
        .unwrap_or(0);
    let total_so = fs::read_dir(pilot_dir)
        .map(|rd| {
            rd.filter_map(|e| e.ok())
                .filter(|e| {
                    e.path()
                        .extension()
                        .and_then(|s| s.to_str())
                        .map(|s| s.eq_ignore_ascii_case("so"))
                        .unwrap_or(false)
                })
                .count()
        })
        .unwrap_or(0);
    (enabled, total_so)
}

pub fn list_modules(drive: &str) -> Result<Vec<PilotModuleItem>, String> {
    let pilot_dir = pilot_dir_from_drive(drive);
    if !pilot_dir.is_dir() {
        return Err(format!("{} 不存在", pilot_dir.display()));
    }

    let mods = load_modules_map(&pilot_dir)?;
    let installed_meta = load_installed_meta(&pilot_dir);
    let mut ordered_names: Vec<String> = mods.keys().cloned().collect();
    let mut seen: BTreeSet<String> = ordered_names.iter().cloned().collect();

    if let Ok(rd) = fs::read_dir(&pilot_dir) {
        let mut extra: Vec<String> = rd
            .filter_map(|e| e.ok())
            .filter_map(|e| {
                let name = e.file_name().to_string_lossy().to_string();
                if name.ends_with(".so") && !seen.contains(&name) {
                    seen.insert(name.clone());
                    Some(name)
                } else {
                    None
                }
            })
            .collect();
        extra.sort();
        ordered_names.extend(extra);
    }

    let mut out = Vec::with_capacity(ordered_names.len());
    for name in ordered_names {
        let in_config = mods.contains_key(&name);
        let enabled = mods.get(&name).and_then(|v| v.as_bool()).unwrap_or(false);
        let so_path = pilot_dir.join(&name);
        let on_disk = so_path.is_file();

        let (size_bytes, modified_at) = if on_disk {
            let meta = fs::metadata(&so_path).ok();
            let sz = meta.as_ref().map(|m| m.len()).unwrap_or(0);
            let mtime = meta
                .and_then(|m| m.modified().ok())
                .map(|t| {
                    let dt: DateTime<Local> = t.into();
                    dt.format("%m-%d %H:%M").to_string()
                })
                .unwrap_or_default();
            (sz, mtime)
        } else {
            (0, String::new())
        };
        let (full_hash, version, version_source, meta_caps) = if on_disk {
            match fs::read(&so_path) {
                Ok(bytes) => {
                    let hash = sha256_bytes_hex(&bytes);
                    let (ver, src, caps) =
                        resolve_module_version(&name, &bytes, &hash, &installed_meta);
                    (hash, ver, src, caps)
                }
                Err(_) => (String::new(), String::new(), String::new(), String::new()),
            }
        } else {
            (String::new(), String::new(), String::new(), String::new())
        };
        let short_hash: String = full_hash.chars().take(12).collect();

        let stem = name.trim_end_matches(".so");
        let mlog_path = pilot_dir.join("modules").join(stem).join("module.log");
        let (has_module_log, module_log_bytes) = match fs::metadata(&mlog_path) {
            Ok(m) if m.is_file() => (true, m.len()),
            _ => (false, 0),
        };

        out.push(PilotModuleItem {
            name,
            enabled,
            in_config,
            on_disk,
            size_bytes,
            sha256: full_hash,
            sha256_short: short_hash,
            modified_at,
            has_module_log,
            module_log_bytes,
            version,
            version_source,
            meta_caps,
        });
    }
    Ok(out)
}

pub fn toggle_module(drive: &str, name: &str, enabled: bool) -> Result<Vec<PilotModuleItem>, String> {
    let pilot_dir = pilot_dir_from_drive(drive);
    let mut mods = load_modules_map(&pilot_dir)?;
    mods.insert(name.to_string(), Value::Bool(enabled));
    save_modules_map(&pilot_dir, &mods)?;
    list_modules(drive)
}

pub fn remove_module(drive: &str, name: &str) -> Result<Vec<PilotModuleItem>, String> {
    if !name.ends_with(".so") || name.contains('\\') || name.contains('/') || name.contains("..") {
        return Err("非法模块文件名".to_string());
    }
    let pilot_dir = pilot_dir_from_drive(drive);
    let so_path = pilot_dir.join(name);
    let mut mods = load_modules_map(&pilot_dir)?;
    mods.shift_remove(name);
    save_modules_map(&pilot_dir, &mods)?;
    if so_path.is_file() {
        fs::remove_file(&so_path).map_err(|e| format!("删除文件失败: {e}"))?;
    }
    remove_installed_meta_at(&pilot_dir, name);
    list_modules(drive)
}

pub fn install_module(
    drive: &str,
    src_path: &str,
    enable: bool,
) -> Result<Vec<PilotModuleItem>, String> {
    let src = Path::new(src_path);
    if !src.is_file() {
        return Err("源文件不存在".to_string());
    }
    let file_name = src
        .file_name()
        .and_then(|s| s.to_str())
        .ok_or_else(|| "无法识别文件名".to_string())?;
    if !valid_name(file_name) {
        return Err("仅支持导入合法的 .so 模块文件（文件名不超过 64 字节）".to_string());
    }
    let src_len = fs::metadata(src)
        .map_err(|e| format!("读取源文件属性失败: {e}"))?
        .len();
    if src_len == 0 || src_len > PILOT_MODULE_MAX_BYTES {
        return Err("模块文件为空或超过单模块 2 MiB 上限".to_string());
    }

    let pilot_dir = pilot_dir_from_drive(drive);
    fs::create_dir_all(&pilot_dir).map_err(|e| format!("创建 pilot 目录失败: {e}"))?;
    let mut mods = load_modules_map(&pilot_dir)?;
    mods.insert(file_name.to_string(), Value::Bool(enable));
    let content = prepare_local(&pilot_dir, &mods, Some((file_name, src_len)))?;

    let dst = pilot_dir.join(file_name);
    fs::copy(src, &dst).map_err(|e| format!("复制模块到 SD 卡失败: {e}"))?;
    write_manifest(&pilot_dir, &content)?;
    list_modules(drive)
}

pub fn backup_modules_json(drive: &str) -> Result<String, String> {
    let pilot_dir = pilot_dir_from_drive(drive);
    let cfg = pilot_dir.join("modules.json");
    if !cfg.is_file() {
        return Err("未找到 modules.json".to_string());
    }
    let ts = Local::now().format("%Y%m%d_%H%M%S");
    let bak = pilot_dir.join(format!("modules.json.{ts}.bak"));
    fs::copy(&cfg, &bak).map_err(|e| format!("备份失败: {e}"))?;
    Ok(bak.display().to_string())
}

pub fn read_log_tail(drive: &str, module_name: Option<&str>, max_lines: usize) -> Result<String, String> {
    let pilot_dir = pilot_dir_from_drive(drive);
    let log_path = match module_name {
        Some(name) if !name.is_empty() && name != "__main__" => {
            let stem = name.trim_end_matches(".so");
            pilot_dir.join("modules").join(stem).join("module.log")
        }
        _ => pilot_dir.join("log.txt"),
    };

    if !log_path.is_file() {
        return Ok(format!("(暂无日志文件: {})", log_path.display()));
    }

    let mut f = File::open(&log_path).map_err(|e| format!("打开日志失败: {e}"))?;
    let len = f.metadata().map(|m| m.len()).unwrap_or(0);
    let read_window: u64 = 128 * 1024; // Read at most last 128 KB for instant UI
    if len > read_window {
        let _ = f.seek(SeekFrom::End(-(read_window as i64)));
    }
    let mut buf = Vec::new();
    f.read_to_end(&mut buf).map_err(|e| format!("读取日志失败: {e}"))?;
    let text = String::from_utf8_lossy(&buf);
    let lines: Vec<&str> = text.lines().collect();
    let keep = max_lines.max(20).min(1000);
    let start = lines.len().saturating_sub(keep);
    Ok(lines[start..].join("\n"))
}

#[cfg(all(test, windows))]
#[test]
fn oversized_update_keeps_old_files() {
    let root = std::env::temp_dir().join(format!("pilot-update-{}-{}", std::process::id(),
        std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()));
    fs::create_dir(&root).unwrap();
    let card = root.join("pilot");
    fs::create_dir(&card).unwrap();
    let original = r#"{"modules":["a.so","b.so","c.so","d.so","e.so"]}"#;
    fs::write(card.join("modules.json"), original).unwrap();
    for name in ["a.so","b.so","c.so","d.so"] {
        File::create(card.join(name)).unwrap().set_len(PILOT_MODULE_MAX_BYTES - 1).unwrap();
    }
    fs::write(card.join("e.so"), b"old").unwrap();
    let src = root.join("e.so");
    fs::write(&src, b"large").unwrap();
    let err = install_module(root.to_str().unwrap(), src.to_str().unwrap(), true).unwrap_err();
    assert!(err.contains("8 MiB"));
    assert_eq!(fs::read(card.join("e.so")).unwrap(), b"old");
    assert_eq!(fs::read_to_string(card.join("modules.json")).unwrap(), original);
    assert!(!card.join("modules.json.bak").exists());
    fs::remove_dir_all(root).unwrap();
}

#[cfg(test)]
mod version_tests {
    use super::*;

    #[test]
    fn parses_embedded_meta_and_skips_invalid() {
        let blob = b"ELF\x00junk@PILOT_META@broken\x00@PILOT_META@id=utils;ver=0.1.2;caps=pm_hub=1@\x00tail";
        let (ver, caps) = parse_embedded_meta(blob).expect("meta should parse");
        assert_eq!(ver, "0.1.2");
        assert_eq!(caps, "pm_hub=1");
        assert!(parse_embedded_meta(b"no marker here").is_none());
    }

    #[test]
    fn resolves_priority_and_invalidates_stale_installed_meta() {
        let mut meta = BTreeMap::new();
        meta.insert(
            "pilot_utils.so".to_string(),
            InstalledModuleRecord {
                version: "0.1.9".to_string(),
                sha256: "aaaaaaaaaaaaaaaa".to_string(),
                module_id: "utils".to_string(),
            },
        );

        // 1. Embedded wins over installed_meta & legacy_hash
        let (v, src, caps) = resolve_module_version(
            "pilot_utils.so",
            b"\x00@PILOT_META@id=utils;ver=0.1.2;caps=pm_hub=1@\x00",
            "5dc390c86050d05aa62ff6e75c6aad026c6d68718a8303cd29b7ce353f56b7d0",
            &meta,
        );
        assert_eq!((v.as_str(), src.as_str(), caps.as_str()), ("0.1.2", "embedded", "pm_hub=1"));

        // 2. Matching installed_meta resolves when no embedded meta
        let (v, src, _) = resolve_module_version(
            "pilot_utils.so",
            b"plain binary",
            "aaaaaaaaaaaaaaaa",
            &meta,
        );
        assert_eq!((v.as_str(), src.as_str()), ("0.1.9", "installed_meta"));

        // 3. Mismatched hash skips stale installed_meta and hits legacy table
        let (v, src, _) = resolve_module_version(
            "pilot_utils.so",
            b"legacy binary",
            "5dc390c86050d05aa62ff6e75c6aad026c6d68718a8303cd29b7ce353f56b7d0",
            &meta,
        );
        assert_eq!((v.as_str(), src.as_str()), ("0.1.1", "legacy_hash"));

        // 4. Unknown custom build resolves empty
        let (v, src, _) = resolve_module_version("pilot_utils.so", b"custom", "deadbeef", &meta);
        assert_eq!((v.as_str(), src.as_str()), ("", ""));
    }
}
