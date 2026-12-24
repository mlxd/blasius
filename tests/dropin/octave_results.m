% SPDX-License-Identifier: Apache-2.0
% Octave's BLAS and LAPACK users on fixed input, one line per result (check_programs.py).
% Results are what the factors multiply back to, or sorted values, since a sign or an order may
% differ between two libraries.
1;
function show(name, value)
  v = abs(value(:));
  printf("%s%s\n", name, sprintf(" %.9e", v(1:min(12, numel(v)))));
end
n = 90;
[i, j] = meshgrid(1:n, 1:n);
a = sin(i .* j) + cos(i + 2 * j) + 3 * eye(n);
b = cos(i(:, 1:4) .* 0.37 + j(:, 1:4));
c = a + 1i * cos(i .* j);
spd = a * a' + n * eye(n);
show("matmul", a * b);
show("cmatmul", c * c');
show("gemv", c * b(:, 1));
show("dot", dot(a(:, 1), a(:, 2)));
show("cdot", dot(c(:, 1), c(:, 2)));
show("solve", a \ b);
show("csolve", c \ b);
show("lstsq", a(:, 1:40) \ b);
show("inv", inv(spd));
show("det", log(abs(det(a))));
show("chol", chol(spd));
show("eigsym", sort(eig(spd)));
show("eig", sort(abs(eig(a))));
show("ceig", sort(abs(eig(c))));
show("svd", svd(c));
[q, r] = qr(a);
show("qr", q * r);
[u, s] = schur(a);
show("schur", u * s * u');
[l, u, p] = lu(a);
show("lu", p' * l * u);
show("expm", expm(a / 50));
show("sparse", (sparse(spd .* (abs(i - j) < 4)) + speye(n)) \ b);
