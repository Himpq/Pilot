use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::{
    atomic::{AtomicBool, Ordering},
    Arc,
};
use std::time::Duration;
use tauri::{AppHandle, Emitter};

#[cfg(target_os = "windows")]
use std::os::windows::process::CommandExt;

#[cfg(target_os = "windows")]
const CREATE_NO_WINDOW: u32 = 0x08000000;

const GUI_VERSION_URL: &str =
    "https://raw.githubusercontent.com/Himpq/Pilot/main/gui/version.json";
const GLOBAL_ANNOUNCEMENT_URL: &str =
    "https://raw.githubusercontent.com/Himpq/Pilot/main/gui/announcement.json";
const GUI_RELEASES_URL: &str = "https://github.com/Himpq/Pilot/releases";

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct GlobalAnnouncement {
    #[serde(default)]
    pub id: String,
    #[serde(default)]
    pub date: String,
    #[serde(default)]
    pub enabled: bool,
    #[serde(default)]
    pub severity: String,
    #[serde(default = "default_dismissible")]
    pub dismissible: bool,
    #[serde(default)]
    pub title: HashMap<String, String>,
    #[serde(default)]
    pub body: HashMap<String, String>,
    #[serde(default)]
    pub url: String,
    #[serde(default, alias = "link_label")]
    pub link_label: HashMap<String, String>,
}

fn default_dismissible() -> bool {
    true
}

/// 解析 announcement.json（数组，最新在前），丢弃 `id` 为空的条目。
/// 是否弹窗由前端结合本地"不再提示"记录决定，这里不做 enabled/body 过滤。
pub fn parse_announcements(raw: &[u8]) -> Result<Vec<GlobalAnnouncement>, String> {
    let body = raw.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(raw);
    let list: Vec<GlobalAnnouncement> =
        serde_json::from_slice(body).map_err(|e| format!("解析 announcement.json 失败: {e}"))?;
    Ok(list
        .into_iter()
        .filter(|ann| !ann.id.trim().is_empty())
        .collect())
}

pub fn fetch_announcements() -> Result<Vec<GlobalAnnouncement>, String> {
    let out = run_curl(&[
        "-fsSL",
        "--connect-timeout",
        "8",
        "--max-time",
        "15",
        GLOBAL_ANNOUNCEMENT_URL,
    ])?;
    if !out.status.success() {
        let err = String::from_utf8_lossy(&out.stderr).trim().to_string();
        return Err(format!("获取全局公告失败: {err}"));
    }
    parse_announcements(&out.stdout)
}

