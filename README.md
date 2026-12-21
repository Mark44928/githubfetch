# githubfetch (`ghfetch`)

Customizable neofetch-like tool in C that fetches your GitHub account and prints a clean terminal summary: profile, stats, top languages, repositories, and recent activity.

Zero C dependencies. Uses `curl` (or any PATH-compatible curl) for HTTPS and your existing GitHub CLI login (`gh auth token`) or `GH_TOKEN` / `GITHUB_TOKEN`.

![githubfetch (terminal)](docs/screenshot-term.png)

## Build

```sh
make
# or
cc -std=c11 -Wall -Wextra -Wpedantic -O2 -o ghfetch src/ghfetch.c
```

Install:

```sh
make install PREFIX="$PREFIX"
```

Termux: `pkg install curl python3` (python3 only for the test script; not needed at runtime).

## Auth

Order: `GH_TOKEN`, `GITHUB_TOKEN`, then `gh auth token`.

```sh
gh auth login          # or
export GH_TOKEN=ghp_...
```

## Usage

```sh
ghfetch                    # neofetch layout with ASCII art
ghfetch --plain            # no art, no colors
ghfetch --compact          # tight output, fewer repos
ghfetch -n 5 --sort stars  # top 5 repositories by stars
ghfetch --modules header,stats,languages
ghfetch --json             # machine-readable data
ghfetch --config ~/.config/ghfetch/config
```

Options: `--no-art`, `--no-color`, `--color`, `--compact`, `--plain`, `--json`, `-m/--modules`, `-n/--max-repos`, `-s/--sort pushed|stars|forks|name|created`, `-c/--config`, `-h/--help`, `-v/--version`.

## Config

`~/.config/ghfetch/config` (optional, `key=value`, `#` comments):

```config
show_art=true
show_header=true
show_stats=true
show_languages=true
show_repos=true
show_events=true
compact=false
plain=false
color=true
max_repos=10
repos_sort=pushed
accent=36
label=34
value=37
muted=90
# ascii_file=/path/to/your/logo.txt
```

Colors are ANSI codes; `accent` tints the ASCII art and header, `label` the field names, `value` the values, `muted` hints. `NO_COLOR` disables color in terminals unless `--color` is passed.

## Data fetched

- `GET /user`: login, name, bio, company, location, blog, Twitter, join date, followers/following, gists, public repo count
- `GET /user/repos?per_page=100&page=N` (all pages): every repository, stars, forks, open issues, language, pushed/created dates, fork/archive flags, size
- `GET /users/{login}/events?per_page=50`: recent activity summary and latest event
- Aggregated top languages and totals from the fetched repositories

Tests: `make check` builds with strict warnings and runs `tests/smoke.sh` against fake curl fixtures (plain output, JSON, config, modules, colors, art fallback, missing token).
