// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_sparse_on_missing.cpp
 * @brief What sparse does when a provider can't serve something: `on_missing` and
 *        `sparse.on_missing` over an operation the matrix's provider lacks, a matrix it declines and
 *        a named provider that can't be used, at both index widths.
 *
 * Every scenario runs in a forked child, because each one needs a first use of its own, and `abort`
 * ends the process. The child writes what the C API did to the pipe its log goes to; the parent
 * compares.
 */
// NOLINTBEGIN(concurrency-mt-unsafe): the child sets its environment before its first BLASius call, on its only thread
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

#include "blasius/blasius.h"
#include "blasius/blasius_sparse.h"
#include "blasius_test_nocore.h"
#include "sparse_slots.hpp"

using namespace blasius;
using namespace blasius::sparse;

namespace {

/** @brief The reference provider with spmv alone, and without matrices that have no entries. */
class PartialAdapter final : public Adapter {
  public:
    [[nodiscard]] const char* name() const override { return "partial"; }
    Status createHandle(const MatrixView& mat, void** handle) override {
        *handle = nullptr;
        return mat.nnz == 0 ? Status::Unsupported : Status::Ok;
    }
    Status spmv(Op op, const void* alpha, const MatrixView& mat, void* handle, const void* x, const void* beta, void* y) override {
        return referenceProvider().spmv(op, alpha, mat, handle, x, beta, y);
    }
    Status spmm(Layout /*layout*/, Op /*op*/, const void* /*alpha*/, const MatrixView& /*mat*/, void* /*handle*/, const void* /*b*/,
                long long /*ncols_b*/, long long /*ldb*/, const void* /*beta*/, void* /*c*/, long long /*ldc*/) override {
        return Status::Unsupported;
    }
};

/** @brief A Baseline provider that says when it is opened. */
std::unique_ptr<Adapter> createBaseline(providers::SharedLibrary* /*lib*/, config::IndexWidth /*width*/) {
    (void)std::fputs("baseline provider opened\n", stderr);
    return std::make_unique<PartialAdapter>();
}

/** @brief How a child ended, and what it and its log wrote. */
struct ChildResult {
    bool aborted{false};
    bool finished{false}; /**< it ran to its end */
    std::string output;

    [[nodiscard]] bool has(std::string_view text) const { return output.find(text) != std::string::npos; }
    /** @brief How often @p text is in the output. */
    [[nodiscard]] int count(std::string_view text) const {
        int n = 0;
        for (auto at = output.find(text); at != std::string::npos; at = output.find(text, at + text.size())) {
            ++n;
        }
        return n;
    }
};

/** @brief The environment of a child: name and value. */
using Environment = std::vector<std::pair<std::string, std::string>>;

/** @brief Run @p body in a forked child whose configuration is @p env and the two providers registered here. */
ChildResult inChild(const Environment& env, const std::function<void()>& body) {
    std::array<int, 2> fds{};
    REQUIRE(pipe(fds.data()) == 0);
    std::fflush(nullptr);
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        blasius_test_no_core_dumps();
        (void)std::signal(SIGABRT, SIG_DFL);
        close(fds[0]);
        dup2(fds[1], STDERR_FILENO);
        for (const char* name : {"BLASIUS_ON_MISSING", "BLASIUS_SPARSE_ON_MISSING", "BLASIUS_SPARSE_PROVIDER", "BLASIUS_SPARSE_BASELINE"}) {
            unsetenv(name);
        }
        setenv("BLASIUS_CONFIG", "", 1);
        for (const auto& [name, value] : env) {
            setenv(name.c_str(), value.c_str(), 1);
        }
        auto& slots = SparseSlots::instance();
        (void)slots.registerAdapter(
            "partial",
            {
                .create = [](providers::SharedLibrary*,
                             config::IndexWidth) { return std::unique_ptr<Adapter>{std::make_unique<PartialAdapter>()}; },
            });
        (void)slots.registerAdapter("own_baseline", {.create = &createBaseline});
        (void)blasius_set_log("info");
        body();
        _exit(0);
    }
    close(fds[1]);
    ChildResult result;
    std::array<char, 512> buf{};
    while (true) {
        const auto n = read(fds[0], buf.data(), buf.size());
        if (n <= 0) { break; }
        result.output.append(buf.data(), static_cast<std::size_t>(n));
    }
    close(fds[0]);
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    result.aborted = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
    result.finished = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    return result;
}