#[derive(Debug, Deserialize)]
struct RemoteGuiManifest {
    version: String,
    #[serde(default)]
    release_tag: String,
    #[serde(default)]
    download_url: String,
    #[serde(default)]
    sha256: String,
    #[serde(default)]
    size_bytes: u64,
    #[serde(default)]
    notes: String,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct GuiUpdateInfo {
    pub current_version: String,
    pub latest_version: String,
    pub has_update: bool,
    pub release_tag: String,
    pub release_url: String,
    pub download_url: String,
    pub sha256: String,
    pub size_bytes: u64,
    pub notes: String,
    pub can_self_update: bool,
}

fn parse_semver(v: &str) -> (u64, u64, u64) {
    let clean = v.trim().trim_start_matches(['v', 'V']);
    let core = clean.split('-').next().unwrap_or(clean);
    let mut parts = core.split('.').map(|s| s.parse::<u64>().unwrap_or(0));
    (
        parts.next().unwrap_or(0),
        parts.next().unwrap_or(0),
        parts.next().unwrap_or(0),
    )
}

fn portable_exe_dir() -> Option<PathBuf> {
    let exe = std::env::current_exe().ok()?;
    let dir = exe.parent()?.to_path_buf();
    if dir.join("runtime").join("pilot").is_dir() {
        Some(dir)
    } else {
        None
    }
}

fn run_curl(args: &[&str]) -> Result<std::process::Output, String> {
    #[cfg(target_os = "windows")]
    let curl_bin = "curl.exe";
    #[cfg(not(target_os = "windows"))]
    let curl_bin = "curl";
    let mut cmd = Command::new(curl_bin);
    cmd.args(args)
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    #[cfg(target_os = "windows")]
    cmd.creation_flags(CREATE_NO_WINDOW);
    cmd.output()
        .map_err(|e| format!("启动 {curl_bin} 失败: {e}"))
}

fn sha256_file(path: &Path) -> Result<(String, u64), String> {
    let bytes = fs::read(path).map_err(|e| format!("读取文件失败: {e}"))?;
    let mut hasher = Sha256::new();
    hasher.update(&bytes);
    Ok((format!("{:x}", hasher.finalize()), bytes.len() as u64))
}

fn find_extracted_root(dir: &Path) -> Option<PathBuf> {
    if dir.join("pilot-gui.exe").is_file() {
        return Some(dir.to_path_buf());
    }
    let entries = fs::read_dir(dir).ok()?;
    for entry in entries.flatten() {
        let sub = entry.path();
        if sub.is_dir() && sub.join("pilot-gui.exe").is_file() {
            return Some(sub);
        }
    }
    None
}

pub fn check_gui_update(current_version: &str) -> Result<GuiUpdateInfo, String> {
    let out = run_curl(&[
        "-fsSL",
        "--connect-timeout",
        "10",
        "--max-time",
        "20",
        GUI_VERSION_URL,
    ])?;
    if !out.status.success() {
        let err = String::from_utf8_lossy(&out.stderr).trim().to_string();
        return Err(format!("获取 GUI 版本信息失败: {err}"));
    }
    let body = out.stdout.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(&out.stdout);
    let manifest: RemoteGuiManifest =
        serde_json::from_slice(body).map_err(|e| format!("解析 version.json 失败: {e}"))?;

    let has_update = parse_semver(&manifest.version) > parse_semver(current_version);
    let release_url = if manifest.release_tag.is_empty() {
        GUI_RELEASES_URL.to_string()
    } else {
        format!("{GUI_RELEASES_URL}/tag/{}", manifest.release_tag)
    };
    let can_self_update = portable_exe_dir().is_some()
        && !manifest.download_url.is_empty()
        && manifest.sha256.trim().len() == 64;

    Ok(GuiUpdateInfo {
        current_version: current_version.to_string(),
        latest_version: manifest.version,
        has_update,
        release_tag: manifest.release_tag,
        release_url,
        download_url: manifest.download_url,
        sha256: manifest.sha256.trim().to_lowercase(),
        size_bytes: manifest.size_bytes,
        notes: manifest.notes,
        can_self_update,
    })
}

#[derive(Clone, Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct GuiUpdateProgress {
    pub stage: String,
    pub downloaded: u64,
    pub total: u64,
    pub percent: u8,
}

fn emit_gui_update_progress(app: &AppHandle, stage: &str, downloaded: u64, total: u64, percent: u8) {
    let _ = app.emit(
        "gui-update-progress",
        GuiUpdateProgress {
            stage: stage.to_string(),
            downloaded,
            total,
            percent,
        },
    );
}

