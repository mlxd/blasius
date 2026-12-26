// SPDX-License-Identifier: Apache-2.0
/**
 * @file gen_c_headers.cpp
 * @brief The reflection path of the C header generator: prints BLASius's public C
 *        headers from the C++ declarations in include/blasius/abi/.
 *
 * The C++ is the single definition of BLASius's own C API. This program
 * includes it and reads it with C++26 static reflection (`std::meta`): the enums and their
 * values, the structs and their fields, the aliases, constants and `extern "C"` functions with
 * their parameter types. Everything that needs the source text, the doc comments, the `@file`
 * block and the includes, it reads from the abi header at run time, finding each declaration
 * with std::meta::source_location_of.
 *
 * tools/gen_c_headers.py is the libclang path of the same generator, for compilers without
 * reflection, and its docstring states the mapping both implement. The two must print
 * byte-identical text: the `codegen.c_headers_paths_agree` test runs both. Built only when the
 * compiler supports reflection (cmake/CHeaders.cmake); run through tools/gen_c_headers.py,
 * which formats and writes the headers.
 *
 *   blasius_gen_c_headers <repo root> <output directory>
 */
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <meta>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

/*
 * An abi header spells a 64-bit index ::blasius_int64 (blasius_int.h), which the C header must
 * print by that name so a C Consumer's `BLASIUS_INT64` still respells it.
 * Reflection reads types canonical and drops the alias, so the generator compiles the abi headers
 * with the index as `long long`, a type no abi header spells otherwise, and prints `long long` as
 * `blasius_int64`. tools/gen_c_headers.py does the same, and rejects a `long long` spelled out.
 */
#define BLASIUS_INT64 long long

#include "blasius/abi/config.hpp"
#include "blasius/abi/gpu.hpp"
#include "blasius/abi/lapack_info.hpp"
#include "blasius/abi/provider_spec.hpp"
#include "blasius/abi/runtime.hpp"
#include "blasius/abi/sparse.hpp"
#include "blasius/abi/status.hpp"
#include "blasius/abi/types.hpp"
#include "blasius/abi/width.hpp"

