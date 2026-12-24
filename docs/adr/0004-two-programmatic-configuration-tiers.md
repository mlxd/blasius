---
status: accepted
---

# Two programmatic configuration tiers

Several Consumers share the one `libblasius` instance in a process. A single programmatic tier above the environment would let any Consumer library override the user's environment variables and config file, and two Consumers that configure BLASius would be last-writer-wins by import order. So programmatic configuration is split into two tiers, chosen by which call is made (`blasius_set_<field>` or `blasius_default_<field>`). Sources, highest first:

1. **Application override**: speaks for the process and outranks everything.
2. Environment (`BLASIUS_*`).
3. Config file from the installed environment (`blasius.toml`, or a file or text injected before first use, which keeps this rank).
4. **Consumer default**: a Consumer library's preference, used only when nothing above it sets the field.
5. Default search, or Best-available search when a higher source selects `auto`.

Within one source the most specific key wins: `dense.lp64` beats the width-less `dense`, which beats `dense.all`.

BLASius can't verify that a caller really is the application, so the tiers are a convention. They are made visible instead: every resolved field reports its source and, for the programmatic tiers, the calling object (`dladdr` on the return address for C callers; the calling Python module, passed by the Python API, for Python callers). Requests that lost to a higher tier are recorded as shadowed, and `blasius_explain` lists them with the reason.

## Rules that follow

- **Conflicting Consumer defaults.** The first writer wins. A later conflicting request returns `BLASIUS_STATUS_SHADOWED`, is recorded with reason `conflict`, and is logged at Warning, naming both callers.
- **Late Consumer defaults never Swap.** A Slot's configuration resolves once, at its first call or at an eager load, and the process-wide fields resolve with the first Slot. A Consumer default that arrives afterwards returns `BLASIUS_STATUS_ALREADY_RESOLVED`, is recorded as shadowed with reason `late`, and is logged at Warning if it differs from the Active provider. Only an Application override changes the Active provider after resolution: an Application override of the provider identity on a resolved Slot is a Swap and returns the Swap's status.
- **Provider identity merges as one unit.** For each of the `provider` and `baseline` fields, the whole Provider spec (provider word, path or library name, Symbol mangling and Fortran Symbol mangling, Binding mode, `lapacke` and `cblas` sources, OpenMP runtime family, threading variant and Fortran return convention) is taken from the highest source that states any of it. Every other field (`threads`, `on_missing`, `nancheck`, `load`, logging and the rest) merges per field.
- **Static registration objects carry no default.** Registration (ADR 0003) only makes a provider available. A Consumer that wants its registered provider makes a Consumer default from its own init code.
- **Swap is open to any caller.** It is logged at Info with the caller, and documented as something a library does only on the user's explicit request.

## Considered options

- **One programmatic tier above the environment.** It takes the final say away from the user as soon as any Consumer library configures BLASius.
- **Consumer default above the config file.** The config file is the installed environment's policy, set by its owner, so a library's preference ranks below it.
- **Last writer wins, or drop both on conflict.** Either way the outcome depends on when the first call happens. First writer wins gives the same result whether the second default arrives before or after resolution.
- **Late Consumer defaults trigger a Swap.** A library import would then change another Consumer's numerics mid-run.
- **Per-field merging of provider identity.** It could combine one source's library path with another's Symbol mangling and describe no real provider.
- **An ownership token for Swap.** It can't be enforced, since any code in the process can call the C ABI, and it gets in the way of interactive use.
