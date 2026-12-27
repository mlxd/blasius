// SPDX-License-Identifier: Apache-2.0
/**
 * @file sparse_slots.cpp
 * @brief The sparse Slots' implementation: the prepare steps, the Swap and the
 *        retained ProviderEntry list.
 *
 * @see sparse_slots.hpp for the Slot model (ADR 0009).
 */
#include "sparse_slots.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <system_error>

#include "discovery.hpp"
#include "dispatch_table.hpp"
#include "logging.hpp"

namespace blasius::sparse {

namespace {

/** @brief "lp64" or "ilp64", as configuration keys spell it. */
const char* widthName(config::IndexWidth width) { return width == config::IndexWidth::ILP64 ? "ilp64" : "lp64"; }

/**
 * @brief The library `mkl` opens when the configuration names the word alone; a path or `lib=` in
 *        sparse.provider names another one.
 *
 * Found as the dense word `mkl` is (`MKLROOT`, the one that pip installed, the install directories,
 * then the loader's names), so both Surfaces open one library. One MKL serves both widths. Empty on a platform where the word is
 * not offered.
 */
std::string mklDefaultLibrary(config::IndexWidth /*width*/) {
    const auto platform = config::hostPlatform();
    if (!platform) { return {}; }
    const auto result = providers::discover(presets::Provider::Mkl, *platform, config::IndexWidth::LP64, blasius::threading::unset);
    if (!result.offered) { return {}; }
    for (const auto& d : result.found) {
        // A file was seen on disk; a loader name is only a guess until it opens.
        std::string error;
        if (d.kind != presets::LocationKind::Loader || providers::acquireLibrary(d.path, &error) != nullptr) { return d.path; }
    }
    return "libmkl_rt.so";
}

/**
 * @brief The library `aocl` opens when the configuration names the word alone.
 *
 * AOCL installs its libraries side by side, in a directory for each width, so this looks beside what
 * the dense word `aocl` finds (`AOCL_ROOT`, then the install directories). An AOCL-Sparse installed
 * on its own is left to the loader. Empty on a platform where the word is not offered.
 */
std::string aoclDefaultLibrary(config::IndexWidth width) {
    constexpr std::string_view kLibrary = "libaoclsparse.so";
    const auto platform = config::hostPlatform();
    if (!platform) { return {}; }
    const auto result = providers::discover(presets::Provider::Aocl, *platform, width, blasius::threading::unset);
    if (!result.offered) { return {}; }
    for (const auto& d : result.found) {
        const auto beside = std::filesystem::path{d.path}.replace_filename(kLibrary);
        std::error_code ec;
        if (d.kind != presets::LocationKind::Loader && std::filesystem::exists(beside, ec)) { return beside.string(); }
    }
    return std::string{kLibrary};
}

/** @brief The configuration resolver's name for @p w. */
config::width resolverWidth(config::IndexWidth w) { return w == config::IndexWidth::ILP64 ? config::width::ilp64 : config::width::lp64; }

/** @brief Where a setting came from (source, origin and caller), for log messages. */
std::string describeSource(const config::provenance& p) {
    std::string s = config::to_string(p.src);
    if (!p.origin.empty()) { s += " " + p.origin; }
    if (!p.caller.empty()) { s += " (" + p.caller.describe() + ")"; }
    return s;
}

/** @brief " (requested by <caller>)" for a Swap's log message, or empty when the caller is unknown. */
std::string requestedBy(const config::caller_info& who) { return who.empty() ? std::string{} : " (requested by " + who.describe() + ")"; }

/** @brief The `mkl` factory: an MklAdapter for @p width over @p lib, or null when there is no library or it lacks the entry points. */
std::unique_ptr<Adapter> createMkl(providers::SharedLibrary* lib, config::IndexWidth width) {
    return lib != nullptr ? makeMklAdapter(*lib, width) : nullptr;
}

/** @brief The `aocl` factory, as createMkl(). */
std::unique_ptr<Adapter> createAocl(providers::SharedLibrary* lib, config::IndexWidth width) {
    return lib != nullptr ? makeAoclAdapter(*lib, width) : nullptr;
}

// ---------------------------------------------------------------- prepare steps

/**
 * @brief Prepare step `open`: acquire the provider's library from the shared library registry.
 *
 * A provider with no library path (the reference provider) skips it. Sharing
 * the registry's instance means dense and sparse on one library use one handle.
 * @return Nothing, or Status::LibraryNotFound (logged at Info).
 */
expected<void, Status> stepOpen(detail::PrepareContext& ctx) {
    auto& e = ctx.incoming;
    if (e.library_path.empty()) { return {}; }
    std::string error;
    e.library = providers::acquireLibrary(e.library_path, &error);
    if (e.library == nullptr) {
        log(LogLevel::Info,
            {
                .event = BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE,
                .slot = sparseSlot(ctx.width == config::IndexWidth::ILP64),
                .provider = e.library_path,
            },
            "could not open sparse provider '", e.library_path, "': ", error);
        return unexpected{Status::LibraryNotFound};
    }
    return {};
}

/**
 * @brief Prepare step `check_responds`: build the provider's Adapter, which fails when its entry points are missing.
 * @return Nothing, or Status::SymbolNotFound (logged at Info).
 */
expected<void, Status> stepCheckResponds(detail::PrepareContext& ctx) {
    // A library that opens is not necessarily one the Adapter can drive: the
    // factory returns null when its entry points are missing.
    auto& e = ctx.incoming;
    e.owned = ctx.factory.create(e.library.get(), ctx.width);
    if (e.owned == nullptr) {
        log(LogLevel::Info,
            {
                .event = BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE,
                .slot = sparseSlot(ctx.width == config::IndexWidth::ILP64),
                .provider = e.library_path.empty() ? std::string_view{e.name} : std::string_view{e.library_path},
            },
            "sparse provider '", e.name, "' opened '", e.library_path, "' but its Adapter does not respond");
        return unexpected{Status::SymbolNotFound};
    }
    e.adapter = e.owned.get();
    e.backend = e.adapter->backend();
    return {};
}

} // namespace

SparseSlots::SparseSlots() : SparseSlots(nullptr, {}) {}

SparseSlots::SparseSlots(config::resolver_options options) : SparseSlots(nullptr, std::move(options)) {}

SparseSlots::SparseSlots(config::resolver& resolver) : SparseSlots(&resolver, {}) {}

SparseSlots::SparseSlots(config::resolver* shared, config::resolver_options options) :
    own_resolver_(shared == nullptr ? std::make_unique<config::resolver>(std::move(options)) : nullptr),
    resolver_(shared != nullptr ? *shared : *own_resolver_),
    steps_{
        {.name = "open",           .run = &stepOpen         },
        {.name = "check_responds", .run = &stepCheckResponds},
} {
    for (const auto width : {config::IndexWidth::LP64, config::IndexWidth::ILP64}) {
        auto entry = std::make_unique<ProviderEntry>();
        entry->name = std::string{kReferenceName};
        entry->width = width;
        entry->adapter = &referenceProvider();
        entry->backend = entry->adapter->backend();
        reference_[slotIndex(width)] = entry.get();
        slot(width).retained.push_back(std::move(entry));
    }
    factories_.emplace("mkl", AdapterFactory{.default_library = &mklDefaultLibrary, .create = &createMkl});
    factory_order_.emplace_back("mkl");
    factories_.emplace("aocl", AdapterFactory{.default_library = &aoclDefaultLibrary, .create = &createAocl});
    factory_order_.emplace_back("aocl");
}

SparseSlots::~SparseSlots() {
    for (auto& s : slots_) {
        s.active.store(nullptr, std::memory_order_release);
    }
}

SparseSlots& SparseSlots::instance() {
    // Leaked on purpose: matrices may be used or destroyed from static
    // destructors, and the entries they point at must outlive all of them.
    static auto* table = [] {
        auto* t = new SparseSlots(&config::process_resolver(), {});
        t->setFirstUseHook(&blasius::detail::processFirstUse, nullptr);
        return t;
    }();
    return *table;
}

void SparseSlots::setFirstUseHook(void (*hook)(void*), void* context) {
    std::scoped_lock lk(first_use_mtx_);
    first_use_hook_ = hook;
    first_use_context_ = context;
}

void SparseSlots::ensureFirstUse() {
    if (first_use_done_.load(std::memory_order_acquire)) { return; }
    void (*hook)(void*) = nullptr;
    void* context = nullptr;
    {
        std::scoped_lock lk(first_use_mtx_);
        if (first_use_done_.load(std::memory_order_acquire)) { return; }
        // The process-wide fields freeze here; the hook may already need this one (the eager load).
        on_missing_.store(resolver_.resolve_process().sparse_choice(), std::memory_order_relaxed);
        hook = first_use_hook_;
        context = first_use_context_;
        first_use_done_.store(true, std::memory_order_release);
    }
    if (hook != nullptr) { hook(context); }
}

void SparseSlots::refreshOnMissing() {
    // Read and stored under one lock, so of two overrides at once the last store has seen both.
    std::scoped_lock lk(first_use_mtx_);
    on_missing_.store(resolver_.process_view().sparse_choice(), std::memory_order_relaxed);
}

std::string SparseSlots::onMissingText() const {
    const bool own = resolver_.process_view().sparse_on_missing.value.has_value();
    return std::string{own ? "sparse.on_missing=" : "on_missing="} + config::to_string(onMissing());
}

std::string SparseSlots::baselineName(config::IndexWidth width) const {
    return resolver_.view(config::surface::sparse, resolverWidth(width)).baseline.stated.to_string();
}

std::string SparseSlots::whyNoProvider(config::IndexWidth width) const {
    const auto& s = slot(width);
    std::scoped_lock lk(s.mtx);
    return s.unavailable;
}

expected<void, Status> SparseSlots::registerAdapter(std::string_view name, const AdapterFactory& factory) {
    if (name.empty() || name == kReferenceName || factory.create == nullptr) { return unexpected{Status::InvalidConfig}; }
    std::scoped_lock lk(factories_mtx_);
    if (!factories_.emplace(std::string{name}, factory).second) { return unexpected{Status::InvalidConfig}; }
    factory_order_.emplace_back(name);
    return {};
}

void SparseSlots::applyNumThreads(int count) {
    for (auto& s : slots_) {
        const auto* entry = s.active.load(std::memory_order_acquire);
        if (entry != nullptr) { entry->adapter->setNumThreads(count); }
    }
}

// NOLINTNEXTLINE(readability-convert-member-functions-to-static): runs under the SparseSlots lock, as its name says
void SparseSlots::publishLocked(Slot& s, const ProviderEntry& entry) {
    // The requested count reaches the incoming provider as it does a dense one.
    if (const auto count = DispatchTable::instance().requestedThreads()) { entry.adapter->setNumThreads(*count); }
    s.active.store(&entry, std::memory_order_release);
    s.unavailable.clear();
    s.swaps.fetch_add(1, std::memory_order_relaxed);
}

expected<SparseSlots::Prepared, Status> SparseSlots::prepareLocked(config::IndexWidth width, std::string_view name,
                                                                   std::string_view library_path) {
    auto& s = slot(width);
    if (name == kReferenceName) { return Prepared{.entry = &reference(width), .reused = true}; }

    AdapterFactory factory;
    {
        std::scoped_lock lk(factories_mtx_);
        const auto it = factories_.find(std::string{name});
        if (it == factories_.end()) { return unexpected{Status::InvalidConfig}; }
        factory = it->second;
    }
    std::string path{library_path};
    if (path.empty() && factory.default_library != nullptr) {
        path = factory.default_library(width);
        if (path.empty()) {
            log(LogLevel::Info,
                {.event = BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE, .slot = sparseSlot(width == config::IndexWidth::ILP64), .provider = name},
                "sparse provider '", name, "' is not offered on this platform");
            return unexpected{Status::LibraryNotFound};
        }
    }

    // A provider prepared here before is used as it is.
    const auto it = std::ranges::find_if(s.retained, [&](const auto& e) { return e->name == name && e->library_path == path; });
    if (it != s.retained.end()) { return Prepared{.entry = it->get(), .reused = true}; }

    auto fresh = std::make_unique<ProviderEntry>();
    fresh->name = std::string{name};
    fresh->library_path = path;
    fresh->width = width;
    detail::PrepareContext ctx{.width = width, .factory = factory, .incoming = *fresh};
    for (const auto& step : steps_) {
        const auto stepped = step.run(ctx);
        if (!stepped) {
            log(LogLevel::Info, {.event = BLASIUS_LOG_EVENT_SWAP, .slot = sparseSlot(width == config::IndexWidth::ILP64), .provider = name},
                "prepare of sparse ", widthName(width), " provider '", name, "' failed at step '", step.name, "' (",
                to_string(stepped.error()), ")");
            return unexpected{stepped.error()}; // the fresh entry is dropped here, never having been visible
        }
    }
    const ProviderEntry* const entry = fresh.get();
    s.retained.push_back(std::move(fresh));
    return Prepared{.entry = entry, .reused = false};
}

expected<void, Status> SparseSlots::swapLocked(config::IndexWidth width, std::string_view name, std::string_view library_path,
                                               const config::caller_info& who) {
    auto& s = slot(width);
    const auto* before = s.active.load(std::memory_order_acquire);
    const std::string from = before != nullptr ? "'" + before->name + "'" : std::string{"no provider"};

    const auto prepared = prepareLocked(width, name, library_path);
    if (!prepared) {
        log(LogLevel::Info, {.event = BLASIUS_LOG_EVENT_SWAP, .slot = sparseSlot(width == config::IndexWidth::ILP64), .provider = name},
            "swap sparse ", widthName(width), " to '", name, "' failed (", to_string(prepared.error()), "); keeping ",
            before != nullptr ? "'" + before->name + "'" : std::string{"no provider"});
        return unexpected{prepared.error()};
    }
    const bool reused = prepared->reused;
    publishLocked(s, *prepared->entry);
    log(LogLevel::Info, {.event = BLASIUS_LOG_EVENT_SWAP, .slot = sparseSlot(width == config::IndexWidth::ILP64), .provider = name},
        "swapped sparse ", widthName(width), " from ", from, reused && name != kReferenceName ? " back to '" : " to '", name, "'",
        requestedBy(who));
    return {};
}

expected<void, Status> SparseSlots::swap(config::IndexWidth width, std::string_view name, std::string_view library_path,
                                         const config::caller_info& who) {
    ensureFirstUse();
    expected<void, Status> swapped;
    {
        std::scoped_lock lk(slot(width).mtx);
        swapped = swapLocked(width, name, library_path, who);
    }
    if (!swapped) { return swapped; }
    // Recorded as the Application override it is, and the Slot resolves.
    config::owned_spec spec;
    if (library_path.empty()) {
        spec.name = std::string{name};
    } else if (library_path.find('/') != std::string_view::npos) {
        spec.path = std::string{library_path};
    } else {
        spec.lib = std::string{library_path};
    }
    const auto w = resolverWidth(width);
    (void)resolver_.provider(config::tier::application, config::make_slot(config::surface::sparse, w), spec.view(), who);
    (void)resolver_.resolve(config::surface::sparse, w);
    return swapped;
}

expected<const ProviderEntry*, Status> SparseSlots::resolveChoiceLocked(config::IndexWidth width, const config::provider_choice& choice) {
    const auto& st = choice.stated;
    if (choice.is_auto || !st.has_identity()) { return unexpected{Status::InvalidConfig}; }
    if (st.name) {
        const auto prepared = prepareLocked(width, *st.name, {});
        if (!prepared) { return unexpected{prepared.error()}; }
        return prepared->entry;
    }
    // A library without a word: the first registered Adapter that responds to it.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): has_identity() and no name, so path or lib is set
    const std::string lib = st.path ? *st.path : *st.lib;
    std::vector<std::string> names;
    {
        std::scoped_lock lk(factories_mtx_);
        names = factory_order_;
    }
    Status last = Status::InvalidConfig;
    for (const auto& n : names) {
        const auto prepared = prepareLocked(width, n, lib);
        if (prepared) { return prepared->entry; }
        last = prepared.error();
    }
    return unexpected{last};
}

expected<void, Status> SparseSlots::swapToLocked(config::IndexWidth width, const config::provider_choice& choice,
                                                 const config::caller_info& who) {
    const auto& st = choice.stated;
    if (choice.is_auto) {
        // Sparse takes no part in auto (ADR 0007): its best available is the
        // built-in reference code, as at first use.
        log(LogLevel::Info,
            {.event = BLASIUS_LOG_EVENT_AUTO_SEARCH, .slot = sparseSlot(width == config::IndexWidth::ILP64), .provider = "auto"}, "sparse.",
            widthName(width), ".provider = auto: sparse takes no part in auto; using the reference provider");
        return swapLocked(width, kReferenceName, {}, who);
    }
    if (!st.has_identity()) { return unexpected{Status::InvalidConfig}; }
    if (st.name) { return swapLocked(width, *st.name, {}, who); }
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): has_identity() and no name, so path or lib is set
    const std::string lib = st.path ? *st.path : *st.lib;
    std::vector<std::string> names;
    {
        std::scoped_lock lk(factories_mtx_);
        names = factory_order_;
    }
    expected<void, Status> last = unexpected{Status::InvalidConfig};
    for (const auto& n : names) {
        last = swapLocked(width, n, lib, who);
        if (last) { return last; }
    }
    return last;
}