/** @brief Write one line of a child's own results. */
void say(const std::string& line) { (void)std::fputs((line + "\n").c_str(), stderr); }

/** @brief A 2x2 identity at @p width, or with no entries: "create=<status> handle=<null|set>" is written. */
blasius_sparse_mat* createMatrix(blasius_width width, bool empty) {
    static constexpr std::array<int, 3> row_ptr{0, 1, 2};
    static constexpr std::array<int, 2> col_ind{0, 1};
    static constexpr std::array<blasius_int64, 3> row_ptr64{0, 1, 2};
    static constexpr std::array<blasius_int64, 2> col_ind64{0, 1};
    static constexpr std::array<int, 3> none{0, 0, 0};
    static constexpr std::array<blasius_int64, 3> none64{0, 0, 0};
    static constexpr std::array<double, 2> values{1.0, 1.0};
    int not_a_matrix = 0;
    auto* mat = reinterpret_cast<blasius_sparse_mat*>(&not_a_matrix); // a failed create must clear it
    const auto st = width == BLASIUS_WIDTH_ILP64
        ? blasius_sparse_create_csr_d_64(&mat, 2, 2, empty ? 0 : 2, (empty ? none64 : row_ptr64).data(), col_ind64.data(), values.data())
        : blasius_sparse_create_csr_d(&mat, 2, 2, empty ? 0 : 2, (empty ? none : row_ptr).data(), col_ind.data(), values.data());
    say(std::string{"create="} + blasius_sparse_status_string(st) + " handle=" + (mat == nullptr ? "null" : "set"));
    return mat;
}

/** @brief One spmm on @p mat: "spmm=<status> output=<written|untouched> by=<provider>" is written. */
void multiply(const blasius_sparse_mat* mat) {
    constexpr std::array<double, 2> b{3.0, 4.0};
    std::array<double, 2> c{-7.0, -7.0};
    const auto st = blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1.0, mat, b.data(), 1, 1, 0.0, c.data(), 1);
    const bool untouched = c == std::array<double, 2>{-7.0, -7.0};
    const char* by = blasius_sparse_matrix_last_provider_name(mat);
    say(std::string{"spmm="} + blasius_sparse_status_string(st) + " output=" + (untouched ? "untouched" : "written") +
        " by=" + (by != nullptr ? by : "none"));
}

/** @brief What can be missing. */
enum class Missing : std::uint8_t { operation, matrix, provider };

/** @brief Meet @p missing at @p width, with @p settings (and maybe a Baseline provider) in the environment. */
ChildResult meet(Missing missing, blasius_width width, Environment settings, bool own_baseline = false) {
    settings.emplace_back("BLASIUS_SPARSE_ALL_PROVIDER", missing == Missing::provider ? "no_such_provider" : "partial");
    if (own_baseline) { settings.emplace_back("BLASIUS_SPARSE_ALL_BASELINE", "own_baseline"); }
    return inChild(settings, [=] {
        const auto* mat = createMatrix(width, missing == Missing::matrix);
        if (missing == Missing::operation && mat != nullptr) { multiply(mat); }
    });
}

/** @brief The settings that say @p on_missing and @p sparse; an empty word leaves one unset. */
Environment settings(std::string_view on_missing, std::string_view sparse) {
    Environment env;
    if (!on_missing.empty()) { env.emplace_back("BLASIUS_ON_MISSING", on_missing); }
    if (!sparse.empty()) { env.emplace_back("BLASIUS_SPARSE_ON_MISSING", sparse); }
    return env;
}

constexpr std::array kMissing{Missing::operation, Missing::matrix, Missing::provider};
constexpr std::array kWidths{BLASIUS_WIDTH_LP64, BLASIUS_WIDTH_ILP64};

/** @brief The width's name in a message. */
std::string_view nameOf(blasius_width width) { return width == BLASIUS_WIDTH_ILP64 ? "ilp64" : "lp64"; }

