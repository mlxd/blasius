# Linking a provider statically

**Opt-in.** Read this page if you link a BLAS archive, such as `libopenblas.a`, into your own program
or library, and want BLASius to use it as a provider. You don't need it for the Shipped baseline: a
[static `libblasius`](BUILDING.md#how-the-shipped-baseline-is-delivered) carries that by itself.

Not on macOS: [see below](#macos).

A provider that is linked in has no file that BLASius could open, so a small **registration object**
hands BLASius its list of functions ([ADR 0003](adr/0003-link-time-providers-register-a-symbol-table.md)).
After that it is a provider like any other: Swap, Gaps and thread control work.

## A provider BLASius knows

BLASius installs a registration object per width for `openblas`, `mkl` and `aocl` on Linux x86_64, and
for `openblas` and `armpl` on Linux aarch64. Link
`BLASius::static_<preset>_<width>` and the archive, **whole**:

```cmake
find_package(BLASius REQUIRED)
find_package(Threads REQUIRED)
add_library(openblas_static STATIC IMPORTED)
set_target_properties(openblas_static PROPERTIES IMPORTED_LOCATION /opt/openblas/lib/libopenblas.a)

add_executable(app main.c)
target_link_libraries(app PRIVATE
    BLASius::static_openblas_lp64
    "$<LINK_LIBRARY:WHOLE_ARCHIVE,openblas_static>"
    BLASius::blasius Threads::Threads m)
```

Then select it by its word, from any [configuration source](CONFIGURATION.md#choosing-the-implementation):

```sh
BLASIUS_DENSE_LP64_PROVIDER=openblas ./app      # the registered copy
```

Registration only makes the provider **available**. A library that wants its own copy used states it in
its init code: `blasius_default_provider(BLASIUS_DENSE_LP64, &spec)` with `spec.name = "openblas"`.

What to know:

- **`WHOLE_ARCHIVE` is required.** Without it the link succeeds, but the linker leaves the functions out:
  every routine is then a Gap that the Baseline provider serves, and BLASius logs a Warning.
- **In a shared library,** hide the provider's names, so that nothing else in the process can take its
  calls: `target_link_options(mylib PRIVATE "LINKER:--exclude-libs,libopenblas.a")`.
- **Through an intermediate static library** the target works too, whether BLASius is installed or built
  in place. Without CMake, put `<libdir>/blasius_static_<preset>_<width>.o` on the final link line
  yourself; [CONSUMING.md](CONSUMING.md#what-only-the-cmake-package-has) has the meson line.
- **Don't put the archive ahead of `BLASius::compat`** on the link line. The standard names then bind to
  it directly, which is a Bypass that nothing can see at run time. `blasius_check_names`
  [warns about it](CONSUMING.md#the-check-for-missing-libraries).
- **Don't link `BLASius::fortran`** into the same program as a provider with plain names. The calls the
  provider defines are a Bypass, and one it lacks would find BLASius's own name.

**Which copy is used.** A registered provider comes before a library of the same word that BLASius could
open. `openblas,binding=static_link` allows only the registered one, and `openblas,binding=runtime_load`
only the other. If two libraries in a process register the same word and width, the first keeps it, and
the next is called `<word>@<object file name>`, for example `openblas@libfoo.so`.
`blasius_get_slot_info` reports the Binding mode `static link`.

A shared library with a registration object is never really unloaded by `dlclose`, because the table
points into it.

## A provider of your own

In one source file of the program or library that the provider is linked into, which includes no CBLAS or
LAPACKE header:

```c
#define BLASIUS_PROVIDER_NAME   "myblas"            /* required: the provider word */
#define BLASIUS_PROVIDER_WIDTH  BLASIUS_WIDTH_ILP64 /* required: declared, never probed */
#define BLASIUS_PROVIDER_PREFIX my_                 /* optional: my_cblas_dgemm64_ */
#define BLASIUS_PROVIDER_SUFFIX 64_
#include <blasius/register_provider.h>
```

Link the archive whole, as above, and select it with `BLASIUS_DENSE_ILP64_PROVIDER=myblas`.

## macOS

macOS does not support this yet. Its linker refuses a table entry that the provider lacks, where Linux makes it a
Gap. So BLASius refuses too, with an error at build time:

- a target that links `BLASius::static_<preset>_<width>` stops CMake with
  `BLASius::static_registration_is_not_supported_on_macOS`;
- `blasius/register_provider.h` is a compile error.

Load the provider at run time instead. A static `libblasius` with the embedded Shipped baseline works on
macOS.