expected<void, Status> SparseSlots::swapTo(config::IndexWidth width, const config::provider_choice& choice,
                                           const config::caller_info& who) {
    ensureFirstUse();
    std::scoped_lock lk(slot(width).mtx);
    return swapToLocked(width, choice, who);
}

void SparseSlots::defaultSelectionLocked(config::IndexWidth width) {
    // First use of the Slot: its configuration freezes here.
    const auto sc = resolver_.resolve(config::surface::sparse, resolverWidth(width));
    const auto& p = sc.provider;
    const auto key = std::string{"sparse."} + widthName(width) + ".provider";
    if (p.is_auto) {
        log(LogLevel::Info,
            {.event = BLASIUS_LOG_EVENT_AUTO_SEARCH, .slot = sparseSlot(width == config::IndexWidth::ILP64), .provider = "auto"}, key,
            " = auto (", describeSource(p.prov), "): sparse takes no part in auto; using the reference provider");
    } else if (!p.from_default_search) {
        const auto swapped = swapToLocked(width, p, {});
        if (swapped) { return; }
        const auto text = p.stated.to_string();
        const auto why =
            key + " = '" + text + "' (" + describeSource(p.prov) + ") is unknown or unavailable (" + to_string(swapped.error()) + ")";
        if (const auto choice = onMissing(); choice != config::sparse_on_missing::baseline) {
            auto& s = slot(width);
            if (s.unavailable == why) { return; } // logged already
            s.unavailable = why;
            log(choice == config::sparse_on_missing::abort ? LogLevel::Error : LogLevel::Warning,
                {
                    .event = BLASIUS_LOG_EVENT_NO_PROVIDER,
                    .slot = sparseSlot(width == config::IndexWidth::ILP64),
                    .provider = text,
                },
                why, " and ", onMissingText(), ": this Slot has no provider (logged once)");
            return;
        }
        log(LogLevel::Warning,
            {
                .event = BLASIUS_LOG_EVENT_PROVIDER_SUBSTITUTED,
                .slot = sparseSlot(width == config::IndexWidth::ILP64),
                .provider = text,
                .baseline = kReferenceName,
            },
            why, "; using the reference provider");
    }
    publishLocked(slot(width), reference(width));
}