/** @brief Check that @p r fell back, as sparse does by default. */
void checkServed(const ChildResult& r, Missing missing) {
    CHECK(r.finished);
    CHECK(r.has("create=ok handle=set\n"));
    if (missing == Missing::operation) {
        CHECK(r.has("spmm=ok output=written by=reference\n"));
        CHECK(r.has("the baseline provider 'reference' serves it"));
    }
    if (missing == Missing::provider) { CHECK(r.has("using the reference provider")); }
}

/** @brief Check that @p r aborted on @p missing, with an Error that names @p setting. */
void checkAborted(const ChildResult& r, Missing missing, blasius_width width, std::string_view setting) {
    CHECK(r.aborted);
    CHECK_FALSE(r.has(missing == Missing::operation ? "spmm=" : "create="));
    const auto at = r.output.find("[error]: cannot ");
    REQUIRE(at != std::string::npos);
    const auto line = std::string_view{r.output}.substr(at);
    CHECK(line.find(setting) != std::string_view::npos);
    CHECK(line.find(nameOf(width)) != std::string_view::npos);
    CHECK(line.find(missing == Missing::provider ? "no_such_provider" : "partial") != std::string_view::npos);
}

/** @brief Check that @p r returned the status, with nothing written or created. */
void checkStatus(const ChildResult& r, Missing missing) {
    CHECK(r.finished);
    if (missing == Missing::operation) {
        CHECK(r.has("create=ok handle=set\n"));
        CHECK(r.has("spmm=unsupported output=untouched by=none\n"));
    } else {
        CHECK(r.has("create=unsupported handle=null\n"));
    }
}

} // namespace

TEST_CASE("on_missing governs sparse, and sparse.on_missing overrides it", "[sparse][on_missing]") {
    struct Row {
        std::string_view on_missing;
        std::string_view sparse;
        std::string_view effective; /**< the setting that decides */
    };
    constexpr std::array<Row, 9> rows{
        {
         {.on_missing = "", .sparse = "", .effective = "on_missing=baseline"},
         {.on_missing = "baseline", .sparse = "", .effective = "on_missing=baseline"},
         {.on_missing = "abort", .sparse = "", .effective = "and on_missing=abort"},
         {.on_missing = "", .sparse = "baseline", .effective = "sparse.on_missing=baseline"},
         {.on_missing = "", .sparse = "abort", .effective = "and sparse.on_missing=abort"},
         {.on_missing = "", .sparse = "status", .effective = "sparse.on_missing=status"},
         {.on_missing = "abort", .sparse = "baseline", .effective = "sparse.on_missing=baseline"},
         {.on_missing = "abort", .sparse = "status", .effective = "sparse.on_missing=status"},
         {.on_missing = "baseline", .sparse = "abort", .effective = "and sparse.on_missing=abort"},
         },
    };
    for (const auto& row : rows) {
        for (const auto missing : kMissing) {
            for (const auto width : kWidths) {
                const auto r = meet(missing, width, settings(row.on_missing, row.sparse));
                CAPTURE(row.on_missing, row.sparse, static_cast<int>(missing), nameOf(width), r.output);
                if (row.effective.ends_with("=abort")) {
                    checkAborted(r, missing, width, row.effective);
                } else if (row.effective.ends_with("=status")) {
                    checkStatus(r, missing);
                    CHECK(r.has(row.effective));
                } else {
                    checkServed(r, missing);
                }
            }
        }
    }
}

