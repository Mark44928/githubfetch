# Contributing to githubfetch

Thanks for improving `ghfetch`! It is a single-file C11 tool: no C libraries
beyond libc, HTTPS delegated to the `curl` binary, JSON parsed in-tree.

## Ground rules

1. **Keep it dependency-free at the C level.** No external C libraries; only
   libc and pipes to `curl` / `gh auth token`.
2. **Correctness and safety**: validate the token before interpolating it into
   curl commands, never print or store tokens, keep all URLs fixed or built from
   safe API values, and give every fetch a clear failure path.
3. **Config and CLI stay compatible**: new options get defaults in
   `config_defaults()`, config-file keys in `apply_config_line()`, help text in
   `print_help()`, and a test in `tests/smoke.sh`.
4. **Style**: match the surrounding C, compile with
   `-std=c11 -Wall -Wextra -Wpedantic` and zero warnings.

## Getting started

1. Fork and clone the repository.
2. Build: `make` (or `cc -std=c11 -Wall -Wextra -Wpedantic -O2 -o ghfetch src/ghfetch.c`).
3. Run: `./ghfetch` with `GH_TOKEN` / `GITHUB_TOKEN` or `gh auth token`.
4. Verify: `make check` builds and runs the fixture-based smoke suite (uses
   `tests/fakebin/curl`, no network, no real token). Manual smoke: `--plain`,
   `--json`, `--color`, `--config`, `--modules`, `-n`, `--sort`.
5. Keep diffs small; one feature/fix per PR.