pub fn apply_gui_update(
    app: &AppHandle,
    download_url: &str,
    expected_sha256: &str,
    expected_size: u64,
) -> Result<(), String> {
    #[cfg(not(target_os = "windows"))]
    {
        let _ = (app, download_url, expected_sha256, expected_size);
        return Err("macOS/Linux 版暂不支持应用内自动更新，请前往 GitHub Releases 手动下载最新 DMG。".to_string());
    }
    #[cfg(target_os = "windows")]
    {
    let exe_dir =
        portable_exe_dir().ok_or_else(|| "仅便携版支持原地自动更新，请从 Release 手动下载".to_string())?;
    let expected_sha = expected_sha256.trim().to_lowercase();
    if expected_sha.len() != 64 {
        return Err("缺少有效的 SHA-256 校验值".to_string());
    }

    let tmp_dir = exe_dir.join("data").join("tmp");
    fs::create_dir_all(&tmp_dir).map_err(|e| format!("创建临时目录失败: {e}"))?;
    let zip_part = tmp_dir.join("PilotManager-win64.zip.part");
    let zip_path = tmp_dir.join("PilotManager-win64.zip");
    let extract_dir = tmp_dir.join("gui-update");
    if zip_part.exists() {
        let _ = fs::remove_file(&zip_part);
    }
    if extract_dir.exists() {
        let _ = fs::remove_dir_all(&extract_dir);
    }

    emit_gui_update_progress(app, "downloading", 0, expected_size, 0);

    let done = Arc::new(AtomicBool::new(false));
    let done_bg = Arc::clone(&done);
    let part_bg = zip_part.clone();
    let app_bg = app.clone();
    let monitor = std::thread::spawn(move || {
        while !done_bg.load(Ordering::Relaxed) {
            let cur = fs::metadata(&part_bg).map(|m| m.len()).unwrap_or(0);
            let pct = if expected_size > 0 {
                ((cur.saturating_mul(100)) / expected_size).min(99) as u8
            } else {
                0
            };
            emit_gui_update_progress(&app_bg, "downloading", cur, expected_size, pct);
            std::thread::sleep(Duration::from_millis(150));
        }
    });

    let part_str = zip_part.to_string_lossy().to_string();
    let dl = run_curl(&[
        "-fsSL",
        "--connect-timeout",
        "10",
        "--max-time",
        "120",
        "-o",
        &part_str,
        download_url,
    ]);
    done.store(true, Ordering::Relaxed);
    let _ = monitor.join();

    let dl = dl?;
    if !dl.status.success() {
        let _ = fs::remove_file(&zip_part);
        let err = String::from_utf8_lossy(&dl.stderr).trim().to_string();
        return Err(format!("下载更新包失败: {err}"));
    }

    let dl_size = fs::metadata(&zip_part).map(|m| m.len()).unwrap_or(expected_size);
    emit_gui_update_progress(app, "verifying", dl_size, expected_size.max(dl_size), 100);

    let (actual_sha, actual_size) = sha256_file(&zip_part)?;
    if expected_size > 0 && actual_size != expected_size {
        let _ = fs::remove_file(&zip_part);
        return Err(format!(
            "更新包大小不匹配: 期望 {expected_size} 字节，实际 {actual_size} 字节"
        ));
    }
    if actual_sha != expected_sha {
        let _ = fs::remove_file(&zip_part);
        return Err(format!(
            "更新包 SHA-256 校验失败: 期望 {expected_sha}，实际 {actual_sha}"
        ));
    }

    if zip_path.exists() {
        let _ = fs::remove_file(&zip_path);
    }
    fs::rename(&zip_part, &zip_path).map_err(|e| format!("重命名更新包失败: {e}"))?;

    emit_gui_update_progress(app, "extracting", actual_size, actual_size, 100);

    let ps_cmd = format!(
        "Expand-Archive -LiteralPath '{}' -DestinationPath '{}' -Force",
        zip_path.to_string_lossy().replace('\'', "''"),
        extract_dir.to_string_lossy().replace('\'', "''")
    );
    let mut expand = Command::new("powershell");
    expand
        .args(["-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", &ps_cmd])
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    #[cfg(target_os = "windows")]
    expand.creation_flags(CREATE_NO_WINDOW);
    let expand_out = expand
        .output()
        .map_err(|e| format!("解压更新包失败: {e}"))?;
    if !expand_out.status.success() {
        let err = String::from_utf8_lossy(&expand_out.stderr).trim().to_string();
        return Err(format!("解压更新包失败: {err}"));
    }

    let src_root = find_extracted_root(&extract_dir)
        .ok_or_else(|| "更新包内未找到 pilot-gui.exe".to_string())?;

    // Use PowerShell -File + environment variables so spaces, parentheses (e.g. "(3)"),
    // and non-ASCII characters in paths never trigger cmd.exe /c quote-stripping bugs.
    let script_path = tmp_dir.join("apply-update.ps1");
    let script_body = concat!(
        "$ErrorActionPreference = 'SilentlyContinue'\r\n",
        "$targetPid = [int]$env:PILOT_UPD_PID\r\n",
        "$src = $env:PILOT_UPD_SRC\r\n",
        "$dst = $env:PILOT_UPD_DST\r\n",
        "$tmpDir = Split-Path -Parent $PSCommandPath\r\n",
        "if ($targetPid -gt 0) {\r\n",
        "  try { Wait-Process -Id $targetPid -Timeout 30 -ErrorAction SilentlyContinue } catch {}\r\n",
        "}\r\n",
        "Start-Sleep -Milliseconds 350\r\n",
        "& robocopy $src $dst /E /IS /IT /R:5 /W:1 /XD data | Out-Null\r\n",
        "$exe = Join-Path $dst 'pilot-gui.exe'\r\n",
        "if (Test-Path -LiteralPath $exe) {\r\n",
        "  Start-Process -FilePath $exe -WorkingDirectory $dst\r\n",
        "}\r\n",
        "Remove-Item -LiteralPath (Join-Path $tmpDir 'gui-update') -Recurse -Force -ErrorAction SilentlyContinue\r\n",
        "Remove-Item -LiteralPath (Join-Path $tmpDir 'PilotManager-win64.zip') -Force -ErrorAction SilentlyContinue\r\n",
        "Remove-Item -LiteralPath $PSCommandPath -Force -ErrorAction SilentlyContinue\r\n",
    );
    fs::write(&script_path, script_body).map_err(|e| format!("写入更新脚本失败: {e}"))?;

    emit_gui_update_progress(app, "restarting", actual_size, actual_size, 100);

    let pid = std::process::id().to_string();
    let mut spawn_cmd = Command::new("powershell");
    spawn_cmd
        .args([
            "-NoProfile",
            "-ExecutionPolicy",
            "Bypass",
            "-WindowStyle",
            "Hidden",
            "-File",
            &script_path.to_string_lossy(),
        ])
        .env("PILOT_UPD_PID", &pid)
        .env("PILOT_UPD_SRC", &src_root)
        .env("PILOT_UPD_DST", &exe_dir)
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null());
    #[cfg(target_os = "windows")]
    spawn_cmd.creation_flags(CREATE_NO_WINDOW);
    spawn_cmd
        .spawn()
        .map_err(|e| format!("启动更新脚本失败: {e}"))?;

    app.exit(0);
    Ok(())
    }
}

