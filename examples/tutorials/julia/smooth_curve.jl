# SPDX-License-Identifier: Apache-2.0
#
# Find a smooth curve, with error bars, through noisy points.

using LinearAlgebra, Printf

# How alike the points of a and b are: 1 at the same place, less further away.
kernel(a, b) = @. exp(-(a - b')^2 / 2)

# 400 measurements of sin(x), each a little off.
n = 400
x = range(0, 10, n)
y = @. sin(x) + 0.1cos(37x)

# Every point against every other one. The 0.01 says how noisy the measurements are.
K = kernel(x, x) + 0.01I

# Find the weights alpha for which K times alpha is y.
L = cholesky(K).L
alpha = L' \ (L \ y)

# The curve and its error bars at five new points.
new = [0.5, 2.5, 5.0, 7.5, 9.5]
Ks = kernel(new, x)
mean = Ks * alpha
V = L \ Ks'
error = 2sqrt.(1 .- vec(sum(abs2, V, dims = 1)))

println("     x   sin(x)    curve  error bar")
for row in zip(new, sin.(new), mean, error)
    @printf("%6.4f  %7.4f  %7.4f     %6.4f\n", row...)
end