namespace {

namespace meta = std::meta;
using meta::info;

/** @brief The headers, in a fixed order: abi/<x>.hpp gives blasius_<x>.h. */
constexpr std::string_view headers[] = {"config", "gpu", "lapack_info", "provider_spec", "runtime", "sparse", "status", "types", "width"};

/** @brief One declaration of a header, as compile time renders it; the doc comment comes later. */
struct decl_rec {
    std::string stem;     /**< The abi header: "status" for abi/status.hpp. */
    std::string kind;     /**< "enum", "struct", "alias", "const" or "function". */
    unsigned line = 0;    /**< Where its name is, for the doc comment. */
    unsigned col = 0;     /**< The column of its name. */
    std::string c_name;   /**< The C name; empty for a function. */
    std::string cxx_name; /**< The qualified C++ name the C++ branch aliases; empty for a function. */
    std::string text;     /**< An alias's typedef, a constant's enum or a function's prototype. */
};

/** @brief An enumerator or a struct field. */
struct item_rec {
    unsigned decl = 0;    /**< Its declaration's index. */
    unsigned line = 0;    /**< Where its name is, for the doc comment. */
    unsigned col = 0;     /**< The column of its name. */
    std::string text;     /**< `BLASIUS_X_Y = 1,` or `int x;`. */
    std::string c_name;   /**< An enumerator's C name; empty for a field. */
    std::string cxx_name; /**< An enumerator's C++ name; empty for a field. */
};

/** @brief Both tables, filled in one pass over the abi namespaces and the global namespace. */
struct tables {
    std::vector<decl_rec> decls; /**< Every declaration, in collection order. */
    std::vector<item_rec> items; /**< Every enumerator and field, in declaration order. */
};

// ---------------------------------------------------------------- overrides

/*
 * The overrides cross into the generator's loops through std::meta::substitute and extract, which
 * cannot carry a pointer to a string literal: each is copied with define_static_string first.
 */

/** @brief The `c_enumerator_prefix(E)` override of enum @p E, or nullptr. */
template <info E>
constexpr const char* enumerator_prefix = [] consteval -> const char* {
    if constexpr (requires { c_enumerator_prefix(typename[:E:]{}); }) {
        return std::define_static_string(std::string_view(c_enumerator_prefix(typename[:E:]{})));
    } else {
        return nullptr;
    }
}();

/** @brief The `c_type(T S::*)` override for field @p M of type T in struct S, or nullptr. */
template <info M>
constexpr const char* field_type = [] consteval -> const char* {
    using S = typename[:meta::parent_of(M):];
    using T = typename[:meta::type_of(M):];
    if constexpr (requires { c_type(static_cast<T S::*>(nullptr)); }) {
        return std::define_static_string(std::string_view(c_type(static_cast<T S::*>(nullptr))));
    } else {
        return nullptr;
    }
}();

/** @brief The value of enumerator or constant @p R. */
template <info R>
constexpr long long value_of = static_cast<long long>([:R:]);

/** @brief Reached only when a declaration has no C form: the compile error names this call. */
void no_c_form(const char* what);

// ------------------------------------------------------------ compile time

consteval auto unchecked() { return meta::access_context::unchecked(); }

constexpr std::string upper(std::string_view s) {
    std::string r;
    for (const char c : s) {
        r += (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
    }
    return r;
}

/** @brief "status" when @p r is declared in include/blasius/abi/status.hpp, else empty. */
consteval std::string_view stem_view(info r) {
    const std::string_view f = meta::source_location_of(r).file_name();
    const auto slash = f.rfind('/');
    if (slash == std::string_view::npos || !f.ends_with(".hpp") || !f.substr(0, slash).ends_with("blasius/abi")) { return ""; }
    return f.substr(slash + 1, f.size() - slash - 1 - 4);
}

consteval std::string stem_of(info r) { return std::string(stem_view(r)); }

/** @brief An enumerator value: decimal, or hex beyond 16 bits (`-0x42530000`). */
consteval std::string c_int(long long v) {
    const bool neg = v < 0;
    unsigned long long a = neg ? 0ULL - static_cast<unsigned long long>(v) : static_cast<unsigned long long>(v);
    const bool hex = a > 0xFFFF;
    const char* digits = "0123456789ABCDEF";
    std::string r;
    do {
        r.insert(r.begin(), digits[a % (hex ? 16 : 10)]);
        a /= hex ? 16 : 10;
    } while (a != 0);
    return (neg ? "-" : "") + std::string(hex ? "0x" : "") + r;
}

consteval bool in_abi_namespace(info r) { return meta::parent_of(r) == ^^blasius::abi; }

consteval std::string qualified(info r) { return "::blasius::abi::" + std::string(meta::identifier_of(r)); }

/** @brief Every alias in `blasius::abi` declared in an abi header. */
consteval std::vector<info> abi_aliases() {
    std::vector<info> out;
    for (const info r : meta::members_of(^^blasius::abi, unchecked())) {
        if (meta::is_type_alias(r) && !stem_view(r).empty()) { out.push_back(r); }
    }
    return out;
}

consteval std::string leaf(std::string_view name, bool is_const, const std::string& d) {
    std::string base = (is_const ? "const " : "") + std::string(name);
    return d.empty() ? base : base + " " + d;
}

/** @brief C text declaring @p d (empty: abstract) with type @p t; tools/gen_c_headers.py `declarator`. */
consteval std::string declarator(info t, const std::string& d, const std::string& stem, bool top, const std::vector<info>& aliases) {
    const bool is_const = meta::is_const_type(t);
    const info u = meta::remove_const(t);
    if (top) {
        for (const info a : aliases) {
            if (stem_of(a) == stem && meta::is_pointer_type(meta::dealias(a)) && meta::dealias(a) == t) {
                return leaf("blasius_" + std::string(meta::identifier_of(a)), is_const, d);
            }
        }
    }
    if (meta::is_pointer_type(u)) {
        const info p = meta::remove_pointer(u);
        std::string nd = std::string("*") + (is_const ? " const" : "") + (d.empty() ? "" : " " + d);
        if (meta::is_function_type(p) || meta::is_array_type(p)) { nd = "(" + nd + ")"; }
        return declarator(p, nd, stem, false, aliases);
    }
    if (meta::is_array_type(u)) {
        return declarator(meta::remove_extent(u), d + "[" + c_int(static_cast<long long>(meta::extent(u))) + "]", stem, false, aliases);
    }
    if (meta::is_function_type(u)) {
        std::string params;
        for (const info p : meta::parameters_of(u)) {
            params += (params.empty() ? "" : ", ") + declarator(p, "", stem, false, aliases);
        }
        return declarator(meta::return_type_of(u), d + "(" + (params.empty() ? "void" : params) + ")", stem, false, aliases);
    }
    constexpr std::pair<info, std::string_view> builtins[] = {
        {^^void,               "void"              },
        {^^char,               "char"              },
        {^^signed char,        "signed char"       },
        {^^unsigned char,      "unsigned char"     },
        {^^short,              "short"             },
        {^^unsigned short,     "unsigned short"    },
        {^^int,                "int"               },
        {^^unsigned,           "unsigned"          },
        {^^long,               "int64_t"           },
        {^^unsigned long,      "size_t"            },
        {^^long long,          "blasius_int64"     },
        {^^unsigned long long, "unsigned long long"},
        {^^float,              "float"             },
        {^^double,             "double"            },
    };
    for (const auto& [b, name] : builtins) {
        if (u == b) { return leaf(name, is_const, d); }
    }
    if (meta::is_class_type(u)) {
        for (const info a : aliases) {
            if (stem_of(a) == stem && meta::is_class_type(meta::dealias(a)) && meta::dealias(a) == u) {
                return leaf("blasius_" + std::string(meta::identifier_of(a)), is_const, d);
            }
        }
    }
    if ((meta::is_class_type(u) || meta::is_enum_type(u)) && in_abi_namespace(u)) {
        return leaf("blasius_" + std::string(meta::identifier_of(u)), is_const, d);
    }
    no_c_form("a type with no C spelling");
    return "";
}

consteval void add(tables& t, info r, const char* kind, const std::string& c_name, const std::string& cxx_name, const std::string& text) {
    const auto loc = meta::source_location_of(r);
    t.decls.push_back({stem_of(r), kind, static_cast<unsigned>(loc.line()), static_cast<unsigned>(loc.column()), c_name, cxx_name, text});
}

consteval void add_item(tables& t, info r, const std::string& text, const std::string& c_name, const std::string& cxx_name) {
    const auto loc = meta::source_location_of(r);
    t.items.push_back({static_cast<unsigned>(t.decls.size() - 1), static_cast<unsigned>(loc.line()), static_cast<unsigned>(loc.column()),
                       text, c_name, cxx_name});
}

consteval void collect_type(tables& t, info r, const std::vector<info>& aliases) {
    const std::string stem = stem_of(r);
    const std::string name(meta::identifier_of(r));
    const std::string c_name = "blasius_" + name;
    if (meta::is_type_alias(r)) {
        const info target = meta::dealias(r);
        const std::string text = meta::is_class_type(target)
            ? "typedef struct blasius_" + std::string(meta::identifier_of(target)) + " " + c_name + ";"
            : "typedef " + declarator(target, c_name, stem, false, aliases) + ";";
        add(t, r, "alias", c_name, qualified(r), text);
    } else if (meta::is_enum_type(r)) {
        if (!meta::is_scoped_enum_type(r) || meta::underlying_type(r) != ^^int) { no_c_form("a C API enum is `enum class <name> : int`"); }
        const char* override = meta::extract<const char*>(meta::substitute(^^enumerator_prefix, {meta::reflect_constant(r)}));
        const std::string prefix = override != nullptr ? std::string(override) : "BLASIUS_" + upper(name) + "_";
        add(t, r, "enum", c_name, qualified(r), "");
        for (const info e : meta::enumerators_of(r)) {
            std::string ename(meta::identifier_of(e));
            const std::string cn = prefix + upper(ename.ends_with('_') ? std::string_view(ename).substr(0, ename.size() - 1) : ename);
            const long long v = meta::extract<long long>(meta::substitute(^^value_of, {meta::reflect_constant(e)}));
            add_item(t, e, cn + " = " + c_int(v) + ",", cn, ename);
        }
    } else if (meta::is_class_type(r)) {
        if (!meta::is_complete_type(r)) {
            return; // an incomplete struct: its alias declares the C typedef
        }
        add(t, r, "struct", c_name, qualified(r), "");
        for (const info f : meta::nonstatic_data_members_of(r, unchecked())) {
            const char* spelled = meta::extract<const char*>(meta::substitute(^^field_type, {meta::reflect_constant(f)}));
            const std::string fname(meta::identifier_of(f));
            const std::string text =
                spelled != nullptr ? std::string(spelled) + " " + fname : declarator(meta::type_of(f), fname, stem, true, aliases);
            add_item(t, f, text + ";", "", "");
        }
    } else {
        no_c_form("a type that is neither an enum, a struct nor an alias");
    }
}

consteval tables collect() {
    tables t;
    const std::vector<info> aliases = abi_aliases();
    for (const info r : meta::members_of(^^blasius::abi, unchecked())) {
        if (stem_view(r).empty() || meta::is_function(r)) {
            continue; // declarations outside abi/, and the consteval overrides
        }
        if (meta::is_type(r)) {
            collect_type(t, r, aliases);
        } else if (meta::is_variable(r) && meta::remove_cv(meta::type_of(r)) == ^^int) {
            const std::string cn = "BLASIUS_" + upper(meta::identifier_of(r));
            const long long v = meta::extract<long long>(meta::substitute(^^value_of, {meta::reflect_constant(r)}));
            add(t, r, "const", cn, qualified(r), "enum { " + cn + " = " + c_int(v) + " };");
        } else {
            no_c_form("a declaration with no C form");
        }
    }
    for (const info r : meta::members_of(^^::, unchecked())) {
        if (!meta::is_function(r) || stem_view(r).empty()) { continue; }
        const std::string stem = stem_of(r);
        std::string params;
        for (const info p : meta::parameters_of(r)) {
            params += (params.empty() ? "" : ", ") + declarator(meta::type_of(p), std::string(meta::identifier_of(p)), stem, true, aliases);
        }
        const std::string head = std::string(meta::identifier_of(r)) + "(" + (params.empty() ? "void" : params) + ")";
        add(t, r, "function", "", "", "BLASIUS_API " + declarator(meta::return_type_of(r), head, stem, true, aliases) + ";");
    }
    return t;
}

/*
 * A std::string cannot outlive constant evaluation, so the tables cross to run time as one
 * static string: one record per line, fields separated by '\t' (no generated text holds a tab
 * or a newline), "d" records for declarations and "i" records for items.
 */
consteval std::string serialise(const tables& t) {
    std::string s;
    for (const decl_rec& d : t.decls) {
        s += "d\t" + d.stem + "\t" + d.kind + "\t" + c_int(d.line) + "\t" + c_int(d.col) + "\t" + d.c_name + "\t" + d.cxx_name + "\t" +
            d.text + "\n";
    }
    for (const item_rec& i : t.items) {
        s +=
            "i\t" + c_int(i.decl) + "\t" + c_int(i.line) + "\t" + c_int(i.col) + "\t" + i.text + "\t" + i.c_name + "\t" + i.cxx_name + "\n";
    }
    return s;
}

constexpr const char* collected = std::define_static_string(serialise(collect()));

/** @brief The tables again, at run time. */
tables parse(std::string_view s) {
    tables t;
    while (!s.empty()) {
        const std::string_view line = s.substr(0, s.find('\n'));
        s.remove_prefix(line.size() + 1);
        std::vector<std::string> f;
        for (std::size_t a = 0;;) {
            const std::size_t b = line.find('\t', a);
            f.emplace_back(line.substr(a, b - a));
            if (b == std::string_view::npos) { break; }
            a = b + 1;
        }
        const auto num = [](const std::string& x) { return static_cast<unsigned>(std::stoul(x, nullptr, 0)); };
        if (f[0] == "d") {
            t.decls.push_back({f[1], f[2], num(f[3]), num(f[4]), f[5], f[6], f[7]});
        } else {
            t.items.push_back({num(f[1]), num(f[2]), num(f[3]), f[4], f[5], f[6]});
        }
    }
    return t;
}

// ---------------------------------------------------------------- run time

/** @brief An abi header's text, with the offset of each line's start. */
struct source {
    std::string text;
    std::vector<std::size_t> lines;

    explicit source(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        lines.push_back(0);
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '\n') { lines.push_back(i + 1); }
        }
    }

