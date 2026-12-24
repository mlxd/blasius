// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_duplicate_instance.cpp
 * @brief Duplicate-instance guard: two copies of libblasius at different paths
 *        in one process produce exactly one Warning naming both paths; a
 *        child started by fork+exec does not warn.
 *
 * Deliberately links nothing from BLASius: the guard runs in every
 * loaded instance, including one linked into this executable.
 *
 * Modes (internal): `--load P...` dlopens each path; `--load-exec P`
 * dlopens P, then fork+execs `--load P` and waits for it;
 * `--load-reexec P` dlopens P, then execs `--load P` without fork;
 * `--load-stale P` plants a record naming an unmapped path, then loads P.
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

const char* const kMarker = "libblasius is loaded twice";

int loadAll(char** paths, int n) {
    for (int i = 0; i < n; ++i) {
        if (!dlopen(paths[i], RTLD_NOW | RTLD_LOCAL)) {
            std::fprintf(stderr, "dlopen(%s) failed: %s\n", paths[i], dlerror());
            return 2;
        }
    }
    return 0;
}

int loadThenExec(const char* self, char* path) {
    if (loadAll(&path, 1) != 0) { return 2; }
    const pid_t pid = fork();
    if (pid == 0) {
        execl(self, self, "--load", path, static_cast<char*>(nullptr));
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 3;
}

/**
 * @brief dlopen P, then exec this program again WITHOUT fork: same pid, inherited environment, so
 *        the guard's record from the first image is still there.
 */
int loadThenReexec(const char* self, char* path) {
    if (loadAll(&path, 1) != 0) { return 2; }
    execl(self, self, "--load", path, static_cast<char*>(nullptr));
    return 127;
}

/** @brief Plant a record for this pid naming a library that is not mapped, then load. */
int loadWithStaleRecord(char* path) {
    const std::string name = "__BLASIUS_INSTANCE_" + std::to_string(getpid());
    setenv(name.c_str(), "0x1 /nonexistent/libblasius.so.0.1", 1);
    return loadAll(&path, 1);
}

/** @brief Run this executable with `args`, returning its stderr. */
std::string runCapture(const char* self, const std::vector<std::string>& args, int& exitCode) {
    int fds[2];
    if (pipe(fds) != 0) { std::exit(2); }
    const pid_t pid = fork();
    if (pid == 0) {
        dup2(fds[1], 2);
        close(fds[0]);
        close(fds[1]);
        std::vector<char*> argv{const_cast<char*>(self)};
        for (const auto& a : args) {
            argv.push_back(const_cast<char*>(a.c_str()));
        }
        argv.push_back(nullptr);
        execv(self, argv.data());
        _exit(127);
    }
    close(fds[1]);
    std::string out;
    char buf[4096];
    ssize_t n;
    while ((n = read(fds[0], buf, sizeof(buf))) > 0) {
        out.append(buf, static_cast<size_t>(n));
    }
    close(fds[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return out;
}

int countOf(const std::string& text, const std::string& needle) {
    int count = 0;
    for (auto pos = text.find(needle); pos != std::string::npos; pos = text.find(needle, pos + 1)) {
        ++count;
    }
    return count;
}

int failures = 0;
void check(bool ok, const char* what, const std::string& detail = {}) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) {
        ++failures;
        if (!detail.empty()) { std::printf("--- stderr ---\n%s--------------\n", detail.c_str()); }
    }
}

} // namespace

int main(int argc, char** argv) {
    unsetenv("BLASIUS_LOG");
    if (argc >= 3 && std::strcmp(argv[1], "--load") == 0) { return loadAll(argv + 2, argc - 2); }
    if (argc == 3 && std::strcmp(argv[1], "--load-exec") == 0) { return loadThenExec(argv[0], argv[2]); }
    if (argc == 3 && std::strcmp(argv[1], "--load-reexec") == 0) { return loadThenReexec(argv[0], argv[2]); }
    if (argc == 3 && std::strcmp(argv[1], "--load-stale") == 0) { return loadWithStaleRecord(argv[2]); }
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <path to libblasius>\n", argv[0]);
        return 2;
    }

    const fs::path work = fs::temp_directory_path() / ("blasius-dup-" + std::to_string(getpid()));
    const fs::path a = work / "a" / "libblasius.so.0.1";
    const fs::path b = work / "b" / "libblasius.so.0.1";
    fs::create_directories(a.parent_path());
    fs::create_directories(b.parent_path());
    fs::copy_file(argv[1], a);
    fs::copy_file(argv[1], b);

    int code = 0;
    std::string err = runCapture(argv[0], {"--load", a.string()}, code);
    check(code == 0 && countOf(err, kMarker) == 0, "one instance: no warning", err);

    err = runCapture(argv[0], {"--load", a.string(), b.string()}, code);
    check(code == 0 && countOf(err, kMarker) == 1, "two copies: exactly one warning", err);
    check(err.find(a.string()) != std::string::npos && err.find(b.string()) != std::string::npos, "the warning names both paths", err);
    check(err.find("Swap and configuration") != std::string::npos, "the warning says why it matters", err);

    err = runCapture(argv[0], {"--load-exec", a.string()}, code);
    check(code == 0 && countOf(err, kMarker) == 0, "fork+exec child: no warning", err);

    err = runCapture(argv[0], {"--load-reexec", a.string()}, code);
    check(code == 0 && countOf(err, kMarker) == 0, "exec without fork (same pid): no warning", err);

    err = runCapture(argv[0], {"--load-stale", a.string()}, code);
    check(code == 0 && countOf(err, kMarker) == 0, "stale record for an unmapped path: no warning", err);

    fs::remove_all(work);
    return failures == 0 ? 0 : 1;
}
