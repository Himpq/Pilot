use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct FilterI18nText {
    #[serde(default)]
    pub name: String,
    #[serde(default)]
    pub description: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct FilterFiles {
    #[serde(default)]
    pub unit01: String,
    #[serde(default)]
    pub unit0d: String,
    #[serde(default)]
    pub gamma: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct FilterCatalogEntry {
    pub id: String,
    pub name: String,
    #[serde(default)]
    pub author: String,
    #[serde(default)]
    pub devices: Vec<String>,
    #[serde(default)]
    pub tags: Vec<String>,
    #[serde(default)]
    pub preview: String,
    #[serde(default)]
    pub preview_data_url: String,
    pub files: FilterFiles,
    #[serde(default)]
    pub sha256: HashMap<String, String>,
    #[serde(default)]
    pub description: String,
    #[serde(default)]
    pub i18n: HashMap<String, FilterI18nText>,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
struct FilterCatalogDoc {
    #[serde(default)]
    base_preview: String,
    #[serde(default)]
    filters: Vec<FilterCatalogEntry>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct FilterCatalog {
    pub source: String,
    pub base_preview_data_url: String,
    pub filters: Vec<FilterCatalogEntry>,
    pub error: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct InstalledFilterItem {
    pub name: String,
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub unit01: String,
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub unit0d: String,
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub gamma: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, Default)]
struct SdFiltersDoc {
    #[serde(default)]
    filters: Vec<InstalledFilterItem>,
}

fn find_local_filters_dir() -> Option<PathBuf> {
    let mut seeds: Vec<PathBuf> = Vec::new();
    if let Ok(cwd) = std::env::current_dir() {
        seeds.push(cwd);
    }
    if let Ok(exe) = std::env::current_exe() {
        if let Some(p) = exe.parent() {
            seeds.push(p.to_path_buf());
        }
    }
    for seed in seeds {
        let mut cur: Option<&Path> = Some(seed.as_path());
        for _ in 0..8 {
            let Some(dir) = cur else { break };
            let candidate = dir.join("filters").join("catalog.json");
            if candidate.is_file() {
                return Some(dir.join("filters"));
            }
            cur = dir.parent();
        }
    }
    None
}

fn base64_encode(bytes: &[u8]) -> String {
    const TABLE: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::with_capacity((bytes.len() + 2) / 3 * 4);
    for chunk in bytes.chunks(3) {
        let b0 = chunk[0] as u32;
        let b1 = if chunk.len() > 1 { chunk[1] as u32 } else { 0 };
        let b2 = if chunk.len() > 2 { chunk[2] as u32 } else { 0 };
        let n = (b0 << 16) | (b1 << 8) | b2;
        out.push(TABLE[((n >> 18) & 63) as usize] as char);
        out.push(TABLE[((n >> 12) & 63) as usize] as char);
        out.push(if chunk.len() > 1 { TABLE[((n >> 6) & 63) as usize] as char } else { '=' });
        out.push(if chunk.len() > 2 { TABLE[(n & 63) as usize] as char } else { '=' });
    }
    out
}

fn load_preview_data_url(dir: &Path, rel: &str) -> String {
    if rel.trim().is_empty() {
        return String::new();
    }
    let path = dir.join(rel);
    let Ok(bytes) = fs::read(&path) else {
        return String::new();
    };
    let mime = match path
        .extension()
        .and_then(|e| e.to_str())
        .map(|s| s.to_ascii_lowercase())
        .as_deref()
    {
        Some("jpg") | Some("jpeg") => "image/jpeg",
        Some("webp") => "image/webp",
        _ => "image/png",
    };
    format!("data:{mime};base64,{}", base64_encode(&bytes))
}

fn sha256_hex(bytes: &[u8]) -> String {
    let mut hasher = Sha256::new();
    hasher.update(bytes);
    let digest = hasher.finalize();
    digest.iter().map(|b| format!("{b:02x}")).collect()
}

fn sd_utils_dir(drive: &str) -> Result<PathBuf, String> {
    let trimmed = drive.trim().trim_end_matches(['\\', '/']);
    if trimmed.is_empty() {
        return Err("无效的盘符".into());
    }
    let root = PathBuf::from(format!("{trimmed}\\"));
    if !root.exists() {
        return Err(format!("存储卡 {trimmed} 不存在"));
    }
    Ok(root.join("pilot").join("modules").join("pilot_utils"))
}

pub fn fetch_filter_catalog() -> FilterCatalog {
    let Some(dir) = find_local_filters_dir() else {
        return FilterCatalog {
            source: String::new(),
            base_preview_data_url: String::new(),
            filters: Vec::new(),
            error: "未找到本地 filters/catalog.json".into(),
        };
    };
    let catalog_path = dir.join("catalog.json");
    let source = catalog_path.to_string_lossy().to_string();
    match fs::read_to_string(&catalog_path) {
        Ok(raw) => match serde_json::from_str::<FilterCatalogDoc>(&raw) {
            Ok(mut doc) => {
                let base_preview_data_url = load_preview_data_url(&dir, &doc.base_preview);
                for entry in &mut doc.filters {
                    if entry.preview_data_url.is_empty() && !entry.preview.is_empty() {
                        entry.preview_data_url = load_preview_data_url(&dir, &entry.preview);
                    }
                }
                FilterCatalog {
                    source,
                    base_preview_data_url,
                    filters: doc.filters,
                    error: String::new(),
                }
            }
            Err(e) => FilterCatalog {
                source,
                base_preview_data_url: String::new(),
                filters: Vec::new(),
                error: format!("解析 filters/catalog.json 失败: {e}"),
            },
        },
        Err(e) => FilterCatalog {
            source,
            base_preview_data_url: String::new(),
            filters: Vec::new(),
            error: format!("读取 filters/catalog.json 失败: {e}"),
        },
    }
}

pub fn list_sd_filters(drive: &str) -> Result<Vec<InstalledFilterItem>, String> {
    let dir = sd_utils_dir(drive)?;
    let path = dir.join("filters.json");
    if !path.is_file() {
        return Ok(Vec::new());
    }
    let raw = fs::read_to_string(&path).map_err(|e| format!("读取 filters.json 失败: {e}"))?;
    let doc: SdFiltersDoc =
        serde_json::from_str(&raw).map_err(|e| format!("解析 filters.json 失败: {e}"))?;
    Ok(doc.filters)
}

fn copy_filter_asset(
    src_root: &Path,
    rel_src: &str,
    expected_sha: Option<&String>,
    utils_dir: &Path,
    filter_id: &str,
) -> Result<String, String> {
    if rel_src.trim().is_empty() {
        return Ok(String::new());
    }
    let src_path = src_root.join(rel_src);
    let bytes = fs::read(&src_path)
        .map_err(|e| format!("读取本地滤镜文件失败 ({}): {e}", src_path.display()))?;
    if let Some(exp) = expected_sha {
        let exp_norm = exp.trim().to_ascii_lowercase();
        if !exp_norm.is_empty() {
            let actual = sha256_hex(&bytes);
            if actual != exp_norm {
                return Err(format!("SHA-256 校验失败 ({rel_src}): 期望 {exp_norm}，实际 {actual}"));
            }
        }
    }
    let fname = src_path
        .file_name()
        .and_then(|n| n.to_str())
        .ok_or_else(|| format!("无效文件名: {rel_src}"))?;
    // Pilot FileAPI valid_file_name() only allows [A-Za-z0-9_.-] (no '/' subdirs).
    let flat_name = format!("{filter_id}_{fname}");
    let dst_path = utils_dir.join(&flat_name);
    fs::write(&dst_path, &bytes).map_err(|e| format!("写入 {} 失败: {e}", dst_path.display()))?;
    Ok(flat_name)
}

pub fn install_filter(drive: &str, filter_id: &str) -> Result<Vec<InstalledFilterItem>, String> {
    let src_root = find_local_filters_dir().ok_or("未找到本地 filters/catalog.json")?;
    let cat = fetch_filter_catalog();
    if !cat.error.is_empty() {
        return Err(cat.error);
    }
    let entry = cat
        .filters
        .into_iter()
        .find(|f| f.id == filter_id)
        .ok_or_else(|| format!("未找到滤镜: {filter_id}"))?;

    let utils_dir = sd_utils_dir(drive)?;
    fs::create_dir_all(&utils_dir).map_err(|e| format!("创建 pilot_utils 目录失败: {e}"))?;

    let u01_rel = copy_filter_asset(
        &src_root,
        &entry.files.unit01,
        entry.sha256.get("unit01"),
        &utils_dir,
        &entry.id,
    )?;
    let u0d_rel = copy_filter_asset(
        &src_root,
        &entry.files.unit0d,
        entry.sha256.get("unit0d"),
        &utils_dir,
        &entry.id,
    )?;
    let gamma_rel = copy_filter_asset(
        &src_root,
        &entry.files.gamma,
        entry.sha256.get("gamma"),
        &utils_dir,
        &entry.id,
    )?;

    let mut items = list_sd_filters(drive).unwrap_or_default();
    let new_item = InstalledFilterItem {
        name: entry.name.clone(),
        unit01: u01_rel,
        unit0d: u0d_rel,
        gamma: gamma_rel,
    };
    if let Some(pos) = items.iter().position(|x| x.name == entry.name) {
        items[pos] = new_item;
    } else {
        items.push(new_item);
    }

    let doc = SdFiltersDoc { filters: items.clone() };
    let pretty = serde_json::to_string_pretty(&doc).map_err(|e| e.to_string())?;
    fs::write(utils_dir.join("filters.json"), pretty)
        .map_err(|e| format!("写入 filters.json 失败: {e}"))?;
    Ok(items)
}

pub fn remove_filter(drive: &str, name: &str) -> Result<Vec<InstalledFilterItem>, String> {
    let utils_dir = sd_utils_dir(drive)?;
    let mut items = list_sd_filters(drive)?;
    items.retain(|x| x.name != name);
    let doc = SdFiltersDoc { filters: items.clone() };
    let pretty = serde_json::to_string_pretty(&doc).map_err(|e| e.to_string())?;
    fs::write(utils_dir.join("filters.json"), pretty)
        .map_err(|e| format!("写入 filters.json 失败: {e}"))?;
    Ok(items)
}