    [[nodiscard]] std::size_t at(unsigned line, unsigned col) const { return lines.at(line - 1) + col - 1; }

    /** @brief The `/ **< * /` comment after the name at (line, col) on its line, or empty. */
    [[nodiscard]] std::string trailing(unsigned line, unsigned col) const {
        const std::size_t pos = at(line, col);
        const std::size_t eol = text.find('\n', pos);
        const std::size_t start = text.find("/**<", pos);
        if (start == std::string::npos || start >= eol) { return ""; }
        return text.substr(start, text.find("*/", start) + 2 - start);
    }

    /**
     * @brief The `/ ** * /` block before the declaration whose name is at (line, col), or empty:
     *        walking back from the name, a comment end reached before a `;`, `,`, `{` or `}`.
     */
    [[nodiscard]] std::string leading(unsigned line, unsigned col) const {
        for (std::size_t p = at(line, col); p >= 2; --p) {
            const char c = text[p - 1];
            if (c == ';' || c == ',' || c == '{' || c == '}') { return ""; }
            if (c == '/' && text[p - 2] == '*') {
                const std::size_t start = text.rfind("/*", p - 2);
                const std::string comment = text.substr(start, p - start);
                return comment.starts_with("/**") && !comment.starts_with("/**<") && comment != "/**/" ? comment : "";
            }
        }
        return "";
    }

