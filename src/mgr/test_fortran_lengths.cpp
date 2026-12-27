// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_fortran_lengths.cpp
 * @brief Every Fortran entry point against a provider that checks each argument and each hidden
 *        CHARACTER length it gets.
 *
 * The provider's routines are templates over the signatures of the generated list, put into the
 * Active provider's symbol table where a lookup by name would put its own. They declare the lengths,
 * as a Fortran compiler does. Each entry point is called with lengths, all of them wrong, and without,
 * and a length of 1 has to arrive either way. Whether the list itself is right is the business of
 * tools/ci/test_gen_fortran_signatures.py.
 */
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "blasius/blasius_types.h"
#include "compiler.hpp"
#include "dispatch_table.hpp"

using namespace blasius;
namespace cfg = blasius::config;

#ifndef FORTRAN_PROVIDER_1
#error "FORTRAN_PROVIDER_1 must name a fixture library"
#endif

extern "C" {
// Both widths of every entry point, as the generated list declares them. Those with a COMPLEX result
// are in src/compat/test_fortran_complex.c.
#define BL_FORTRAN_COMPLEX(ret, name, params, args)
#define BLASIUS_INT                            std::int32_t
#define BL_FORTRAN_FN(ret, name, params, args) ret blasius_##name##_ params;
#include "generated/fortran_signatures.inc"
#undef BLASIUS_INT
#undef BL_FORTRAN_FN
#define BLASIUS_INT                            std::int64_t
#define BL_FORTRAN_FN(ret, name, params, args) ret blasius_##name##_64_ params;
#include "generated/fortran_signatures.inc"
#undef BLASIUS_INT
#undef BL_FORTRAN_FN
#undef BL_FORTRAN_TEXT
#undef BL_FORTRAN_INFO
#undef BL_FORTRAN_COMPLEX
}

namespace {

/** @brief What a routine of the checking provider got. */
struct Received {
    int calls{0};
    std::string wrong; /**< what was not as expected, empty when all was */
};
Received received;

/** @brief The I-th argument every caller passes: an address for a pointer, a number for a length. */
char* argumentAddress(std::size_t i) {
    static std::array<std::array<char, 16>, 64> cells{};
    return cells.at(i).data();
}
std::uintptr_t argumentWord(std::size_t i) { return reinterpret_cast<std::uintptr_t>(argumentAddress(i)); }
template <class P>
P argument(std::size_t i) {
    if constexpr (std::is_same_v<P, std::size_t>) {
        return argumentWord(i);
    } else {
        return reinterpret_cast<P>(argumentAddress(i));
    }
}
template <class P>
std::uintptr_t word(P argument) {
    if constexpr (std::is_same_v<P, std::size_t>) {
        return argument;
    } else {
        return reinterpret_cast<std::uintptr_t>(argument);
    }
}

/** @brief The type of the I-th hidden length: the same for each. */
template <std::size_t I>
using Length = std::size_t;

/** @brief Compares one call's arguments and lengths with what has to arrive. Not a template, so that thousands of them share it. */
void receive(std::initializer_list<std::uintptr_t> arguments, std::initializer_list<std::size_t> lengths) {
    ++received.calls;
    std::size_t i = 0;
    for (const auto got : arguments) {
        if (got != argumentWord(i++)) { received.wrong += "argument " + std::to_string(i) + "; "; }
    }
    i = 0;
    for (const auto got : lengths) {
        ++i;
        if (got != 1) { received.wrong += "length " + std::to_string(i) + " is " + std::to_string(got) + "; "; }
    }
}

/**
 * @brief A parameter's type as far as a call can tell: every address but a CHARACTER's is the same
 *        one. The two thousand signatures of a width are then a few hundred.
 */
template <class P>
using Shape = std::conditional_t<std::is_same_v<P, std::size_t> || std::is_same_v<P, char*>, P, void*>;

/** @brief The provider's routine for a stub of type `Sig`, with a hidden length for each `char*`. */
template <class Sig>
struct Checking;

template <class R, class... P>
struct Checking<R(P...)> {
    static constexpr std::size_t kLengths = (std::size_t{0} + ... + std::size_t{std::is_same_v<P, char*>});

    template <class Arguments, class Lengths>
    struct Routine;
    template <std::size_t... A, std::size_t... L>
    struct Routine<std::index_sequence<A...>, std::index_sequence<L...>> {
        /** @brief As a Fortran compiler has it: the lengths last. */
        static R withLengths(P... args, Length<L>... lengths) {
            receive({word(args)...}, {lengths...});
            return R();
        }
        /** @brief With exactly the arguments of the stub, which has the lengths of a routine with text. */
        static R asDeclared(P... args) {
            receive({word(args)...}, {});
            return R();
        }
        /** @brief As oneMKL has the routines of BL_FORTRAN_INFO: an INFO ahead of the length, which it sets. */
        template <class Int>
        static R withInfo(P... args, Int* info, std::size_t length) {
            *info = 77;
            return withLengths(args..., length);
        }

