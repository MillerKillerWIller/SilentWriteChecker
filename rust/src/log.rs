//! File logger writing below `<TEMP>\logs\silentwritechecker.log`.
#![allow(dead_code)] // warn/error/log_path complete the logger API

use crate::util;
use std::fs::OpenOptions;
use std::io::Write;
use std::path::{Path, PathBuf};

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Level {
    Debug = 0,
    Info = 1,
    Warn = 2,
    Error = 3,
}

impl Level {
    pub fn label(self) -> &'static str {
        match self {
            Level::Debug => "DEBUG",
            Level::Info => "INFO",
            Level::Warn => "WARN",
            Level::Error => "ERROR",
        }
    }
}

pub struct Logger {
    min_level: Level,
    path: PathBuf,
}

impl Logger {
    pub fn new(level: &str, log_dir: &Path) -> Result<Logger, String> {
        let min_level = match level {
            "debug" => Level::Debug,
            "info" => Level::Info,
            "warn" => Level::Warn,
            "error" => Level::Error,
            other => return Err(format!("invalid log level \"{}\"", other)),
        };
        std::fs::create_dir_all(log_dir)
            .map_err(|e| format!("cannot create log directory {}: {}", log_dir.display(), e))?;
        Ok(Logger {
            min_level,
            path: log_dir.join("silentwritechecker.log"),
        })
    }

    pub fn log_path(&self) -> &Path {
        &self.path
    }

    pub fn log(&self, level: Level, msg: &str) {
        if level < self.min_level {
            return;
        }
        let line = format!(
            "{} [{}] {}\n",
            util::format_utc(util::now_unix_secs()),
            level.label(),
            msg
        );
        let write_result = OpenOptions::new()
            .create(true)
            .append(true)
            .open(&self.path)
            .and_then(|mut f| f.write_all(line.as_bytes()));
        if let Err(e) = write_result {
            // Never fail silently: fall back to stderr when the log file is unwritable.
            eprintln!("log write failed ({}): {}", self.path.display(), e);
        }
        if level >= Level::Warn {
            eprint!("{}", line);
        }
    }

    pub fn debug(&self, msg: &str) {
        self.log(Level::Debug, msg);
    }
    pub fn info(&self, msg: &str) {
        self.log(Level::Info, msg);
    }
    pub fn warn(&self, msg: &str) {
        self.log(Level::Warn, msg);
    }
    pub fn error(&self, msg: &str) {
        self.log(Level::Error, msg);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn writes_log_lines_to_workspace_temp() {
        let dir = crate::temp_path::temp_subdir("unit-test-logs");
        let _ = std::fs::remove_dir_all(&dir);
        let logger = Logger::new("info", &dir).expect("logger");
        assert!(logger.log_path().starts_with(crate::temp_path::temp_root()));
        logger.debug("hidden debug line");
        logger.info("visible info line");
        let text = std::fs::read_to_string(logger.log_path()).expect("log file");
        assert!(!text.contains("hidden debug line"));
        assert!(text.contains("[INFO] visible info line"));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn rejects_unknown_level() {
        let dir = crate::temp_path::temp_subdir("unit-test-logs");
        assert!(Logger::new("verbose", &dir).is_err());
    }
}