    /** @brief An item's doc comment: trailing first, as libclang attaches it. */
    [[nodiscard]] std::string item_doc(unsigned line, unsigned col) const {
        std::string t = trailing(line, col);
        return t.empty() ? leading(line, col) : t;
    }
};

/** @brief The abi header's includes, as the C header spells them. */
void includes(const std::string& src, std::vector<std::string>& system, std::vector<std::string>& local) {
    std::istringstream in(src);
    for (std::string ln; std::getline(in, ln);) {
        if (!ln.starts_with("#include")) { continue; }
        const std::size_t open = ln.find_first_of("<\"");
        const std::string name = ln.substr(open + 1, ln.find_first_of(">\"", open + 1) - open - 1);
        if (ln[open] == '<') {
            system.push_back("<" + name.substr(1) + ".h>");
        } else if (name.starts_with("../")) {
            local.push_back("\"" + name.substr(3) + "\"");
        } else {
            local.push_back("\"blasius_" + name.substr(0, name.size() - 4) + ".h\"");
        }
    }
}

/** @brief The abi header's `@file` block, renamed for the C header. */
std::string file_doc(const std::string& stem, const std::string& src) {
    for (std::size_t s = src.find("/**"); s != std::string::npos; s = src.find("/**", s)) {
        const std::size_t e = src.find("*/", s + 3) + 2;
        std::string block = src.substr(s, e - s);
        if (block.find("@file") != std::string::npos) {
            const std::string from = "@file abi/" + stem + ".hpp";
            if (const std::size_t at = block.find(from); at != std::string::npos) {
                block.replace(at, from.size(), "@file blasius_" + stem + ".h");
            }
            return block;
        }
        s = e;
    }
    return "";
}

