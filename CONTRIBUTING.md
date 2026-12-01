# Contributing to SpanTui

Issues and pull requests are welcome in English or Chinese. Developer docs under `docs/` are in Chinese.

- **Branches**: Branch off `dev` and open PRs against `dev` (squash-merged). `master` only accepts merge PRs from `dev`. No direct or force pushes to `dev` or `master`.
- **Commits & PR titles**: Use [Conventional Commits](https://www.conventionalcommits.org/) (`feat|fix|perf|refactor|docs|test|build|chore(scope): summary`).
- **Setup & build**: Follow [docs/dev.md](docs/dev.md) (Qt 6.12 MinGW, CMake, Ninja). Always build and test via `dev.bat`, not raw `cmake --build`/`ctest`.
- **Architecture & conventions**: Read [docs/architecture.md](docs/architecture.md) and [AGENTS.md](AGENTS.md) (six-layer one-way dependencies, single state ownership, `qsTr()` + `translations/SpanTui_zh_CN.ts`, `WorkspaceDatabaseMigration` for DB schema, strict doc/comment/test minimalism gates).
- **Local checks**:

```cmd
powershell -NoProfile -ExecutionPolicy Bypass -File tools\agent-check.ps1
dev.bat build
dev.bat test -R <affected_test>
```

- Changed C++ lines must match `.clang-format` (`tools\check-format.ps1 -Fix`). Enable hooks with `git config core.hooksPath .githooks`.
- Mention UI changes that require manual visual review; security issues go through [SECURITY.md](SECURITY.md).
- By submitting a pull request you agree to license your contribution under the [MIT License](LICENSE).
