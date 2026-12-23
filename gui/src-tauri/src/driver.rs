use serde::Serialize;
use std::path::PathBuf;
use std::process::{Command, Stdio};

#[cfg(target_os = "windows")]
use std::os::windows::process::CommandExt;

#[cfg(target_os = "windows")]
const CREATE_NO_WINDOW: u32 = 0x08000000;

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ServiceDriverStatus {
    pub status: String,
    pub package_installed: Option<bool>,
    pub msc_present: Option<bool>,
    pub msc_service: String,
    pub service: String,
    pub helper_available: bool,
    pub detail: String,
}

fn find_wdi_helper() -> Option<PathBuf> {
    if let Ok(exe) = std::env::current_exe() {
        if let Some(exe_dir) = exe.parent() {
            let bundled = exe_dir
                .join("runtime")
                .join("driver")
                .join("wdi-simple.exe");
            if bundled.is_file() {
                return Some(bundled);
            }
        }
        let mut cur = exe.parent();
        for _ in 0..6 {
            if let Some(d) = cur {
                let cached = d.join(".cache").join("wdi-build").join("wdi-simple.exe");
                if cached.is_file() {
                    return Some(cached);
                }
                cur = d.parent();
            } else {
                break;
            }
        }
    }
    if let Ok(cwd) = std::env::current_dir() {
        let cached = cwd.join(".cache").join("wdi-build").join("wdi-simple.exe");
        if cached.is_file() {
            return Some(cached);
        }
    }
    None
}

pub fn check_service_driver() -> ServiceDriverStatus {
    #[cfg(not(target_os = "windows"))]
    {
        ServiceDriverStatus {
            status: "ok".into(),
            service: "libusb".into(),
            detail: "libusb".into(),
            helper_available: false,
            package_installed: None,
            msc_present: None,
            msc_service: String::new(),
        }
    }
    #[cfg(target_os = "windows")]
    {
        #[derive(serde::Deserialize)]
        #[serde(rename_all = "camelCase")]
        struct Snapshot {
            status: String,
            service: String,
            package_installed: Option<bool>,
            msc_present: Option<bool>,
            msc_service: String,
        }
        let script = concat!(
            include_str!("windows_driver_status.ps1"),
            "\nGet-PilotDriverSnapshot | ConvertTo-Json -Compress"
        );
        let snapshot = Command::new("powershell.exe")
            .args(["-NoProfile", "-NonInteractive", "-Command", script])
            .creation_flags(CREATE_NO_WINDOW)
            .output()
            .ok()
            .filter(|o| o.status.success())
            .and_then(|o| serde_json::from_slice::<Snapshot>(&o.stdout).ok())
            .unwrap_or_else(|| Snapshot {
                status: "unknown".into(),
                service: String::new(),
                package_installed: None,
                msc_present: None,
                msc_service: String::new(),
            });
        ServiceDriverStatus {
            status: snapshot.status,
            service: snapshot.service,
            package_installed: snapshot.package_installed,
            msc_present: snapshot.msc_present,
            msc_service: snapshot.msc_service,
            helper_available: find_wdi_helper().is_some(),
            detail: String::new(),
        }
    }
}

pub fn install_winusb_driver() -> Result<ServiceDriverStatus, String> {
    let helper = find_wdi_helper()
        .ok_or_else(|| "未找到内置驱动安装组件 (runtime/driver/wdi-simple.exe)".to_string())?;

    #[cfg(target_os = "windows")]
    {
        let tmp_base = std::env::temp_dir().join("pilot-winusb");
        let _ = std::fs::create_dir_all(&tmp_base);
        let drv_dir = tmp_base.join("drv");
        let log_path = tmp_base.join("install.log");
        let bat_path = tmp_base.join("run_wdi.bat");
        let _ = std::fs::remove_file(&log_path);

        let bat_content = format!(
            "@echo off\r\n\"{}\" -n \"Sony Service Mode\" -m \"Sony Corporation\" -v 0x054c -p 0x0336 -t 0 -f sony_service_winusb.inf -d \"{}\" -l 2 > \"{}\" 2>&1\r\nexit /b %ERRORLEVEL%\r\n",
            helper.display(),
            drv_dir.display(),
            log_path.display()
        );
        std::fs::write(&bat_path, bat_content)
            .map_err(|e| format!("写入驱动安装脚本失败: {}", e))?;

        let bat_escaped = bat_path.to_string_lossy().replace('\'', "''");
        let ps_script = format!(
            "$p = Start-Process -FilePath 'cmd.exe' -ArgumentList '/c \"{}\"' -Verb RunAs -WindowStyle Hidden -Wait -PassThru; exit $p.ExitCode",
            bat_escaped
        );

        let mut cmd = Command::new("powershell");
        cmd.args([
            "-NoProfile",
            "-ExecutionPolicy",
            "Bypass",
            "-Command",
            &ps_script,
        ])
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .creation_flags(CREATE_NO_WINDOW);

        let out = cmd
            .output()
            .map_err(|e| format!("拉起管理员授权失败: {}", e))?;

        let code = out.status.code().unwrap_or(-1);
        if code != 0 {
            let err = String::from_utf8_lossy(&out.stderr).trim().to_string();
            if err.contains("canceled") || err.contains("取消") {
                return Err("已取消管理员授权".to_string());
            }
            let log_tail = std::fs::read_to_string(&log_path)
                .ok()
                .map(|s| {
                    s.lines()
                        .rev()
                        .find(|l| !l.trim().is_empty())
                        .unwrap_or("")
                        .trim()
                        .to_string()
                })
                .unwrap_or_default();
            if !log_tail.is_empty() {
                return Err(format!("WinUSB 安装失败 ({}): {}", code, log_tail));
            }
            return Err(format!("WinUSB 驱动安装未完成 (退出码 {})", code));
        }
    }

    Ok(check_service_driver())
}

#[cfg(all(test, target_os = "windows"))]
mod status_tests {
    use super::*;

    #[test]
    fn windows_driver_status_entry_point() {
        let s = check_service_driver();
        assert!([
            "absent",
            "unknown",
            "ok",
            "missing",
            "deviceError",
            "mixed",
            "conflict"
        ]
        .contains(&s.status.as_str()));
        if s.status == "ok" {
            assert!(s
                .service
                .split(", ")
                .all(|n| n.eq_ignore_ascii_case("WinUSB") || n.eq_ignore_ascii_case("libusbK")));
            assert!(!s.service.is_empty());
        }
        if s.status == "absent" {
            assert!(s.service.is_empty());
        }
        println!(
            "Driver status: {} | Manager INF: {:?} | MSC present: {:?}",
            s.status, s.package_installed, s.msc_present
        );
    }
}