/** @brief The C header for abi/<stem>.hpp, unformatted: tools/gen_c_headers.py `emit`, line for line. */
std::string emit(const tables& tab, const std::string& root, const std::string& stem) {
    const auto& decls = tab.decls;
    const auto& items = tab.items;
    const source src(root + "/include/blasius/abi/" + stem + ".hpp");
    std::vector<unsigned> mine;
    for (unsigned i = 0; i < decls.size(); ++i) {
        if (decls[i].stem == stem) { mine.push_back(i); }
    }
    std::ranges::sort(
        mine, [&decls](unsigned a, unsigned b) { return std::pair(decls[a].line, decls[a].col) < std::pair(decls[b].line, decls[b].col); });

    const std::string guard = "BLASIUS_" + std::string(upper(stem)) + "_H";
    std::vector<std::string> system;
    std::vector<std::string> local;
    includes(src.text, system, local);
    std::vector<std::string> out = {"/* SPDX-"
                                    "License-Identifier: Apache-2.0 */",
                                    file_doc(stem, src.text)};
    out.push_back("/* Generated from abi/" + stem + ".hpp by tools/gen_c_headers.py: do not edit (docs/DEVELOPMENT.md). */");
    out.insert(out.end(), {"#ifndef " + guard, "#define " + guard, ""});
    for (const auto* list : {&system, &local}) {
        if (!list->empty()) {
            for (const auto& h : *list) {
                out.push_back("#include " + h);
            }
            out.emplace_back("");
        }
    }
    out.emplace_back("#ifdef __cplusplus");
    if (std::ranges::any_of(mine, [&](unsigned i) {
            return std::ranges::any_of(items, [&](const item_rec& it) { return it.decl == i && !it.c_name.empty(); });
        })) {
        out.emplace_back("#include \"abi/c_enumerator.hpp\"");
    }
    out.insert(out.end(), {"#include \"abi/" + stem + ".hpp\"", ""});
    for (const unsigned i : mine) {
        const decl_rec& d = decls[i];
        const std::string_view kind = d.kind;
        if (kind == "const") { out.push_back("constexpr int " + d.c_name + " = " + d.cxx_name + ";"); }
        if (kind == "enum" || kind == "struct" || kind == "alias") {
            out.push_back("using " + std::string(d.c_name) + " = " + d.cxx_name + ";");
        }
        for (const item_rec& it : items) {
            if (it.decl == i && !it.c_name.empty()) {
                out.push_back("constexpr ::blasius::abi::c_enumerator<" + d.c_name + "> " + it.c_name + "(" + d.c_name +
                              "::" + it.cxx_name + ");");
            }
        }
    }
    out.emplace_back("#else");
    for (const unsigned i : mine) {
        const decl_rec& d = decls[i];
        const std::string_view kind = d.kind;
        out.emplace_back("");
        const std::string doc = kind == "const" ? src.item_doc(d.line, d.col) : src.leading(d.line, d.col);
        if (!doc.empty()) { out.push_back(doc); }
        if (kind == "enum" || kind == "struct") {
            out.push_back("typedef " + std::string(kind) + " " + d.c_name + " {");
            for (const item_rec& it : items) {
                if (it.decl != i) { continue; }
                const std::string idoc = src.item_doc(it.line, it.col);
                if (idoc.starts_with("/**<")) {
                    out.push_back("    " + std::string(it.text) + " " + idoc);
                } else if (!idoc.empty()) {
                    out.push_back("    " + idoc);
                    out.push_back("    " + std::string(it.text));
                } else {
                    out.push_back("    " + std::string(it.text));
                }
            }
            out.push_back("} " + std::string(d.c_name) + ";");
        } else {
            out.emplace_back(d.text);
        }
    }
    out.insert(out.end(), {"", "#endif", "", "#endif /* " + guard + " */", ""});
    std::string text;
    for (std::size_t i = 0; i < out.size(); ++i) {
        text += out[i] + (i + 1 < out.size() ? "\n" : "");
    }
    return text;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fputs("usage: blasius_gen_c_headers <repo root> <output directory>\n", stderr);
        return 2;
    }
    const tables tab = parse(collected);
    for (const std::string_view stem : headers) {
        const std::string path = std::string(argv[2]) + "/blasius_" + std::string(stem) + ".h";
        std::ofstream(path, std::ios::binary) << emit(tab, argv[1], std::string(stem));
    }
    return 0;
}
