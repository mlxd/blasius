# Workflow

How a change goes from a question to `main`. BLASius was built this way: decisions first, each in writing, then small changes tested against them.

## 1. Know what is decided

Search in this order: the issue, [docs/adr/](../docs/adr/), [GLOSSARY.md](../GLOSSARY.md), the guide for the area in [docs/](../docs/README.md). An ADR is binding. If your change contradicts one, say which and why, and stop until a person answers.

## 2. Settle what is not

A question is undecided when none of those answers it and the answer would change behaviour, the API, the ABI, a dependency or a licence. Do not settle it in code.

1. Explain the problem from the beginning, to a reader who has not followed your work.
2. Give the options with what each one costs, and name the capability each one loses.
3. Recommend one, starting from the simplest that is correct.
4. Wait for the answer, and record it: in the issue, and as an ADR if it is hard to reverse.

One question at a time. For an effort with many open questions, [wayfinder](https://github.com/mattpocock/skills/blob/main/docs/engineering/wayfinder.md) keeps them as a map of tickets. Planning and building stay separate: a decision ticket ends in an answer, not in code.

## 3. Build it

- **One issue, one branch, one worktree.** Other agents may work beside you, so never use a bare `git stash`, and never touch their folders.
- **Test first.** Write the test, see it fail for the right reason, then make it pass. A bug fix starts with a test that shows the bug.
- **Stay in scope.** Another fault you find goes into your report, not into the diff.
- **Edit the source, not the output.** [Generated files](../docs/DEVELOPMENT.md#generated-files) come from `tools/`.
- **Python tests use pytest.** Each test is registered with CTest.
- **Write the changelog entry** in the same pull request ([how](../docs/DEVELOPMENT.md#changelog)).

## 4. Test what you touched

| You changed | Run |
|---|---|
| Documentation only | `ctest --preset default -L "docs\|licensing"` |
| C or C++ | the `default` and `lint` presets |
| Threads, Swap, loading or locking | also `tsan` |
| Memory, pointers or allocators | also `asan`, and `ctest --preset default -L alloc` |
| The Shipped baseline or LAPACK | also `lapack` |
| Packaging or the wheel | also `python` and `wheels` |
| Message text or a setting's name | first search `tests/` for the old text |

If a test fails, find the cause before you change anything. Do not run it again until it passes: a test that fails sometimes is a fault. If it also fails without your change, show that.

## 5. Hand it over

Give the person who asked:

- what changed and why, in a few sentences;
- each acceptance criterion with the command that shows it and its result;
- what failed, was skipped or was not tested, and on which machine it ran;
- which tools wrote what.

A person reads the change, decides whether to open the pull request, and merges it.
