//! Zero-crate build script: compiles `res/app.rc` with the Windows SDK
//! `rc.exe` and links the resulting resource object into the binary, so the
//! executable carries the application icon (`SWC.ico`) in its Win32 resources.

use std::env;
use std::path::{Path, PathBuf};
use std::process::Command;

fn find_rc() -> Option<PathBuf> {
    if let Ok(rc) = env::var("RC_EXE") {
        let p = PathBuf::from(rc);
        if p.is_file() {
            return Some(p);
        }
    }
    let base = Path::new(r"C:\Program Files (x86)\Windows Kits\10\bin");
    let mut candidates: Vec<PathBuf> = std::fs::read_dir(base)
        .ok()?
        .filter_map(|e| e.ok())
        .map(|e| e.path())
        .filter(|p| p.join("x64").join("rc.exe").is_file())
        .collect();
    candidates.sort();
    candidates.pop().map(|v| v.join("x64").join("rc.exe"))
}

fn main() {
    println!("cargo:rerun-if-changed=res/app.rc");
    println!("cargo:rerun-if-changed=../SWC.ico");
    println!("cargo:rerun-if-env-changed=RC_EXE");

    if env::var("CARGO_CFG_TARGET_OS").as_deref() != Ok("windows") {
        return;
    }

    let out_dir = PathBuf::from(env::var("OUT_DIR").expect("OUT_DIR is set by cargo"));
    let rc = find_rc().expect("rc.exe not found in Windows SDK (set RC_EXE to override)");
    let res = out_dir.join("app.res");

    let status = Command::new(&rc)
        .current_dir("res")
        .arg("/nologo")
        .arg("/fo")
        .arg(&res)
        .arg("app.rc")
        .status()
        .unwrap_or_else(|e| panic!("failed to run rc.exe {}: {e}", rc.display()));
    if !status.success() {
        panic!("rc.exe failed with {status}");
    }

    println!("cargo:rustc-link-arg-bin=silentwritechecker={}", res.display());
}