TEST_CASE("Solves and conversions that a provider lacks follow the same setting", "[sparse][on_missing]") {
    const auto run = [](blasius_width width, std::string_view choice) {
        auto env = settings("", choice);
        env.emplace_back("BLASIUS_SPARSE_ALL_PROVIDER", "partial");
        return inChild(env, [width] {
            constexpr std::array<blasius_int64, 2> offsets64{0, 1};
            constexpr std::array<int, 2> offsets{0, 1};
            constexpr std::array<double, 1> value{2.0};
            blasius_sparse_desc d{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
            d.dtype = BLASIUS_SPARSE_DTYPE_D;
            d.offset_width = d.index_width = width;
            d.kind = BLASIUS_SPARSE_KIND_TRIANGULAR;
            d.fill = BLASIUS_SPARSE_FILL_LOWER;
            d.rows = d.cols = d.nnz = 1;
            d.offsets = d.indices = width == BLASIUS_WIDTH_ILP64 ? static_cast<const void*>(offsets64.data()) : offsets.data();
            d.values = value.data();
            blasius_sparse_mat* mat = nullptr;
            (void)blasius_sparse_create(&mat, &d);
            const double b = 6.0;
            double x = 0.0;
            const auto report = [&](const char* name, blasius_sparse_status st, bool untouched) {
                const char* by = blasius_sparse_matrix_last_provider_name(mat);
                say(std::string{name} + "=" + blasius_sparse_status_string(st) + " output=" + (untouched ? "untouched" : "written") +
                    " by=" + (by != nullptr ? by : "none"));
            };
            for (int i = 0; i < 2; ++i) { // the second of each is not logged
                x = -7.0;
                auto st = blasius_sparse_trsv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, &b, &x);
                report("trsv", st, x == -7.0);
                x = -7.0;
                st = blasius_sparse_trsm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1.0, mat, &b, 1, 1, &x, 1);
                report("trsm", st, x == -7.0);
                blasius_sparse_plan* plan = nullptr;
                blasius_int64 nnz = -7;
                st = blasius_sparse_convert_plan(&plan, BLASIUS_SPARSE_NO_TRANS, mat, BLASIUS_SPARSE_FORMAT_COO, &nnz);
                report("convert", st, plan == nullptr && nnz == -7);
                if (plan != nullptr) { (void)blasius_sparse_plan_destroy(plan); }
                nnz = -7;
                st = blasius_sparse_spgemm_plan(&plan, BLASIUS_SPARSE_NO_TRANS, mat, BLASIUS_SPARSE_NO_TRANS, mat, &nnz);
                report("spgemm", st, plan == nullptr && nnz == -7);
                if (plan != nullptr) { (void)blasius_sparse_plan_destroy(plan); }
                nnz = -7;
                st = blasius_sparse_add_plan_d(&plan, BLASIUS_SPARSE_NO_TRANS, 1.0, mat, mat, &nnz);
                report("add", st, plan == nullptr && nnz == -7);
                if (plan != nullptr) { (void)blasius_sparse_plan_destroy(plan); }
            }
            (void)blasius_sparse_destroy(mat);
        });
    };
    for (const auto width : kWidths) {
        const auto served = run(width, "");
        const auto status = run(width, "status");
        const auto aborted = run(width, "abort");
        CAPTURE(nameOf(width), served.output, status.output, aborted.output);
        CHECK(served.finished);
        CHECK(status.finished);
        for (const std::string name : {"trsv", "trsm", "convert", "spgemm", "add"}) {
            CAPTURE(name);
            CHECK(served.count(name + "=ok output=written by=reference\n") == 2);
            CHECK(served.count("cannot serve this " + name + "; the baseline provider 'reference' serves it") == 1);
            CHECK(status.count(name + "=unsupported output=untouched by=none\n") == 2);
            CHECK(status.count("cannot serve this " + name + "; the call returns unsupported") == 1);
        }
        CHECK(aborted.aborted);
        CHECK(aborted.has("cannot run sparse trsv ("));
    }
}

TEST_CASE("status is no value of on_missing, so sparse keeps its default", "[sparse][on_missing]") {
    const auto r = meet(Missing::operation, BLASIUS_WIDTH_LP64, settings("status", ""));
    CAPTURE(r.output);
    CHECK(r.has("BLASIUS_ON_MISSING"));
    CHECK(r.has("expected one of: baseline abort"));
    checkServed(r, Missing::operation);
}

