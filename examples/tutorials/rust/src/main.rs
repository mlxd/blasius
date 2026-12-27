// SPDX-License-Identifier: Apache-2.0
//! A smooth curve with error bars through noisy points, on BLASius.
//!
//! Gaussian process regression: from 400 noisy measurements of a curve we work out the curve at
//! five new points, and how sure we are at each. The code is plain `ndarray` and `ndarray-linalg`;
//! only `build.rs` knows about BLASius, and `provider_of`, which asks it who did the work.
//!
//! docs/tutorials/rust.md goes through it, and shows how to build and run it.

use std::error::Error;
use std::ffi::{c_char, c_int, c_void, CStr, CString};
use std::path::Path;
use std::process::ExitCode;

use ndarray::{array, Array1, Array2, Axis};
use ndarray_linalg::{Cholesky, Diag, SolveTriangular, UPLO};

/// How alike the curve is at two points: 1 at the same point, almost 0 when they are far apart.
fn kernel(a: &Array1<f64>, b: &Array1<f64>) -> Array2<f64> {
    Array2::from_shape_fn((a.len(), b.len()), |(i, j)| {
        (-(a[i] - b[j]).powi(2) / 2.0).exp()
    })
}

fn run() -> Result<(), Box<dyn Error>> {
    // The measurements: a sine, and a small fast wave in the place of noise.
    let n = 400;
    let x = Array1::from_shape_fn(n, |i| 10.0 * i as f64 / (n - 1) as f64);
    let y = x.mapv(|x| x.sin() + 0.1 * (37.0 * x).cos());

    // K = L L^T: how alike the measurements are to each other, with the noise on the diagonal.
    let k = kernel(&x, &x) + Array2::<f64>::eye(n) * 0.01;
    let l = k.cholesky(UPLO::Lower).map_err(|e| {
        format!("The Cholesky factorisation failed ({e}). More noise on the diagonal helps.")
    })?;

    // Solve K alpha = y in two steps: L z = y, then L^T alpha = z.
    let z = l.solve_triangular(UPLO::Lower, Diag::NonUnit, &y)?;
    let alpha = l.t().solve_triangular(UPLO::Upper, Diag::NonUnit, &z)?;

    // The curve at the new points, then what the measurements leave uncertain there.
    let new_x = array![0.5, 2.5, 5.0, 7.5, 9.5];
    let cross = kernel(&x, &new_x);
    let mean = cross.t().dot(&alpha);
    let v = l.solve_triangular(UPLO::Lower, Diag::NonUnit, &cross)?;
    let variance = 1.0 - v.mapv(|v| v * v).sum_axis(Axis(0));

    println!("     x   sin(x)    curve  error bar");
    for j in 0..new_x.len() {
        let error_bar = 2.0 * variance[j].sqrt();
        println!(
            "{:6.4}  {:7.4}  {:7.4}     {:6.4}",
            new_x[j],
            new_x[j].sin(),
            mean[j],
            error_bar
        );
    }
    println!("BLASius used {}", provider_of("cblas_dgemv")?);
    Ok(())
}

/// `blasius_routine_route` in <blasius/blasius_runtime.h>.
#[repr(C)]
struct RoutineRoute {
    routine: *const c_char,
    route: c_int,
    provider: *const c_char,
}

extern "C" {
    fn blasius_get_route(
        routine: *const c_char,
        width: c_int,
        out: *mut RoutineRoute,
        buf: *mut c_void,
        cap: usize,
        needed: *mut usize,
    ) -> c_int;
    fn blasius_status_string(status: c_int) -> *const c_char;
}

/// Asks BLASius which library serves a routine with 32-bit integers, the ones `ndarray` calls.
fn provider_of(routine: &str) -> Result<String, Box<dyn Error>> {
    const WIDTH_LP64: c_int = 0;
    let name = CString::new(routine)?;
    let mut text = [0u8; 8192]; // BLASius writes the strings of `route` here
    let mut route = RoutineRoute {
        routine: std::ptr::null(),
        route: 0,
        provider: std::ptr::null(),
    };
    // SAFETY: every pointer is valid for the call, and BLASius writes at most `text.len()` bytes.
    let status = unsafe {
        blasius_get_route(
            name.as_ptr(),
            WIDTH_LP64,
            &mut route,
            text.as_mut_ptr().cast(),
            text.len(),
            std::ptr::null_mut(),
        )
    };
    if status != 0 || route.provider.is_null() {
        // SAFETY: BLASius returns a constant string for every status.
        let why = unsafe { CStr::from_ptr(blasius_status_string(status)) };
        return Err(format!(
            "BLASius names no provider for {routine}: {}",
            why.to_string_lossy()
        )
        .into());
    }
    // SAFETY: `provider` points to a string in `text`, which is still alive.
    let library = unsafe { CStr::from_ptr(route.provider) }.to_string_lossy();
    let name = Path::new(&*library).file_name().unwrap_or_default();
    Ok(name.to_string_lossy().into_owned())
}

fn main() -> ExitCode {
    match run() {
        Ok(()) => ExitCode::SUCCESS,
        Err(problem) => {
            eprintln!("{problem}");
            ExitCode::FAILURE
        }
    }
}
