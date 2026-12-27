// SPDX-License-Identifier: Apache-2.0
//! Links the program to BLASius. `ndarray` calls the standard CBLAS names and `ndarray-linalg` the
//! Fortran ones; two small libraries of BLASius have them, and pass each call to `libblasius`.
//!
//! There are three ways to find BLASius, and you choose:
//!
//!     cargo run --features wheel                 # the one that `pip install blasius` installed
//!     BLASIUS_LIB_DIR=<its lib folder> cargo run # one you unpacked or installed: no Python
//!     cargo run                                  # one that pkg-config finds: no Python either
//!
//! docs/tutorials/rust.md goes through the first two.

use std::path::PathBuf;
use std::process::{exit, Command};

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    println!("cargo:rerun-if-env-changed=BLASIUS_LIB_DIR");
    let found = if let Ok(dir) = std::env::var("BLASIUS_LIB_DIR") {
        full_path(
            "BLASIUS_LIB_DIR",
            &dir,
            "It is the folder that has libblasius in it.",
        )
    } else if cfg!(feature = "wheel") {
        ask(
            "PYTHON",
            "python3",
            &["-c", "import blasius; print(blasius.get_lib_dir())"],
            "Run `pip install blasius`, and activate that environment or set PYTHON to its python.",
        )
    } else {
        ask(
            "PKG_CONFIG",
            "pkg-config",
            &["--print-errors", "--variable=libdir", "blasius-fortran"],
            "Set BLASIUS_LIB_DIR to the lib folder of a BLASius you unpacked or installed, or \
             PKG_CONFIG_PATH to the full path of the pkgconfig folder in it. \
             To use the Python wheel instead, add `--features wheel`.",
        )
    };
    let dir = found.unwrap_or_else(|problem| {
        eprintln!("BLASius was not found.\n{problem}");
        exit(1)
    });

    println!("cargo:rustc-link-search=native={}", dir.display());
    for library in ["blasius_fortran", "blasius_compat", "blasius"] {
        println!("cargo:rustc-link-arg=-l{library}");
    }
    // So that the program finds libblasius when it starts.
    println!("cargo:rustc-link-arg=-Wl,-rpath,{}", dir.display());
}

/// Runs the program that `variable` names, or else `default`, which prints the folder of the library.
fn ask(variable: &str, default: &str, args: &[&str], help: &str) -> Result<PathBuf, String> {
    for name in [variable, "PATH", "PKG_CONFIG_PATH"] {
        println!("cargo:rerun-if-env-changed={name}");
    }
    let program = std::env::var(variable).unwrap_or(default.into());
    let output = Command::new(&program)
        .args(args)
        .output()
        .map_err(|e| format!("Can't run `{program}`: {e}.\n{help}"))?;
    if !output.status.success() {
        let said = String::from_utf8_lossy(&output.stderr);
        return Err(format!("`{program}` said:\n{}\n{help}", said.trim_end()));
    }
    let dir = String::from_utf8_lossy(&output.stdout);
    full_path(&format!("`{program}`"), dir.trim(), help)
}

/// The full path of the folder that `source` named.
fn full_path(source: &str, dir: &str, help: &str) -> Result<PathBuf, String> {
    PathBuf::from(dir)
        .canonicalize()
        .map_err(|e| format!("{source} named the folder `{dir}`: {e}.\n{help}"))
}