TEST_CASE("Only baseline asks the configured Baseline provider", "[sparse][on_missing]") {
    for (const auto width : kWidths) {
        for (const auto missing : {Missing::operation, Missing::matrix}) {
            // This Baseline provider lacks the operation and the matrix too: the reference provider serves them.
            const auto served = meet(missing, width, {}, true);
            CAPTURE(static_cast<int>(missing), nameOf(width), served.output);
            CHECK(served.count("baseline provider opened\n") == 1);
            checkServed(served, missing);

            const auto status = meet(missing, width, settings("", "status"), true);
            CAPTURE(status.output);
            CHECK_FALSE(status.has("baseline provider opened"));
            checkStatus(status, missing);

            const auto aborted = meet(missing, width, settings("abort", ""), true);
            CAPTURE(aborted.output);
            CHECK_FALSE(aborted.has("baseline provider opened"));
            CHECK(aborted.has("so the baseline provider 'own_baseline' is not consulted"));
            checkAborted(aborted, missing, width, "on_missing=abort");
        }
    }
}

TEST_CASE("An Application override of either setting applies from the next call", "[sparse][on_missing]") {
    for (const auto width : kWidths) {
        const auto r = inChild(
            {
                {"BLASIUS_SPARSE_ALL_PROVIDER", "partial"},
        },
            [width] {
                const auto* mat = createMatrix(width, false);
                multiply(mat); // served
                (void)blasius_set_sparse_on_missing(BLASIUS_SPARSE_ON_MISSING_STATUS);
                multiply(mat); // unsupported, and the last provider is still the first call's
                multiply(mat);
                (void)blasius_set_on_missing(BLASIUS_ON_MISSING_ABORT); // sparse.on_missing outranks it
                multiply(mat);
                say("changed back");
                (void)blasius_set_sparse_on_missing(BLASIUS_SPARSE_ON_MISSING_BASELINE);
                multiply(mat);
            });
        CAPTURE(nameOf(width), r.output);
        CHECK(r.finished);
        CHECK(r.count("spmm=ok output=written by=reference\n") == 2);
        CHECK(r.count("spmm=unsupported output=untouched by=reference\n") == 3);
        CHECK(r.output.find("changed back") < r.output.rfind("spmm=ok"));
        CHECK(r.count("the call returns unsupported") == 1); // logged once

        const auto aborted = inChild(
            {
                {"BLASIUS_SPARSE_ALL_PROVIDER", "partial"},
        },
            [width] {
                const auto* mat = createMatrix(width, false);
                (void)blasius_set_on_missing(BLASIUS_ON_MISSING_ABORT);
                multiply(mat);
            });
        CAPTURE(aborted.output);
        checkAborted(aborted, Missing::operation, width, "and on_missing=abort");
    }
}

TEST_CASE("A Slot whose named provider can't be used stays empty until one can", "[sparse][on_missing]") {
    for (const std::string_view choice : {"abort", "status"}) {
        for (const auto width : kWidths) {
            auto env = settings("", choice);
            env.emplace_back("BLASIUS_SPARSE_ALL_PROVIDER", "no_such_provider");
            const auto r = inChild(env, [width] {
                const auto slot = width == BLASIUS_WIDTH_ILP64 ? BLASIUS_SPARSE_ILP64 : BLASIUS_SPARSE_LP64;
                // Asking for the name, or for an eager load, never aborts.
                for (int i = 0; i < 2; ++i) {
                    say(std::string{"active="} + (blasius_sparse_provider_name(width) == nullptr ? "none" : "some"));
                }
                std::array<blasius_slot_status, 4> loads{};
                std::size_t n = 0;
                say(blasius_status_string(blasius_load_all(loads.data(), loads.size(), &n)));
                blasius_provider_spec spec{};
                spec.name = "partial";
                say(std::string{"set="} + blasius_status_string(blasius_set_provider(slot, &spec)));
                (void)createMatrix(width, false);
                say(std::string{"active="} + blasius_sparse_provider_name(width));
            });
            CAPTURE(choice, nameOf(width), r.output);
            CHECK(r.finished);
            CHECK(r.count("active=none\n") == 2);
            CHECK(r.count("this Slot has no provider") == 2); // once for each width: the eager load asks both
            CHECK(r.has("set=ok\n"));
            CHECK(r.has("create=ok handle=set\n"));
            CHECK(r.has("active=partial\n"));
        }
    }
}
// NOLINTEND(concurrency-mt-unsafe)