const ProviderEntry& SparseSlots::baseline(config::IndexWidth width) {
    ensureFirstUse();
    auto& s = slot(width);
    if (const auto* e = s.baseline.load(std::memory_order_acquire); e != nullptr) { return *e; }

    std::scoped_lock lk(s.mtx);
    if (const auto* e = s.baseline.load(std::memory_order_acquire); e != nullptr) { return *e; }

    // The Slot's resolved `baseline=`, frozen at the first matrix that needs
    // it. Nothing stated (the Default search): the reference provider.
    const auto sc = resolver_.resolve(config::surface::sparse, resolverWidth(width));
    const auto& b = sc.baseline;
    const ProviderEntry* chosen = &reference(width);
    if (!b.from_default_search) {
        const auto key = std::string{"sparse."} + widthName(width) + ".baseline";
        const auto resolved =
            b.is_auto ? expected<const ProviderEntry*, Status>{unexpected{Status::InvalidConfig}} : resolveChoiceLocked(width, b);
        if (resolved) {
            const ProviderEntry* const entry = *resolved;
            chosen = entry;
            log(LogLevel::Info,
                {
                    .event = BLASIUS_LOG_EVENT_PROVIDER_OPENED,
                    .slot = sparseSlot(width == config::IndexWidth::ILP64),
                    .baseline = entry->name,
                },
                key, " = '", b.stated.to_string(), "' (", describeSource(b.prov), "): serving declined matrices");
        } else {
            const auto text = b.stated.to_string();
            log(LogLevel::Warning,
                {.event = BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE, .slot = sparseSlot(width == config::IndexWidth::ILP64), .baseline = text},
                key, " = '", text, "' (", describeSource(b.prov), ") is unknown or unavailable (", to_string(resolved.error()),
                "); using the reference provider");
        }
    }
    s.baseline.store(chosen, std::memory_order_release);
    return *chosen;
}

