---
status: accepted
---

# Swap is prepare-then-publish over retained immutable symbol tables

A **Swap** fully prepares the incoming provider without touching the Active provider: it opens the provider (with the isolation steps of ADR 0001), checks that it responds, detects its thread control, and applies the requested thread count. Only then is it published, in a single step. If any step fails, the old provider stays Active and the Swap returns an error status. Calls that start before the publish run on the old provider; calls that start after it run on the new one. A first call that triggers the lazy Default search follows the same prepare-then-publish path.

**Mechanism.** Each provider-and-width pair gets an **immutable symbol table**: one entry per dense routine (2625, CBLAS then LAPACKE), about 21 KB of pointers, each filled lazily from null to its resolved pointer exactly once. Each index width holds one atomic pointer to its active table. A stub costs one acquire load of that pointer, one indexed load and one indirect call, after the thread-count hook (one acquire load of a generation counter and a compare with the calling thread's copy). Tables are kept for the process lifetime, so swapping back to a provider used earlier costs nothing; memory grows with the number of distinct providers used.

- **Widths swap independently.** A Swap targets one index width and never disturbs the other. "Swap both" (an `_ALL` Slot) is two independent Swaps, LP64 then ILP64, and they aren't guaranteed to happen together: a failure in the second keeps what the first published. The sparse Surface has its own Slots and Swaps independently of dense.
- **Thread settings.** The process-wide requested thread count is applied to the incoming provider before it is published, including on a swap back to a retained provider. The outgoing provider is left alone, because it may be the same library file, and so the same handle, that another component loaded for itself.
- **Sparse matrices.** An existing sparse matrix stays on the provider it was created with until it is destroyed, because a vendor's matrix handle can't move between providers. A new matrix uses whichever provider is Active when it is created. `blasius_sparse_matrix_provider_name` reports which provider a matrix is bound to. An operation that provider lacks is served by the Baseline provider without moving the matrix (ADR 0015).
- **Observability.** The C and Python APIs report, per Slot: the Active provider's name, library path, Symbol mangling, Binding mode and thread-control kind, plus a Swap counter. There are no callbacks or hooks on Swap.
- **Concurrency.** Concurrent Swaps on the same width are serialised, and the last publish wins. No API waits for in-flight calls to finish draining.
- **Who may Swap.** Swap is open to any caller, logged at Info with the caller, and documented as something a library does only on the user's explicit request (ADR 0004).

## Composite entries

A routine served through an Adapter has a composite entry in the table (ADR 0005, ADR 0012). It reads the width's active table pointer once and runs the whole call on that provider, workspace query and compute alike. For such a call, "start" means entry into the composite, so a call racing a publish may run entirely on the new provider, never partly on each.

## Link-time Bypass

A Swap **publishes** and returns a distinct non-error status, `BLASIUS_STATUS_SWAPPED_WITH_BYPASS`, when a read-only scan finds Consumers bound to a provider directly. `blasius_get_bypasses` lists them. The scan runs at Swap prepare and at first-use Default search, never per call, and is skipped when no object has been loaded or unloaded since the last scan. Detection is best-effort and covers dynamic Bypass only: a Consumer loaded after a Swap is seen at the next one, and a static Bypass leaves no relocation, so only `blasius_check_names` can flag it, at link time (ADR 0002, ADR 0003). A preload served by the `preload` source is an ordinary Active provider, so the status doesn't apply to it.

The scan is cheap: in CPython with NumPy and SciPy loaded (84 objects) it took 14 to 16 µs to find no Consumer, 59 to 91 µs with two Consumers present, and 0.55 to 0.65 ms to walk all 63,351 relocations of every object; the first pass adds about 0.6 ms to build its name table.

## Considered options

- **Tear the Slot down first, then load.** A failed open leaves the Slot empty, and the next call silently runs the Default search.
- **A global generation counter with a per-stub `fn`/`generation` pair.** The pair can tear: interleaved stores can leave a stub calling the old provider indefinitely, tagged as current. The global counter also invalidates the other width's caches on every Swap.
- **A per-stub cache, or an RCU-style scheme.** Each needs per-stub state written on every Swap, which is what tears above, or a reclamation scheme for retired state. The immutable tables are never freed, so a stub needs only one atomic pointer per width and no reclamation.
- **Callbacks or hooks on Swap.** They would run arbitrary Consumer code inside a Swap, possibly re-entering BLASius mid-prepare. Introspection and the Swap counter give the same information.
- **Waiting for in-flight calls to drain.** Calls already in flight finish on the old provider, whose table and library stay alive, so there is nothing to wait for, and waiting would block a Swap behind a long-running call.
- **An "overridden at link time" error from Swap** when a strong provider definition replaced the stubs. Refusing the Swap would also leave every Consumer that does go through BLASius on the old provider; publishing with a distinct status serves them and still reports the Bypass.
- **Rewriting a Bypassing Consumer's relocation slots.** See ADR 0002: it misses later-loaded Consumers and writes memory BLASius does not own.

## Consequences

- Replacing a provider while other threads are mid-call is supported.
- The fallback pointer for a Gap lives in the Active provider's table (ADR 0008), so swapping back keeps it.
- Every provider used in the process stays mapped, with its table and its thread pool.

Evidence: [Exported names: plain or prefixed](../findings/exported-names.md) (the read-only scan and its cost), [Consumer capture by a provider's global symbols (Linux)](../findings/consumer-capture.md).
