# C++ wrapper

Header-only, C++20. It calls only the exported C functions ([ADR 0005](../adr/0005-c-only-abi-with-header-only-cpp-wrapper.md)). Results are `blasius::expected`, which is `std::expected` where the standard library has it and an in-house type with the same interface otherwise.

## C++20 wrapper

`<blasius/blasius.hpp>`

```{doxygenfile} blasius.hpp
:project: blasius
```


## `blasius::expected`

`<blasius/blasius_expected.hpp>`, included by `<blasius/blasius.hpp>`: `std::expected`
where the standard library has it (C++23), otherwise BLASius's own type with the same
interface, in the inline namespace `blasius::own_expected`. The own type is shown here.
`expected<void, E>` is a specialisation with the same members minus the value accessors.

```{doxygendefine} BLASIUS_HAS_STD_EXPECTED
:project: blasius
```

```{doxygenclass} blasius::own_expected::expected
:project: blasius
:members:
```

```{doxygenclass} blasius::own_expected::unexpected
:project: blasius
:members:
```

```{doxygenstruct} blasius::own_expected::unexpect_t
:project: blasius
:members:
```

```{doxygenvariable} unexpect
:project: blasius
```
