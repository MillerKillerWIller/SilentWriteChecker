//! Central temp-path resolver.
//!
//! Hard rule of this project: NOTHING is ever written to %TEMP%, %TMP% or
//! C:\Windows\Temp. Every temporary/report/log file lives below the
//! workspace-local `TEMP` directory. Environment variables are intentionally
//! ignored so the rule holds even when the process environment disagrees.

use std::path::PathBuf;

pub const WORKSPACE_TEMP: &str = r"G:\KI Projekte\Local Projekt\SilentWriteChecker\TEMP";

/// Root temp directory. Never consults TEMP/TMP/TMPDIR.
pub fn temp_root() -> PathBuf {
    PathBuf::from(WORKSPACE_TEMP)
}

/// Ensures the workspace temp root exists and returns it.
pub fn ensure_temp_root() -> std::io::Result<PathBuf> {
    let root = temp_root();
    std::fs::create_dir_all(&root)?;
    Ok(root)
}

/// Sub-directory below the workspace temp root (e.g. "reports", "logs").
pub fn temp_subdir(name: &str) -> PathBuf {
    temp_root().join(name)
}

/// Default configuration file location.
pub fn config_path() -> PathBuf {
    temp_root().join("config.json")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn temp_root_is_workspace_literal() {
        assert_eq!(temp_root(), PathBuf::from(WORKSPACE_TEMP));
        assert_eq!(
            temp_root().to_string_lossy(),
            r"G:\KI Projekte\Local Projekt\SilentWriteChecker\TEMP"
        );
    }

    #[test]
    fn temp_root_ignores_environment() {
        // The resolver must not contain any system-temp marker regardless of env.
        let p = temp_root().to_string_lossy().to_lowercase();
        assert!(!p.contains("appdata"));
        assert!(!p.contains("windows\\temp"));
        assert!(p.ends_with(r"silentwritechecker\temp"));
    }

    #[test]
    fn subdirs_and_config_are_below_root() {
        assert!(temp_subdir("reports").starts_with(temp_root()));
        assert!(temp_subdir("logs").starts_with(temp_root()));
        assert!(config_path().starts_with(temp_root()));
    }
}