const ProviderEntry* SparseSlots::active(config::IndexWidth width) {
    ensureFirstUse();
    auto& s = slot(width);
    if (const auto* e = s.active.load(std::memory_order_acquire); e != nullptr) { return e; }

    std::scoped_lock lk(s.mtx);
    // Another thread may have published while this one waited.
    if (const auto* e = s.active.load(std::memory_order_acquire); e != nullptr) { return e; }
    defaultSelectionLocked(width);
    return s.active.load(std::memory_order_acquire);
}

SparseSlotInfo SparseSlots::slotInfo(config::IndexWidth width) const {
    const auto& s = slot(width);
    std::scoped_lock lk(s.mtx);
    SparseSlotInfo info{};
    info.swap_count = s.swaps.load(std::memory_order_relaxed);
    const auto* e = s.active.load(std::memory_order_acquire);
    if (e == nullptr) { return info; }
    info.active = true;
    info.provider_name = e->name;
    info.library_path = e->library_path;
    info.backend = e->backend;
    return info;
}

std::vector<std::string_view> SparseSlots::prepareSteps() const {
    std::scoped_lock lk(slots_[0].mtx);
    std::vector<std::string_view> names;
    names.reserve(steps_.size());
    for (const auto& step : steps_) {
        names.push_back(step.name);
    }
    return names;
}

expected<void, Status> SparseSlots::insertPrepareStep(std::string_view after, const detail::PrepareStep& step) {
    if (step.run == nullptr) { return unexpected{Status::InvalidConfig}; }
    std::scoped_lock lk(slots_[0].mtx, slots_[1].mtx);
    const auto it = std::ranges::find(steps_, after, &detail::PrepareStep::name);
    if (it == steps_.end()) { return unexpected{Status::InvalidConfig}; }
    steps_.insert(it + 1, step);
    return {};
}

void SparseSlots::reset() {
    std::scoped_lock lk(slots_[0].mtx, slots_[1].mtx);
    for (auto& s : slots_) {
        s.active.store(nullptr, std::memory_order_release);
        s.baseline.store(nullptr, std::memory_order_release);
        s.unavailable.clear();
    }
}

} // namespace blasius::sparse