#[cfg(test)]
mod announcement_tests {
    use super::*;

    #[test]
    fn parses_array_in_file_order_with_defaults() {
        let raw = r#"[
            {
                "id": "second",
                "date": "2027-01-02",
                "enabled": false,
                "title": {"zh-CN": "B"},
                "body": {"en": "second body"}
            },
            {
                "id": "first",
                "date": "2027-01-01",
                "enabled": true,
                "severity": "critical",
                "dismissible": false,
                "title": {"zh-CN": "A"},
                "body": {"zh-CN": "first body"},
                "linkLabel": {"zh-CN": "详情"}
            }
        ]"#;
        let list = parse_announcements(raw.as_bytes()).unwrap();
        let ids: Vec<&str> = list.iter().map(|a| a.id.as_str()).collect();
        assert_eq!(ids, vec!["second", "first"]);

        // 缺省字段：dismissible 默认 true，severity/url 为空。
        assert_eq!(list[0].date, "2027-01-02");
        assert!(!list[0].enabled);
        assert!(list[0].dismissible);
        assert_eq!(list[0].severity, "");
        assert!(list[0].url.is_empty());

        assert!(list[1].enabled);
        assert_eq!(list[1].severity, "critical");
        assert!(!list[1].dismissible);
        assert_eq!(list[1].title["zh-CN"], "A");
        assert_eq!(list[1].link_label["zh-CN"], "详情");
    }

    #[test]
    fn strips_bom_and_drops_entries_without_id() {
        let mut raw = b"\xEF\xBB\xBF".to_vec();
        raw.extend_from_slice(
            br#"[{"id":"keep","body":{"en":"x"}},{"id":"   ","body":{"en":"y"}},{"body":{"en":"z"}}]"#,
        );
        let list = parse_announcements(&raw).unwrap();
        assert_eq!(list.len(), 1);
        assert_eq!(list[0].id, "keep");
    }

    #[test]
    fn missing_date_defaults_to_empty() {
        let list = parse_announcements(br#"[{"id":"a","date":"2027-01-01"},{"id":"b"}]"#).unwrap();
        assert_eq!(list[0].date, "2027-01-01");
        assert_eq!(list[1].date, "");
    }

    #[test]
    fn rejects_legacy_single_object_document() {
        let err = parse_announcements(br#"{"id":"legacy","enabled":true}"#).unwrap_err();
        assert!(err.contains("解析 announcement.json 失败"), "{err}");
    }

    #[test]
    fn serializes_with_camel_case_fields_for_the_frontend() {
        let ann = GlobalAnnouncement {
            id: "x".to_string(),
            date: "2027-01-01".to_string(),
            enabled: true,
            severity: "info".to_string(),
            dismissible: true,
            title: HashMap::new(),
            body: HashMap::from([("zh-CN".to_string(), "正文".to_string())]),
            url: String::new(),
            link_label: HashMap::from([("zh-CN".to_string(), "详情".to_string())]),
        };
        let json = serde_json::to_string(&ann).unwrap();
        assert!(json.contains(r#""linkLabel":{"zh-CN":"详情"}"#), "{json}");
        assert!(json.contains(r#""date":"2027-01-01""#), "{json}");
        assert!(json.contains(r#""body":{"zh-CN":"正文"}"#), "{json}");
    }
}
