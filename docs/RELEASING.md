# Releases and continuous integration

This page is for maintainers: how to switch on the GitHub workflows, and how to publish a release
to PyPI.

**Both workflows are off, and neither has run on GitHub yet.** Each waits for a repository variable
of its own, and runs only in `mlxd/blasius`, never in a fork.

| Workflow | Starts on | Does | Switch |
|---|---|---|---|
| `ci.yml` | a pull request, a merge to `main` | the presets `default`, `clang`, `lint` and `tsan` on Linux x86_64 | `BLASIUS_CI` |
| `ci.yml` | the label `ci:all` on a pull request, or by hand | [the full tests](#the-full-tests) | `BLASIUS_CI` |
| `release.yml` | publishing a GitHub release | the full tests, the sdist and wheels, the upload to PyPI | `BLASIUS_RELEASE` |
| `release.yml` | by hand | the same without the upload | `BLASIUS_RELEASE` |

`tests.yml` holds the test jobs that both call. They run [CMake presets](DEVELOPMENT.md), so the same
run on your machine is `cmake --workflow --preset <name>`.

## Switch them on or off

```sh
gh variable set BLASIUS_CI --body on --repo mlxd/blasius         # pull requests and merges
gh variable set BLASIUS_RELEASE --body on --repo mlxd/blasius    # releases
gh variable delete BLASIUS_CI --repo mlxd/blasius                # off again
```

While a switch is off, GitHub still lists each run, as skipped. It uses no machine time.

## Before the first release

1. **On PyPI**, add a [pending trusted publisher](https://docs.pypi.org/trusted-publishers/creating-a-project-through-oidc/)
   for the project `blasius`: owner `mlxd`, repository `blasius`, workflow `release.yml`, environment
   `pypi`. PyPI then accepts uploads from that workflow alone, and there is no token to store.
2. **On GitHub**, create the environment `pypi` (Settings, Environments) and add yourself as a required
   reviewer. The upload then waits for your approval.
3. Set `BLASIUS_RELEASE`, start `release.yml` by hand, and read the result:
   `gh workflow run release.yml --repo mlxd/blasius`.
4. Read the project's page as PyPI will show it: `python/PYPI.md` is `README.md` with full links. After a
   change of `README.md`, run `python3 tools/pypi_readme.py`; the test `pypi_readme` fails until then.
5. Go through the [release checks](WHEELS.md#release-checks) that need real hardware.

## Publish a release

Between releases, `main` calls itself the next version with `-dev`: `0.2.0-dev`. pip writes that as
`0.2.0.dev0`, and sorts it after 0.1.0 and before 0.2.0. The library's name already has the new number,
`libblasius.so.0.2`, so a development build is never loaded in place of a release.

1. Remove the mark, and merge: `python3 tools/set_version.py X.Y.Z`. It writes the version in
   `CMakeLists.txt`, in the samples, test projects and pins that repeat it, and on top of `CHANGELOG.md`.
   The test `set_version` fails when one of them disagrees. Read the changelog's section once more here:
   every pull request [added its entry](DEVELOPMENT.md#changelog), and together they are the text of the release.
2. Create the release. Its tag is `v` and the version, and its text is that section. The first command prints
   it, and fails when `CHANGELOG.md` has no section for the version, or an empty one:

   ```sh
   python3 tools/ci/check_release.py notes > /tmp/notes.md &&
       gh release create vX.Y.Z --target main --title "BLASius X.Y.Z" --notes-file /tmp/notes.md --repo mlxd/blasius
   ```

3. Approve the `pypi` environment when the tests and the wheels have passed.
4. Start the next cycle, and merge: `python3 tools/set_version.py X.Y+1.0-dev`. Use a new minor version
   when the ABI may change; while the major version is 0, that is the usual step. This also starts the new
   section in `CHANGELOG.md`.

The upload needs all of these: a tag that matches the version and has no `-dev`, a section with
entries for that version in `CHANGELOG.md`, every test job, the wheel checks on
each platform, and a folder with exactly the sdist and six wheels (`tools/ci/check_release.py`). If
one fails, nothing is uploaded. A file on PyPI can't be replaced, so a mistake there takes a new version.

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
