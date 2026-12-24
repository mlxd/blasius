// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_support.hpp
 * @brief Helpers for the rebinding tests: the global intruder, segment and /proc/self/maps queries,
 *        and a fork-based diff of an action's writes to the owned objects' writable memory.
 */
#ifndef BLASIUS_ISOLATION_TESTS_TEST_SUPPORT_HPP
#define BLASIUS_ISOLATION_TESTS_TEST_SUPPORT_HPP

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <functional>
#include <link.h>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace blasius::isolation::test {

/** @brief A half-open address range [lo, hi). */
struct Range {
    std::uintptr_t lo = 0, hi = 0;
};
using Word = std::pair<std::uintptr_t, std::uintptr_t>; /**< address, value */

#ifdef FAKE_INTRUDER
/** @brief The global intruder, loaded RTLD_GLOBAL once per process. */
inline void* load_intruder() {
    static void* const handle = dlopen(FAKE_INTRUDER, RTLD_NOW | RTLD_GLOBAL);
    REQUIRE(handle != nullptr);
    return handle;
}
#endif

/** @brief An object's RELRO pages and writable segments, as its program headers give them. */
struct Segments {
    Range relro;                 /**< the pages the loader made read-only */
    std::vector<Range> writable; /**< PF_W PT_LOAD segments */
};

/** @brief The Segments of loaded object @p m, read through dl_iterate_phdr. */
inline Segments segments_of(const link_map* m) {
    struct Query {
        const link_map* m{nullptr};
        Segments out;
    } q{.m = m, .out = {}};
    dl_iterate_phdr(
        [](dl_phdr_info* info, std::size_t, void* data) -> int {
            auto* q = static_cast<Query*>(data);
            if (info->dlpi_addr != q->m->l_addr || std::strcmp(info->dlpi_name, q->m->l_name) != 0) { return 0; }
            const auto page = static_cast<std::uintptr_t>(sysconf(_SC_PAGESIZE));
            for (int k = 0; std::cmp_less(k, info->dlpi_phnum); ++k) {
                const ElfW(Phdr) & ph = info->dlpi_phdr[k];
                const std::uintptr_t lo = info->dlpi_addr + ph.p_vaddr;
                const std::uintptr_t hi = lo + ph.p_memsz;
                if (ph.p_type == PT_LOAD && (ph.p_flags & PF_W)) { q->out.writable.push_back({.lo = lo, .hi = hi}); }
                if (ph.p_type == PT_GNU_RELRO) { q->out.relro = {.lo = lo & ~(page - 1), .hi = hi & ~(page - 1)}; }
            }
            return 1;
        },
        &q);
    return q.out;
}

/** @brief The RELRO pages of @p m. */
inline Range relro_of(const link_map* m) { return segments_of(m).relro; }

/** @brief Permissions ("r--p", ...) of the mapping holding @p addr, from /proc/self/maps. */
inline std::string maps_perms(std::uintptr_t addr) {
    std::ifstream maps("/proc/self/maps");
    std::string line;
    while (std::getline(maps, line)) {
        std::uintptr_t lo = 0;
        std::uintptr_t hi = 0;
        char perms[8] = {};
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg,bugprone-unchecked-string-to-number-conversion): one /proc/self/maps line, a fixed format
        if (std::sscanf(line.c_str(), "%lx-%lx %7s", &lo, &hi, perms) == 3 && addr >= lo && addr < hi) { return perms; }
    }
    return {};
}

/** @brief The words of the owned objects' writable segments, saved before an action. */
struct Saved {
    std::vector<Range> ranges;
    std::vector<std::vector<std::uintptr_t>> words;
};
/** @brief The process's one Saved snapshot. */
inline Saved& saved() {
    static Saved s;
    return s;
}

/** @brief Read the word at @p a; raw word reads over whole segments touch sanitizer redzones by design. */
__attribute__((no_sanitize("address", "thread"))) inline std::uintptr_t peek(std::uintptr_t a) {
    return *reinterpret_cast<const volatile std::uintptr_t*>(a); // NOLINT(performance-no-int-to-ptr): a raw word read at a segment address
}

/** @brief Snapshot every aligned word of @p owned's writable segments into saved(). */
inline void save_words(const std::vector<link_map*>& owned) {
    Saved& s = saved();
    s = {};
    for (const link_map* m : owned) {
        for (const Range& r : segments_of(m).writable) {
            const Range w{.lo = (r.lo + 7) & ~std::uintptr_t{7}, .hi = r.hi & ~std::uintptr_t{7}};
            std::vector<std::uintptr_t> v;
            for (std::uintptr_t a = w.lo; a < w.hi; a += 8) {
                v.push_back(peek(a));
            }
            s.ranges.push_back(w);
            s.words.push_back(std::move(v));
        }
    }
}

/** @brief Words changed since save_words(), sorted by address. */
inline std::vector<Word> diff_now() {
    const Saved& s = saved();
    std::vector<Word> out;
    for (std::size_t i = 0; i < s.ranges.size(); ++i) {
        for (std::size_t k = 0; k < s.words[i].size(); ++k) {
            const std::uintptr_t a = s.ranges[i].lo + (8 * k);
            const std::uintptr_t v = peek(a);
            if (v != s.words[i][k]) { out.emplace_back(a, v); }
        }
    }
    std::ranges::sort(out);
    return out;
}

/** @brief What diff_in_child() saw: whether the action succeeded, and the words it changed. */
struct ChildDiff {
    bool ok = false;
    std::vector<Word> words;
};

/**
 * @brief Runs @p action in a forked copy of this process and returns what it changed in the owned
 *        objects' writable memory.
 *
 * The parent stays untouched.
 */
inline ChildDiff diff_in_child(const std::vector<link_map*>& owned, const std::function<bool()>& action) {
    int fds[2];
    REQUIRE(pipe(fds) == 0);
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        close(fds[0]);
        save_words(owned);
        const bool ok = action();
        const std::vector<Word> d = diff_now();
        std::string buf;
        buf.push_back(ok ? 1 : 0);
        for (const Word& w : d) {
            buf.append(reinterpret_cast<const char*>(&w), sizeof w);
        }
        std::size_t off = 0;
        while (off < buf.size()) {
            const ssize_t n = write(fds[1], buf.data() + off, buf.size() - off);
            if (n <= 0) { _exit(2); }
            off += static_cast<std::size_t>(n);
        }
        _exit(0);
    }
    close(fds[1]);
    std::string buf;
    char chunk[4096];
    for (ssize_t n; (n = read(fds[0], chunk, sizeof chunk)) > 0;) {
        buf.append(chunk, static_cast<std::size_t>(n));
    }
    close(fds[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    ChildDiff out;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || buf.empty()) { return out; }
    out.ok = buf[0] == 1;
    for (std::size_t off = 1; off + sizeof(Word) <= buf.size(); off += sizeof(Word)) {
        std::uintptr_t addr = 0;
        std::uintptr_t value = 0;
        std::memcpy(&addr, buf.data() + off, sizeof addr);
        std::memcpy(&value, buf.data() + off + sizeof addr, sizeof value);
        out.words.emplace_back(addr, value);
    }
    return out;
}

} // namespace blasius::isolation::test

#endif // BLASIUS_ISOLATION_TESTS_TEST_SUPPORT_HPP
