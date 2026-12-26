use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::thread;

use crate::sdcard::{self, PilotModuleItem};

#[cfg(target_os = "windows")]
use std::os::windows::process::CommandExt;

#[cfg(target_os = "windows")]
const CREATE_NO_WINDOW: u32 = 0x08000000;

const OFFICIAL_MODULES_URL: &str =
    "https://raw.githubusercontent.com/Himpq/Pilot/main/modules/modules.json";
const COMMUNITY_URL: &str =
    "https://raw.githubusercontent.com/Himpq/Pilot/main/community.json";

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ModuleI18nText {
    #[serde(default)]
    pub name: String,
    #[serde(default)]
    pub description: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ModuleCompatRule {
    #[serde(default, alias = "min_version")]
    pub min_version: String,
    #[serde(default)]
    pub reason: String,
    #[serde(default)]
    pub i18n: HashMap<String, String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct OfficialModuleEntry {
    pub id: String,
    pub name: String,
    #[serde(default)]
    pub version: String,
    #[serde(default, alias = "release_tag")]
    pub release_tag: String,
    #[serde(default)]
    pub abi: u32,
    #[serde(default)]
    pub devices: Vec<String>,
    #[serde(default)]
    pub modules: Vec<String>,
    #[serde(default)]
    pub artifacts: HashMap<String, String>,
    #[serde(default)]
    pub requires: Vec<String>,
    #[serde(default)]
    pub compat: HashMap<String, ModuleCompatRule>,
    #[serde(default)]
    pub repo: String,
    #[serde(default)]
    pub releases: String,
    #[serde(default, alias = "download_url")]
    pub download_url: String,
    #[serde(default, alias = "size_bytes")]
    pub size_bytes: u64,
    #[serde(default)]
    pub sha256: String,
    #[serde(default)]
    pub description: String,
    #[serde(default, alias = "preview_url")]
    pub preview_url: String,
    #[serde(default, alias = "released_at", alias = "published_at", alias = "updated_at", alias = "publishedAt", alias = "updatedAt")]
    pub released_at: String,
    #[serde(default)]
    pub i18n: HashMap<String, ModuleI18nText>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct CommunityModuleEntry {
    pub id: String,
    pub name: String,
    #[serde(default)]
    pub author: String,
    #[serde(default)]
    pub version: String,
    #[serde(default, alias = "release_tag")]
    pub release_tag: String,
    #[serde(default)]
    pub repo: String,
    #[serde(default)]
    pub releases: String,
    #[serde(default, alias = "download_url")]
    pub download_url: String,
    #[serde(default, alias = "size_bytes")]
    pub size_bytes: u64,
    #[serde(default)]
    pub sha256: String,
    #[serde(default)]
    pub models: Vec<String>,
    #[serde(default)]
    pub firmware: Vec<String>,
    #[serde(default)]
    pub abi: u32,
    #[serde(default)]
    pub requires: Vec<String>,
    #[serde(default)]
    pub status: String,
    #[serde(default)]
    pub description: String,
    #[serde(default)]
    pub notes: String,
    #[serde(default, alias = "released_at", alias = "published_at", alias = "updated_at", alias = "publishedAt", alias = "updatedAt")]
    pub released_at: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct CommunityPortEntry {
    pub id: String,
    pub name: String,
    #[serde(default)]
    pub author: String,
    #[serde(default)]
    pub version: String,
    #[serde(default, alias = "release_tag")]
    pub release_tag: String,
    #[serde(default)]
    pub repo: String,
    #[serde(default)]
    pub releases: String,
    #[serde(default, alias = "download_url")]
    pub download_url: String,
    #[serde(default, alias = "model_id")]
    pub model_id: String,
    #[serde(default)]
    pub camera: String,
    #[serde(default)]
    pub firmware: Vec<String>,
    #[serde(default)]
    pub abi: u32,
    #[serde(default, alias = "cp_uipc")]
    pub cp_uipc: String,
    #[serde(default)]
    pub status: String,
    #[serde(default)]
    pub description: String,
    #[serde(default, alias = "released_at", alias = "published_at", alias = "updated_at", alias = "publishedAt", alias = "updatedAt")]
    pub released_at: String,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct CommunityCatalog {
    pub official_source: String,
    pub community_source: String,
    pub official_modules: Vec<OfficialModuleEntry>,
    pub community_modules: Vec<CommunityModuleEntry>,
    pub ports: Vec<CommunityPortEntry>,
    pub error: String,
}

#[derive(Debug, Deserialize)]
struct OfficialIndexFile {
    #[serde(default)]
    modules: Vec<OfficialModuleEntry>,
}

#[derive(Debug, Deserialize)]
struct CommunityFile {
    #[serde(default)]
    ports: Vec<CommunityPortEntry>,
    #[serde(default)]
    modules: Vec<CommunityModuleEntry>,
}

fn find_vendor_root() -> Option<PathBuf> {
    let check_dir = |d: &Path| -> Option<PathBuf> {
        if d.join("community.json").is_file() {
            return Some(d.to_path_buf());
        }
        let vendor = d.join("_vendor").join("Himpq-Pilot");
        if vendor.join("community.json").is_file() {
            return Some(vendor);
        }
        None
    };

    if let Ok(exe) = std::env::current_exe() {
        if let Some(exe_dir) = exe.parent() {
            let portable = exe_dir.join("runtime").join("pilot");
            if portable.join("community.json").is_file() {
                return Some(portable);
            }
        }
        let mut cur = exe.parent();
        for _ in 0..8 {
            if let Some(d) = cur {
                if let Some(found) = check_dir(d) {
                    return Some(found);
                }
                cur = d.parent();
            } else {
                break;
            }
        }
    }
    if let Ok(cwd) = std::env::current_dir() {
        let mut cur: Option<&Path> = Some(cwd.as_path());
        for _ in 0..6 {
            if let Some(d) = cur {
                if let Some(found) = check_dir(d) {
                    return Some(found);
                }
                cur = d.parent();
            } else {
                break;
            }
        }
    }
    None
}

fn curl_get(url: &str) -> Result<String, String> {
    #[cfg(target_os = "windows")]
    let curl_bin = "curl.exe";
    #[cfg(not(target_os = "windows"))]
    let curl_bin = "curl";
    let mut cmd = Command::new(curl_bin);
    cmd.args([
        "-fsSL",
        "--connect-timeout",
        "6",
        "--max-time",
        "12",
        url,
    ])
    .stdout(Stdio::piped())
    .stderr(Stdio::piped());

    #[cfg(target_os = "windows")]
    cmd.creation_flags(CREATE_NO_WINDOW);

    let out = cmd
        .output()
        .map_err(|e| format!("curl 启动失败: {}", e))?;
    if !out.status.success() {
        let err = String::from_utf8_lossy(&out.stderr).trim().to_string();
        return Err(if err.is_empty() {
            format!("HTTP 请求失败 ({})", out.status)
        } else {
            err
        });
    }
    String::from_utf8(out.stdout).map_err(|e| format!("UTF-8 解码失败: {}", e))
}

fn load_json_with_fallback(url: &str, local_path: Option<PathBuf>) -> (Option<String>, String, Option<String>) {
    match curl_get(url) {
        Ok(body) => (Some(body), "remote".to_string(), None),
        Err(remote_err) => {
            if let Some(path) = local_path {
                if let Ok(raw) = fs::read_to_string(&path) {
                    return (
                        Some(raw.trim_start_matches('\u{feff}').to_string()),
                        "local".to_string(),
                        Some(remote_err),
                    );
                }
            }
            (None, "none".to_string(), Some(remote_err))
        }
    }
}

fn community_cache_dir() -> PathBuf {
    std::env::temp_dir().join("pilot-gui-community-cache")
}

#[derive(Debug, Deserialize)]
struct GitHubReleaseItem {
    #[serde(default)]
    tag_name: String,
    #[serde(default)]
    published_at: String,
    #[serde(default)]
    created_at: String,
}

fn parse_release_dates(raw: &str) -> HashMap<String, String> {
    let mut map = HashMap::new();
    if let Ok(items) = serde_json::from_str::<Vec<GitHubReleaseItem>>(raw) {
        for item in items {
            if item.tag_name.is_empty() {
                continue;
            }
            let ts = if !item.published_at.is_empty() {
                item.published_at
            } else {
                item.created_at
            };
            if !ts.is_empty() {
                map.insert(item.tag_name, ts);
            }
        }
    }
    map
}

fn fetch_repo_release_dates(repo_slug: &str) -> HashMap<String, String> {
    let safe_name = repo_slug.replace('/', "_");
    let cache_path = community_cache_dir().join(format!("{safe_name}_releases.json"));
    if let Ok(meta) = fs::metadata(&cache_path) {
        if let Ok(modified) = meta.modified() {
            if let Ok(age) = std::time::SystemTime::now().duration_since(modified) {
                if age.as_secs() < 180 {
                    if let Ok(raw) = fs::read_to_string(&cache_path) {
                        let parsed = parse_release_dates(&raw);
                        if !parsed.is_empty() {
                            return parsed;
                        }
                    }
                }
            }
        }
    }

    #[cfg(target_os = "windows")]
    let curl_bin = "curl.exe";
    #[cfg(not(target_os = "windows"))]
    let curl_bin = "curl";
    let url = format!("https://api.github.com/repos/{repo_slug}/releases?per_page=100");
    let mut cmd = Command::new(curl_bin);
    cmd.args([
        "-fsSL",
        "--connect-timeout",
        "5",
        "--max-time",
        "10",
        "-H",
        "Accept: application/vnd.github+json",
        "-H",
        "User-Agent: PilotManager",
        &url,
    ])
    .stdout(Stdio::piped())
    .stderr(Stdio::piped());

    #[cfg(target_os = "windows")]
    cmd.creation_flags(CREATE_NO_WINDOW);

    if let Ok(out) = cmd.output() {
        if out.status.success() {
            if let Ok(raw) = String::from_utf8(out.stdout) {
                let parsed = parse_release_dates(&raw);
                if !parsed.is_empty() {
                    let _ = fs::create_dir_all(community_cache_dir());
                    let _ = fs::write(&cache_path, &raw);
                    return parsed;
                }
            }
        }
    }

    if let Ok(raw) = fs::read_to_string(&cache_path) {
        return parse_release_dates(&raw);
    }
    HashMap::new()
}

fn extract_github_repo_slug(url: &str) -> Option<String> {
    let rest = url.strip_prefix("https://github.com/")?;
    let mut parts = rest.split('/');
    let owner = parts.next()?.trim();
    let repo = parts.next()?.trim();
    if owner.is_empty() || repo.is_empty() {
        return None;
    }
    Some(format!("{owner}/{repo}"))
}

fn cmp_released_desc(a: &str, b: &str) -> std::cmp::Ordering {
    a.is_empty()
        .cmp(&b.is_empty())
        .then_with(|| b.cmp(a))
}

pub fn fetch_community_catalog() -> CommunityCatalog {
    let vendor = find_vendor_root();
    let local_official = vendor.as_ref().map(|v| v.join("modules").join("modules.json"));
    let local_community = vendor.as_ref().map(|v| v.join("community.json"));

    let t_official = thread::spawn(move || load_json_with_fallback(OFFICIAL_MODULES_URL, local_official));
    let t_community = thread::spawn(move || load_json_with_fallback(COMMUNITY_URL, local_community));

    let (off_raw, official_source, off_err) = t_official.join().unwrap_or((None, "none".to_string(), None));
    let (com_raw, community_source, com_err) = t_community.join().unwrap_or((None, "none".to_string(), None));

    let mut errors = Vec::new();
    let mut official_modules = Vec::new();
    if let Some(raw) = off_raw {
        match serde_json::from_str::<OfficialIndexFile>(&raw) {
            Ok(parsed) => official_modules = parsed.modules,
            Err(e) => errors.push(format!("modules.json 解析失败: {}", e)),
        }
    } else if let Some(e) = off_err {
        errors.push(format!("modules.json: {}", e));
    }

    let mut community_modules = Vec::new();
    let mut ports = Vec::new();
    if let Some(raw) = com_raw {
        match serde_json::from_str::<CommunityFile>(&raw) {
            Ok(parsed) => {
                community_modules = parsed.modules;
                ports = parsed.ports;
            }
            Err(e) => errors.push(format!("community.json 解析失败: {}", e)),
        }
    } else if let Some(e) = com_err {
        errors.push(format!("community.json: {}", e));
    }

    official_modules.sort_by(|a, b| cmp_released_desc(&a.released_at, &b.released_at));

    let mut repo_slugs: Vec<String> = Vec::new();
    for m in &community_modules {
        if m.released_at.is_empty() && !m.release_tag.is_empty() {
            if let Some(slug) = extract_github_repo_slug(&m.releases)
                .or_else(|| extract_github_repo_slug(&m.repo))
            {
                if !repo_slugs.contains(&slug) {
                    repo_slugs.push(slug);
                }
            }
        }
    }
    for p in &ports {
        if p.released_at.is_empty() && !p.release_tag.is_empty() {
            if let Some(slug) = extract_github_repo_slug(&p.releases)
                .or_else(|| extract_github_repo_slug(&p.repo))
            {
                if !repo_slugs.contains(&slug) {
                    repo_slugs.push(slug);
                }
            }
        }
    }

    if !repo_slugs.is_empty() {
        let mut repo_maps: HashMap<String, HashMap<String, String>> = HashMap::new();
        thread::scope(|s| {
            let handles: Vec<_> = repo_slugs
                .iter()
                .map(|slug| {
                    let slug_ref = slug.as_str();
                    s.spawn(move || (slug_ref.to_string(), fetch_repo_release_dates(slug_ref)))
                })
                .collect();
            for h in handles {
                if let Ok((slug, map)) = h.join() {
                    repo_maps.insert(slug, map);
                }
            }
        });
        for m in &mut community_modules {
            if m.released_at.is_empty() && !m.release_tag.is_empty() {
                if let Some(slug) = extract_github_repo_slug(&m.releases)
                    .or_else(|| extract_github_repo_slug(&m.repo))
                {
                    if let Some(ts) = repo_maps.get(&slug).and_then(|map| map.get(&m.release_tag)) {
                        m.released_at = ts.clone();
                    }
                }
            }
        }
        for p in &mut ports {
            if p.released_at.is_empty() && !p.release_tag.is_empty() {
                if let Some(slug) = extract_github_repo_slug(&p.releases)
                    .or_else(|| extract_github_repo_slug(&p.repo))
                {
                    if let Some(ts) = repo_maps.get(&slug).and_then(|map| map.get(&p.release_tag)) {
                        p.released_at = ts.clone();
                    }
                }
            }
        }
    }

    community_modules.sort_by(|a, b| cmp_released_desc(&a.released_at, &b.released_at));
    ports.sort_by(|a, b| cmp_released_desc(&a.released_at, &b.released_at));

    CommunityCatalog {
        official_source,
        community_source,
        official_modules,
        community_modules,
        ports,
        error: errors.join(" | "),
    }
}

pub fn open_external_url(url: &str) -> Result<(), String> {
    if !url.starts_with("https://") && !url.starts_with("http://") {
        return Err("仅允许打开 http(s) 链接".to_string());
    }
    #[cfg(target_os = "windows")]
    {
        let mut cmd = Command::new("cmd");
        cmd.args(["/c", "start", "", url])
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .creation_flags(CREATE_NO_WINDOW);
        cmd.spawn()
            .map_err(|e| format!("打开浏览器失败: {}", e))?;
    }
    #[cfg(target_os = "macos")]
    {
        Command::new("open")
            .arg(url)
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn()
            .map_err(|e| format!("打开浏览器失败: {}", e))?;
    }
    #[cfg(all(not(target_os = "windows"), not(target_os = "macos")))]
    {
        Command::new("xdg-open")
            .arg(url)
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn()
            .map_err(|e| format!("打开浏览器失败: {}", e))?;
    }
    Ok(())
}

pub fn download_and_install_module(
    drive: &str,
    download_url: &str,
    expected_sha256: &str,
    file_name: Option<&str>,
    version: Option<&str>,
    module_id: Option<&str>,
) -> Result<Vec<PilotModuleItem>, String> {
    if !download_url.starts_with("https://github.com/")
        && !download_url.starts_with("https://objects.githubusercontent.com/")
        && !download_url.starts_with("https://raw.githubusercontent.com/")
    {
        return Err("仅支持从 GitHub 官方地址下载模块".to_string());
    }

    let derived_name = file_name
        .filter(|s| !s.trim().is_empty())
        .or_else(|| download_url.rsplit('/').next())
        .ok_or_else(|| "无法解析模块文件名".to_string())?;
    if !derived_name.to_lowercase().ends_with(".so")
        || derived_name.contains('/')
        || derived_name.contains('\\')
        || derived_name.contains("..")
    {
        return Err(format!("仅支持直接安装 .so 文件: {}", derived_name));
    }

    let tmp_dir = std::env::temp_dir().join("pilot-gui-dl");
    fs::create_dir_all(&tmp_dir).map_err(|e| format!("创建临时目录失败: {}", e))?;
    let tmp_file = tmp_dir.join(derived_name);
    let _ = fs::remove_file(&tmp_file);

    #[cfg(target_os = "windows")]
    let curl_bin = "curl.exe";
    #[cfg(not(target_os = "windows"))]
    let curl_bin = "curl";
    let mut cmd = Command::new(curl_bin);
    cmd.args([
        "-fsSL",
        "--connect-timeout",
        "10",
        "--max-time",
        "60",
        "-o",
        tmp_file.to_string_lossy().as_ref(),
        download_url,
    ])
    .stdout(Stdio::piped())
    .stderr(Stdio::piped());

    #[cfg(target_os = "windows")]
    cmd.creation_flags(CREATE_NO_WINDOW);

    let out = cmd
        .output()
        .map_err(|e| format!("启动下载失败: {}", e))?;
    if !out.status.success() {
        let _ = fs::remove_file(&tmp_file);
        let err = String::from_utf8_lossy(&out.stderr).trim().to_string();
        return Err(if err.is_empty() {
            format!("下载失败 ({})", out.status)
        } else {
            format!("下载失败: {}", err)
        });
    }

    let bytes = fs::read(&tmp_file).map_err(|e| {
        let _ = fs::remove_file(&tmp_file);
        format!("读取下载文件失败: {}", e)
    })?;
    let actual_sha = format!("{:x}", Sha256::digest(&bytes));

    if !expected_sha256.trim().is_empty() {
        let want = expected_sha256.trim().to_lowercase();
        if actual_sha != want {
            let _ = fs::remove_file(&tmp_file);
            return Err(format!(
                "SHA-256 校验失败，已中止安装 (期望 {}..., 实际 {}...)",
                &want[..want.len().min(12)],
                &actual_sha[..actual_sha.len().min(12)]
            ));
        }
    }

    let res = sdcard::install_module(drive, &tmp_file.to_string_lossy(), true);
    let _ = fs::remove_file(&tmp_file);
    let items = res?;
    if let Some(ver) = version.map(str::trim).filter(|s| !s.is_empty()) {
        sdcard::record_installed_meta(drive, derived_name, ver, &actual_sha, module_id);
        return sdcard::list_modules(drive);
    }
    Ok(items)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_official_entry_with_and_without_compat() {
        let legacy_json = r#"{
            "id": "menu_ui",
            "name": "Menu UI",
            "version": "0.4.0",
            "modules": ["pilot_menu_ui.so"],
            "requires": []
        }"#;
        let legacy: OfficialModuleEntry = serde_json::from_str(legacy_json).unwrap();
        assert!(legacy.compat.is_empty());

        let compat_json = r#"{
            "id": "video_modes",
            "name": "Video Modes",
            "version": "0.1.5",
            "modules": ["pilot_video_modes.so"],
            "requires": ["pilot_menu_ui.so"],
            "compat": {
                "pilot_utils.so": {
                    "min_version": "0.1.2",
                    "reason": "Shares WBI PM Hub",
                    "i18n": { "zh-CN": "共用 WBI 休眠恢复 Hub" }
                }
            }
        }"#;
        let modern: OfficialModuleEntry = serde_json::from_str(compat_json).unwrap();
        let rule = modern.compat.get("pilot_utils.so").expect("compat rule");
        assert_eq!(rule.min_version, "0.1.2");
        assert_eq!(rule.reason, "Shares WBI PM Hub");
        assert_eq!(rule.i18n.get("zh-CN").map(String::as_str), Some("共用 WBI 休眠恢复 Hub"));
    }
}

#[test]
fn official_catalog_orders_asset_updates_before_undated_modules() {
    let mut index: OfficialIndexFile = serde_json::from_str(r#"{"modules":[
        {"name":"test","id":"undated"},
        {"name":"test","id":"older","release_tag":"shared","updated_at":"2026-12-19T14:51:51Z"},
        {"name":"test","id":"newer","release_tag":"shared","updated_at":"2026-12-19T17:40:08Z"}
    ]}"#).unwrap();
    index.modules.sort_by(|a, b| cmp_released_desc(&a.released_at, &b.released_at));
    let ids: Vec<_> = index.modules.iter().map(|m| m.id.as_str()).collect();
    assert_eq!(ids, ["newer", "older", "undated"]);
}
