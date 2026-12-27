# Releases and continuous integration

This page is for maintainers: how to publish a release, what protects it, and how to switch the GitHub
workflows on and off.

**A release starts only when a person starts it, and nothing is public until that person has approved the
upload.** Each workflow also waits for a repository variable of its own, and runs only in `mlxd/blasius`,
never in a fork.

| Workflow | Starts on | Does | Switch |
|---|---|---|---|
| `ci.yml` | a pull request, a merge to `main` | the presets `default`, `clang`, `lint` and `tsan` on Linux x86_64 | `BLASIUS_CI` |
| `ci.yml` | the label `ci:all` on a pull request, or by hand | [the full tests](#the-full-tests) | `BLASIUS_CI` |
| `release.yml` | by hand, without a version | a rehearsal: the full tests, the sdist, the wheels and [the archives](#the-archives-without-python), all checked and none published | `BLASIUS_RELEASE` |
| `release.yml` | by hand, with a version | the same, then the upload to PyPI after your approval, then the tag and the GitHub release | `BLASIUS_RELEASE` |

`tests.yml` holds the test jobs that both call. They run [CMake presets](DEVELOPMENT.md), so the same
run on your machine is `cmake --workflow --preset <name>`.

## Publish a release

Between releases, `main` calls itself the next version with `-dev`: `0.2.0-dev`. pip writes that as
`0.2.0.dev0`, and sorts it after 0.1.0 and before 0.2.0. The library's name already has the new number,
`libblasius.so.0.2`, so a development build is never loaded in place of a release.

1. **Set the version, and merge:** `python3 tools/set_version.py X.Y.Z`. It writes the version in
   `CMakeLists.txt`, in the samples, test projects and pins that repeat it, and on top of `CHANGELOG.md`.
   The test `set_version` fails when one of them disagrees. Read the changelog's section once more here:
   every pull request [added its entry](DEVELOPMENT.md#changelog), and together they are the text of the release.
   `python3 tools/ci/check_release.py notes` prints it.
2. **Go through the [release checks](WHEELS.md#release-checks)** that need real hardware, and read `python/PYPI.md`, the
   project's page on PyPI. It is `README.md` with full links; after a change there, run `python3 tools/pypi_readme.py`.
3. **Start it,** on the website (Actions, Release, Run workflow, and type the version) or with:

   ```sh
   gh workflow run release.yml --repo mlxd/blasius -f version=X.Y.Z
   ```

   Without a version, the same command is a rehearsal. Merge nothing that changes `.github/workflows/` until
   the release is out: GitHub may then refuse to make the tag.
4. **Approve the upload, on the website.** Open the run, compare its version and commit with what you mean to
   release, see that every test job passed, and press *Review deployments*. This is the last point where you can stop.
5. **Look at the result:** the files on [PyPI](https://pypi.org/p/blasius), then the
   [GitHub release](https://github.com/mlxd/blasius/releases) with its three archives and `SHA256SUMS`.
6. **Start the next cycle, and merge:** `python3 tools/set_version.py X.Y+1.0-dev`. Use a new minor version
   when the ABI may change; while the major version is 0, that is the usual step. This also starts the new
   section in `CHANGELOG.md`.

A run with a version stops at once when it isn't on `main`, when the version isn't the one in `CMakeLists.txt`, when that
still has `-dev`, when `CHANGELOG.md` has no entries for it, or when its tag exists. The upload then needs every test
job, the wheel checks on each platform, a folder with exactly the sdist and six wheels, and the archives
(`tools/ci/check_release.py`).

## When a run fails

| What failed | What is public | Do this |
|---|---|---|
| A test, a build or a check | nothing | Fix it, merge, and start again with the same version. If only a machine was missing, use *Re-run failed jobs* |
| The upload to PyPI | perhaps some of the files | *Re-run failed jobs*. PyPI accepts a file it already has when it is the same one |
| The GitHub release | the files on PyPI | Delete the draft on the releases page, if there is one, and use *Re-run failed jobs*, within 30 days |

**Never use *Re-run all jobs* after an upload.** It builds new files, and PyPI refuses a second file with the same name.
A mistake in a file on PyPI takes a new version.

If GitHub still refuses the release, download `checked-archives` from the run, and make the release from the same commit:
`gh release create vX.Y.Z <the files> --target <commit> --title "BLASius X.Y.Z" --notes-file <the text>`.

## What protects a release

- **A person decides, twice:** by starting the run with a version, and by approving the upload. Do both yourself. A coding
  agent never starts or approves a release ([agents/safety.md](../agents/safety.md)), also when it has your login.
- **There is no PyPI password or token.** PyPI takes files from `release.yml` in the environment `pypi`, and from nowhere
  else ([trusted publishing](https://docs.pypi.org/trusted-publishers/)). That shows where the files come from. Whether they
  should go out is what your approval says.
- **What is published is what was checked.** The last two jobs take the files by the number of the artifact that the job
  `files` stored after its checks.
- **The GitHub release comes last,** because it can't be changed. With *immutable releases*, GitHub locks the tag and the
  files as soon as a release is published. It also means that a failed test never leaves a tag or an empty release behind.
- **Anyone can check a download:** `gh release verify-asset vX.Y.Z <file> --repo mlxd/blasius` for an archive. PyPI shows the
  workflow and the commit of each file on its page.

These settings do it. Look at them before a release if somebody changed the repository:

| Where | Setting |
|---|---|
| PyPI, project `blasius`, Publishing | one trusted publisher: owner `mlxd`, repository `blasius`, workflow `release.yml`, environment `pypi`. No API tokens |
| GitHub, Environments, `pypi` | you as required reviewer, administrators can't bypass it, deployments from the branch `main` only |
| GitHub, Rules | `main` changes through pull requests; a tag `v*` can't be moved or deleted |
| GitHub, General | *immutable releases* on |
| GitHub, Actions | the default token can only read |

## The archives without Python

A C, C++, Rust or Fortran user may have no Python, and a build from source needs one. So the release on
GitHub gets an archive for each platform that has a wheel, `blasius-X.Y.Z-<platform>.tar.gz` for
`linux-x86_64`, `linux-aarch64` and `macos-arm64`, and `SHA256SUMS`.

`tools/ci/release_archive.py` makes them from the wheels that the same run built and tested; nothing is
built twice. To make one from a wheel you have: `python3 tools/ci/release_archive.py <folder of wheels> <output folder>`.

| In the archive | Left out |
|---|---|
| `bin/blasius`, the command for `info` and `bench` | `blasius run`, which runs Python programs |
| `lib/`: `libblasius`, the Shipped baseline, the libraries with the standard names, the [drop-in libraries](DROP_IN_SYSTEM.md) for other programs, the CMake package and the pkg-config files | `libblasius_scipy_*`, which only `blasius.dropin` loads |
| `include/`, and `share/` with the source of the Fortran modules and of the pin libraries | the Python modules and the extension |
| [every licence file](LICENSING.md#installed-licence-files) of the wheel | the wheel's own metadata |

A new file in the wheel's top folder stops the script until you decide there which side it is on.

`tools/ci/check_release.py archives` then fails when an archive is missing, is of another version, or
lacks a licence file. That happens before anything is uploaded, to PyPI too. The job `release` publishes
them with the GitHub release after the upload to PyPI, and it is the only job that may write to the repository.

## Switch them on or off

```sh
gh variable set BLASIUS_CI --body on --repo mlxd/blasius         # pull requests and merges
gh variable set BLASIUS_RELEASE --body on --repo mlxd/blasius    # releases
gh variable delete BLASIUS_CI --repo mlxd/blasius                # off again
```

While a switch is off, GitHub still lists each run, as skipped. It uses no machine time.

## The full tests

- **Linux x86_64:** `default`, `clang`, `lint`, `tsan`, `asan`, `slow`, `python`, `lapack`, `openmp`,
  `openmp-clang`, `serial` and `serial-tsan`.
- **Linux aarch64:** `default` and `lapack`.
- **macOS 15**, on Apple Silicon and on Intel: `default`. The LAPACK suite has no list of known failures
  for macOS yet, so it does not run there.

GitHub's machines have no oneMKL, AOCL, ArmPL or FlexiBLAS, so the tests that need one are skipped there.
[DEVELOPMENT.md](DEVELOPMENT.md) says how to supply them on your machine.

## Cached OpenBLAS builds

Building OpenBLAS takes about 15 minutes of a test job, so GitHub's cache keeps each variant
(`.github/actions/baseline`). `tools/ci/baseline.py` names an entry by the compilers, the flags, the
OpenBLAS release and the build scripts; when one of them changes, the next run builds it again. There is
nothing to clear by hand. An entry made on `main` serves every pull request; one made on a pull request
serves that pull request only. GitHub drops an entry after 7 days without use.

The wheels of a release never come from this cache: `release.yml` builds their OpenBLAS in the same run.
