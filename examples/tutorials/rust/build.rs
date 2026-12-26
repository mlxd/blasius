// SPDX-License-Identifier: Apache-2.0
//! Links the program to BLASius. `ndarray` calls the standard CBLAS names and `ndarray-linalg` the
//! Fortran ones; two small libraries of BLASius have them, and pass each call to `libblasius`.
//!
//! There are two ways to find BLASius, and you choose:
//!
//!     cargo run                     # an installed BLASius, through pkg-config: no Python
//!     cargo run --features wheel    # the one that `pip install blasius` installed
//!
//! For the first way you can build BLASius from source and install it; that build runs Python. With
//! no Python at all, download the wheel for your machine from https://pypi.org/project/blasius/#files.
//! It is a zip file, and it has the libraries and their pkg-config files in it:
//!
//!     unzip blasius-*.whl -d blasius-wheel
//!     export PKG_CONFIG_PATH="$PWD/blasius-wheel/blasius/lib/pkgconfig"
//!     cargo run

use std::path::PathBuf;
use std::process::{exit, Command};

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    let found = if cfg!(feature = "wheel") {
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
            "Set PKG_CONFIG_PATH to the full path of the lib/pkgconfig folder of an installed BLASius. \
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
    let dir = String::from_utf8_lossy(&output.stdout).trim().to_string();
    PathBuf::from(&dir)
        .canonicalize()
        .map_err(|e| format!("`{program}` named the folder `{dir}`: {e}.\n{help}"))
}