        /** @brief Calls the stub as Fortran does but with lengths other than 1, or as most C callers do, without. */
        BLASIUS_NO_SANITIZE_FUNCTION static void call(void (*stub)(), bool lengths) {
            if (lengths) {
                (void)reinterpret_cast<R (*)(P..., Length<L>...)>(stub)(argument<P>(A)..., (100 + L)...);
            } else {
                (void)reinterpret_cast<R (*)(P...)>(stub)(argument<P>(A)...);
            }
        }
    };
    using All = Routine<std::index_sequence_for<P...>, std::make_index_sequence<kLengths>>;
};

/** @brief The kinds of rows of the generated list that have a rule for the lengths. */
enum class Kind : std::uint8_t { Fn, Text, Info };

/** @brief One entry point, the routine it has to reach, and its caller. */
struct Entry {
    std::string_view name;
    detail::FortranRoutine routine;
    void (*stub)();
    void* provider;
    void (*call)(void (*stub)(), bool lengths);
};

template <Kind K, class Int, class R, class... P>
Entry entryOf(std::string_view name, detail::FortranRoutine routine, R (*stub)(P...)) {
    using Routine = Checking<R(Shape<P>...)>::All;
    void* provider = nullptr;
    if constexpr (K == Kind::Text) {
        provider = reinterpret_cast<void*>(&Routine::asDeclared);
    } else if constexpr (K == Kind::Info) {
        provider = reinterpret_cast<void*>(&Routine::template withInfo<Int>);
    } else {
        provider = reinterpret_cast<void*>(&Routine::withLengths);
    }
    return {.name = name, .routine = routine, .stub = reinterpret_cast<void (*)()>(stub), .provider = provider, .call = &Routine::call};
}

#define ENTRY(kind, name)                           entryOf<Kind::kind, BLASIUS_INT>(#name, detail::FortranRoutine::name, &STUB(name)),
#define BL_FORTRAN_FN(ret, name, params, args)      ENTRY(Fn, name)
#define BL_FORTRAN_TEXT(ret, name, params, args)    ENTRY(Text, name)
#define BL_FORTRAN_INFO(ret, name, params, args)    ENTRY(Info, name)
#define BL_FORTRAN_COMPLEX(ret, name, params, args) // they call other routines: src/compat/test_fortran_complex.c

std::vector<Entry> entriesOf(cfg::IndexWidth width) {
    if (width == cfg::IndexWidth::LP64) {
        return {
#define BLASIUS_INT std::int32_t
#define STUB(name)  blasius_##name##_
#include "generated/fortran_signatures.inc"
#undef BLASIUS_INT
#undef STUB
        };
    }
    return {
#define BLASIUS_INT std::int64_t
#define STUB(name)  blasius_##name##_64_
#include "generated/fortran_signatures.inc"
#undef BLASIUS_INT
#undef STUB
    };
}

/** @brief A provider at `width` whose Fortran routines are those of `entries`. */
void useCheckingProvider(cfg::IndexWidth width, const std::vector<Entry>& entries) {
    const bool ilp64 = width == cfg::IndexWidth::ILP64;
    REQUIRE(DispatchTable::instance()
                .swap({.lib_path = FORTRAN_PROVIDER_1, .prefix = "fxn_", .suffix = ilp64 ? "64_" : "", .index_width = width})
                .has_value());
    auto* table = detail::g_active_tables.dense[detail::slotIndex(width)].load();
    REQUIRE(table != nullptr);
    for (const auto& entry : entries) {
        table->fortran_entries[static_cast<std::size_t>(entry.routine)].store(entry.provider);
    }
}

void callAll(cfg::IndexWidth width) {
    const auto entries = entriesOf(width);
    REQUIRE(entries.size() == detail::kFortranRoutineCount - 6); // less those with a COMPLEX result
    useCheckingProvider(width, entries);
    for (const auto& entry : entries) {
        for (const bool lengths : {true, false}) {
            received = {};
            entry.call(entry.stub, lengths);
            INFO(entry.name << (lengths ? ", called with lengths" : ", called without lengths"));
            CHECK(received.calls == 1);
            CAPTURE(received.wrong);
            CHECK(received.wrong.empty());
        }
    }
}

} // namespace

TEST_CASE("Every entry point passes on its arguments and a length of 1 for each CHARACTER one", "[fortran_names]") {
    SECTION("32-bit integers") { callAll(cfg::IndexWidth::LP64); }
    SECTION("64-bit integers") { callAll(cfg::IndexWidth::ILP64); }
}

TEST_CASE("The checking provider notices a wrong length and a wrong argument", "[fortran_names]") {
    using Lsame = Checking<std::int32_t(char*, char*)>::All;
    char* const a = argument<char*>(0);
    char* const b = argument<char*>(1);
    received = {};
    (void)Lsame::withLengths(a, b, 1, 1);
    REQUIRE(received.wrong.empty());
    (void)Lsame::withLengths(a, b, 1, 2);
    REQUIRE(received.wrong == "length 2 is 2; ");
    received = {};
    (void)Lsame::withLengths(a, a, 0, 1);
    REQUIRE(received.wrong == "argument 2; length 1 is 0; ");
}
