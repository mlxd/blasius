# SPDX-License-Identifier: Apache-2.0
#
# Send Julia's BLAS and LAPACK calls to BLASius: julia -L use_blasius.jl your_program.jl

using LinearAlgebra

# The wheel's library with the names that Julia looks for.
folder = readchomp(`python -c "import blasius; print(blasius.get_lib_dir())"`)
BLAS.lbt_forward(joinpath(folder, "blasius", "dropin", "liblapacke64_.so.3"))
