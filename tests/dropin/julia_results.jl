# SPDX-License-Identifier: Apache-2.0
#
# Julia's BLAS and LAPACK users on fixed input, one line per result (check_programs.py).
#
#   julia julia_results.jl [<a library for libblastrampoline to forward to>]
#
# Results are what the factors multiply back to, or sorted values, since a sign or an order may
# differ between two libraries.
using LinearAlgebra, Printf

isempty(ARGS) || BLAS.lbt_forward(ARGS[1])

show_result(name, value) = println(name, (@sprintf(" %.9e", abs(x)) for x in Iterators.take(value, 12))...)

n = 90
a = [sin(i * j) + cos(i + 2j) + 3(i == j) for i in 1:n, j in 1:n]
b = [cos(0.37i + j) for i in 1:n, j in 1:4]
c = a + im * [cos(i * j) for i in 1:n, j in 1:n]
spd = Symmetric(a * a' + n * I)
show_result("matmul", a * b)
show_result("matmul32", round.(Float32.(a) * Float32.(b); digits = 3))
show_result("cmatmul", c * c')
show_result("gemv", c * b[:, 1])
show_result("dot", dot(a[:, 1], a[:, 2]))
show_result("cdot", dot(c[:, 1], c[:, 2]))
show_result("dotu", BLAS.dotu(c[:, 1], c[:, 2]))
show_result("dotc32", round(BLAS.dotc(ComplexF32.(c[:, 1]), ComplexF32.(c[:, 2])); digits = 3))
show_result("nrm2", BLAS.nrm2(c[:, 1]))
show_result("axpby", axpby!(2.0, a[:, 1], 3.0, b[:, 1])) # not one of BLASius's names
show_result("iamax", BLAS.iamax(a[:, 1]))
show_result("solve", a \ b)
show_result("csolve", c \ b)
show_result("lstsq", a[:, 1:40] \ b)
show_result("inv", inv(spd))
show_result("det", logabsdet(a)[1])
show_result("cholesky", cholesky(spd).U)
show_result("eigsym", eigvals(spd))
show_result("eig", sort(abs.(eigvals(a))))
show_result("ceig", sort(abs.(eigvals(c))))
show_result("geneig", sort(abs.(eigvals(a, Matrix(spd)))))
show_result("svd", svdvals(c))
show_result("qr", Matrix(qr(a)) - a .+ 1)
show_result("schur", (s = schur(a); s.Z * s.T * s.Z'))
show_result("gensvd", sort(svdvals(a, Matrix(spd))))
show_result("sylvester", sylvester(a, Matrix(spd), Matrix(b * b')))
show_result("exp", exp(a / 50))
