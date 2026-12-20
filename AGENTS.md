# AGENTS.md - githubfetch (ghfetch)

Single-file C11 neofetch-like GitHub account viewer. No C libraries beyond
libc; HTTPS is delegated to the `curl` binary via `popen`, auth is `GH_TOKEN` /
`GITHUB_TOKEN` or `gh auth token`. JSON is parsed by the small tokenizer in
`src/ghfetch.c`; config lives in `~/.config/ghfetch/config`.

Invariants:

- Build with strict warnings: `make` (`-std=c11 -Wall -Wextra -Wpedantic`).
- Gate: `make check` (build + `tests/smoke.sh` against `tests/fakebin/curl`
  fixtures; no network needed).
- Scripts use the Termux shebang and `TMPDIR`-based temp dirs.
- Never print or store tokens; only read them from env or `gh auth token`.
- Tokens passed to curl must stay shell-safe (validated); URLs are fixed or
  built from API-provided login strings.
- Commit style: short imperative subject; `feat:` / `fix:` / `docs:` prefixes.
