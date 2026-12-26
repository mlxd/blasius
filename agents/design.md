# Design rules

What a reviewer checks first. The reasons are in the linked records.

**Never break the process we are loaded into**

- Export only names with the `blasius_` prefix from `libblasius` ([ADR 0002](../docs/adr/0002-prefixed-exports-with-compat-libraries.md)).
- Keep the C ABI stable: C types only, no exception across it, no C++ type in it ([ADR 0005](../docs/adr/0005-c-only-abi-with-header-only-cpp-wrapper.md)).
- Prepare a Swap completely, then publish it with one atomic store. A call in flight finishes where it started ([ADR 0009](../docs/adr/0009-swap-is-prepare-then-publish-over-immutable-symbol-tables.md)).
- Work under tcmalloc, jemalloc, mimalloc, ASan and TSan. This rules out `RTLD_DEEPBIND` ([ADR 0001](../docs/adr/0001-targeted-rebinding-for-provider-isolation.md)).
- When something is missing, use the baseline or fail with a message that says what to do. Never return a wrong result quietly.

**C++ is the source**

- Write definitions in C++ and generate the C headers from them.
- Use the language before the preprocessor: templates, `constexpr`, `enum class`, `using`. A macro needs a reason that C++ cannot meet, such as composing an `extern "C"` name.
- The code must build as C++20.
- Follow clang-tidy: change the code, not the check. A `NOLINT` needs a person's yes ([DEVELOPMENT.md](../docs/DEVELOPMENT.md#clang-tidy)).

**Simple first**

- Choose the simplest design that is correct. Do not add complexity to save a nanosecond on a tiny call, but do measure and report the cost.
- Add no option, layer or dependency for a need nobody has yet.

**The user chooses**

- The default works with nothing configured. Anything else is opt-in and documented as such.
- Do not read or write outside the installation unless the user pointed there.
- Give options short `BLASIUS_*` names, with an example to copy.

**Write for a reader who is new here**

- State the requirement, then the default, then the opt-ins.
- Explain why, not only what. Say what was measured and on which machine, and mark what was not.
- Do not send the reader to an issue number from the code or the documentation. State the reason itself.
