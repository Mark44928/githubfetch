#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define GHFETCH_VERSION "1.0.0"
#define API_DEFAULT "https://api.github.com"

#define MAX_REPOS_FETCH 1000
#define MAX_EVENTS 100

typedef struct {
    char login[128];
    char name[256];
    char bio[1024];
    char company[256];
    char location[256];
    char blog[256];
    char twitter[128];
    char created_at[64];
    char html_url[256];
    long long public_repos;
    long long public_gists;
    long long followers;
    long long following;
} Profile;

typedef struct {
    char name[160];
    char full_name[256];
    char description[512];
    char language[64];
    char pushed_at[64];
    char created_at[64];
    char html_url[256];
    long long stars;
    long long forks;
    long long open_issues;
    long long size;
    bool fork;
    bool archived;
    bool is_private;
} Repo;

typedef struct {
    char type[64];
    char repo[256];
    char created_at[64];
} Event;

typedef struct {
    bool show_art;
    bool show_header;
    bool show_stats;
    bool show_languages;
    bool show_repos;
    bool show_events;
    bool compact;
    bool plain;
    bool color;
    bool color_set;
    int max_repos;
    char sort[16];
    int accent;
    int label;
    int value;
    int muted;
    char ascii_file[512];
    char config_path[512];
    char json_out;
} Config;

typedef struct {
    int type;
    int start;
    int end;
    int size;
    int parent;
} JTok;

enum { JT_OBJ = 1, JT_ARR, JT_STR, JT_PRIM };

typedef struct {
    JTok *toks;
    int count;
    int cap;
    const char *js;
    size_t len;
    size_t pos;
    int error;
} JParser;

typedef struct {
    char label[160];
    char val[3072];
    int style;
} InfoLine;

typedef struct {
    InfoLine *items;
    int count;
    int cap;
} InfoList;

static void die_oom(void) {
    fprintf(stderr, "ghfetch: out of memory\n");
    exit(1);
}

static void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n);
    if (!q) die_oom();
    return q;
}

static char *xstrdup(const char *s) {
    char *p = strdup(s ? s : "");
    if (!p) die_oom();
    return p;
}

static void trim_newline(char *s) {
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = '\0';
}

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!cap) return;
    if (!src) src = "";
    snprintf(dst, cap, "%s", src);
}

/* ---- minimal JSON tokenizer ------------------------------------------- */

static void jp_add(JParser *p, int type, int start, int end, int parent) {
    if (p->count >= p->cap) {
        p->cap = p->cap ? p->cap * 2 : 256;
        p->toks = xrealloc(p->toks, (size_t)p->cap * sizeof(JTok));
    }
    JTok t = {type, start, end, 0, parent};
    p->toks[p->count++] = t;
}

static void jp_ws(JParser *p) {
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->js[p->pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') p->pos++;
        else break;
    }
}

static void jp_value(JParser *p, int parent, int depth);

static void jp_string(JParser *p, int parent) {
    int start = (int)p->pos;
    p->pos++;
    while (p->pos < p->len) {
        char c = p->js[p->pos];
        if (c == '\\') {
            p->pos += (p->pos + 1 < p->len) ? 2 : 1;
        } else if (c == '"') {
            p->pos++;
            jp_add(p, JT_STR, start + 1, (int)p->pos - 1, parent);
            return;
        } else {
            p->pos++;
        }
    }
    p->error = 1;
}

static void jp_value(JParser *p, int parent, int depth) {
    if (depth > 64 || p->error) { p->error = 1; return; }
    jp_ws(p);
    if (p->pos >= p->len) { p->error = 1; return; }
    char c = p->js[p->pos];
    if (c == '{') {
        int idx = p->count;
        jp_add(p, JT_OBJ, (int)p->pos, (int)p->pos, parent);
        p->pos++;
        jp_ws(p);
        if (p->pos < p->len && p->js[p->pos] == '}') {
            p->pos++;
            p->toks[idx].end = (int)p->pos;
            return;
        }
        int members = 0;
        for (;;) {
            jp_ws(p);
            if (p->pos >= p->len || p->js[p->pos] != '"') { p->error = 1; break; }
            jp_string(p, idx);
            jp_ws(p);
            if (p->pos >= p->len || p->js[p->pos] != ':') { p->error = 1; break; }
            p->pos++;
            jp_value(p, idx, depth + 1);
            members++;
            jp_ws(p);
            if (p->pos < p->len && p->js[p->pos] == ',') { p->pos++; continue; }
            if (p->pos < p->len && p->js[p->pos] == '}') {
                p->pos++;
                p->toks[idx].size = members;
                p->toks[idx].end = (int)p->pos;
                return;
            }
            p->error = 1;
            break;
        }
    } else if (c == '[') {
        int idx = p->count;
        jp_add(p, JT_ARR, (int)p->pos, (int)p->pos, parent);
        p->pos++;
        jp_ws(p);
        if (p->pos < p->len && p->js[p->pos] == ']') {
            p->pos++;
            p->toks[idx].end = (int)p->pos;
            return;
        }
        int members = 0;
        for (;;) {
            jp_value(p, idx, depth + 1);
            members++;
            jp_ws(p);
            if (p->pos < p->len && p->js[p->pos] == ',') { p->pos++; continue; }
            if (p->pos < p->len && p->js[p->pos] == ']') {
                p->pos++;
                p->toks[idx].size = members;
                p->toks[idx].end = (int)p->pos;
                return;
            }
            p->error = 1;
            break;
        }
    } else if (c == '"') {
        jp_string(p, parent);
    } else {
        int start = (int)p->pos;
        while (p->pos < p->len) {
            char ch = p->js[p->pos];
            if (ch == ',' || ch == '}' || ch == ']' || isspace((unsigned char)ch)) break;
            p->pos++;
        }
        if ((int)p->pos == start) { p->error = 1; return; }
        jp_add(p, JT_PRIM, start, (int)p->pos, parent);
    }
}

static bool jparse(const char *js, size_t len, JTok **out, int *n) {
    JParser p;
    memset(&p, 0, sizeof p);
    p.js = js;
    p.len = len;
    jp_value(&p, -1, 0);
    jp_ws(&p);
    if (p.error || p.count == 0 || p.pos != len) {
        free(p.toks);
        return false;
    }
    *out = p.toks;
    *n = p.count;
    return true;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void utf8_put(unsigned cp, char *out, size_t *o, size_t cap) {
    if (cp < 0x80) {
        if (*o + 1 < cap) out[(*o)++] = (char)cp;
    } else if (cp < 0x800) {
        if (*o + 2 < cap) {
            out[(*o)++] = (char)(0xC0 | (cp >> 6));
            out[(*o)++] = (char)(0x80 | (cp & 0x3F));
        }
    } else {
        if (*o + 3 < cap) {
            out[(*o)++] = (char)(0xE0 | (cp >> 12));
            out[(*o)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[(*o)++] = (char)(0x80 | (cp & 0x3F));
        }
    }
}

static void jdecode(const char *js, const JTok *t, char *out, size_t cap) {
    size_t o = 0;
    for (int i = t->start; i < t->end && o + 1 < cap; ++i) {
        char c = js[i];
        if (c != '\\' || i + 1 >= t->end) {
            out[o++] = c;
            continue;
        }
        char e = js[++i];
        switch (e) {
            case 'n': out[o++] = '\n'; break;
            case 'r': out[o++] = '\r'; break;
            case 't': out[o++] = '\t'; break;
            case 'b': out[o++] = '\b'; break;
            case 'f': out[o++] = '\f'; break;
            case '"': out[o++] = '"'; break;
            case '\\': out[o++] = '\\'; break;
            case '/': out[o++] = '/'; break;
            case 'u': {
                int v = 0, ok = 1;
                if (i + 4 >= t->end) { ok = 0; }
                else {
                    for (int k = 0; k < 4; ++k) {
                        int h = hexval(js[i + 1 + k]);
                        if (h < 0) { ok = 0; break; }
                        v = (v << 4) | h;
                    }
                }
                if (ok) {
                    i += 4;
                    utf8_put((unsigned)v, out, &o, cap);
                } else {
                    out[o++] = 'u';
                }
                break;
            }
            default: out[o++] = e; break;
        }
    }
    out[o] = '\0';
}

static int jfind(const char *js, const JTok *toks, int n, int obj, const char *key) {
    for (int i = 0; i < n; ++i) {
        if (toks[i].parent != obj || toks[i].type != JT_STR) continue;
        size_t len = (size_t)(toks[i].end - toks[i].start);
        if (len == strlen(key) && strncmp(js + toks[i].start, key, len) == 0) return i;
    }
    return -1;
}

static const char *jstr(const char *js, const JTok *toks, int n, int obj, const char *key,
                        char *out, size_t cap) {
    int ti = jfind(js, toks, n, obj, key);
    out[0] = '\0';
    if (ti < 0 || toks[ti].type != JT_STR) return out;
    int vi = ti + 1;
    if (vi >= n || toks[vi].parent != obj) return out;
    if (toks[vi].type == JT_STR) {
        jdecode(js, &toks[vi], out, cap);
    } else if (toks[vi].type == JT_PRIM) {
        int len = toks[vi].end - toks[vi].start;
        if (len == 4 && strncmp(js + toks[vi].start, "null", 4) == 0) return out;
        if (len > (int)cap - 1) len = (int)cap - 1;
        memcpy(out, js + toks[vi].start, (size_t)len);
        out[len] = '\0';
    }
    return out;
}

static long long jnum(const char *js, const JTok *toks, int n, int obj, const char *key) {
    int ti = jfind(js, toks, n, obj, key);
    if (ti < 0 || ti + 1 >= n) return 0;
    const JTok *v = &toks[ti + 1];
    if (v->parent != obj || v->type != JT_PRIM) return 0;
    char tmp[64];
    int len = v->end - v->start;
    if (len <= 0 || len >= (int)sizeof tmp) return 0;
    memcpy(tmp, js + v->start, (size_t)len);
    tmp[len] = '\0';
    return strtoll(tmp, NULL, 10);
}

static bool jbool(const char *js, const JTok *toks, int n, int obj, const char *key) {
    int ti = jfind(js, toks, n, obj, key);
    if (ti < 0 || ti + 1 >= n) return false;
    const JTok *v = &toks[ti + 1];
    if (v->parent != obj || v->type != JT_PRIM) return false;
    return (v->end - v->start == 4) && strncmp(js + v->start, "true", 4) == 0;
}

/* ---- process helpers -------------------------------------------------- */

static char *read_stream(FILE *f, int *status_out) {
    size_t cap = 8192, len = 0;
    char *buf = malloc(cap);
    if (!buf) die_oom();
    for (;;) {
        if (len + 4096 + 1 > cap) {
            cap *= 2;
            buf = xrealloc(buf, cap);
        }
        size_t n = fread(buf + len, 1, 4096, f);
        len += n;
        if (n < 4096) break;
    }
    buf[len] = '\0';
    if (status_out) {
        int rc = pclose(f);
        if (rc == -1) *status_out = -1;
        else if (WIFEXITED(rc)) *status_out = WEXITSTATUS(rc);
        else *status_out = 1;
    }
    return buf;
}

static char *trimmed_capture(const char *cmd, int *rc) {
    FILE *p = popen(cmd, "r");
    if (!p) { if (rc) *rc = 1; return NULL; }
    char *out = read_stream(p, rc);
    return out;
}

static char *find_token(void) {
    const char *envs[] = {"GH_TOKEN", "GITHUB_TOKEN"};
    for (int i = 0; i < 2; ++i) {
        const char *v = getenv(envs[i]);
        if (v && *v) {
            char *tok = xstrdup(v);
            trim_newline(tok);
            return tok;
        }
    }
    int rc = 1;
    char *out = trimmed_capture("gh auth token 2>/dev/null", &rc);
    if (out && rc == 0) {
        trim_newline(out);
        if (*out) return out;
    }
    free(out);
    return NULL;
}

static bool token_safe(const char *tok) {
    if (!*tok) return false;
    for (const char *p = tok; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if (!(isalnum(c) || c == '_' || c == '-' || c == '.')) return false;
    }
    return true;
}

static char *api_get_dyn(const char *base, const char *path, const char *token) {
    size_t cap = strlen(base) + strlen(path) + strlen(token ? token : "") + 512;
    char *cmd = malloc(cap);
    if (!cmd) die_oom();
    if (token) {
        snprintf(cmd, cap,
                 "curl -fsSL --max-time 25 -H 'Accept: application/vnd.github+json' "
                 "-H 'X-GitHub-Api-Version: 2022-11-28' -H 'User-Agent: ghfetch/%s' "
                 "-H 'Authorization: Bearer %s' '%s%s' 2>/dev/null",
                 GHFETCH_VERSION, token, base, path);
    } else {
        snprintf(cmd, cap,
                 "curl -fsSL --max-time 25 -H 'Accept: application/vnd.github+json' "
                 "-H 'X-GitHub-Api-Version: 2022-11-28' -H 'User-Agent: ghfetch/%s' '%s%s' 2>/dev/null",
                 GHFETCH_VERSION, base, path);
    }
    FILE *p = popen(cmd, "r");
    free(cmd);
    if (!p) return NULL;
    int rc = 0;
    char *out = read_stream(p, &rc);
    if (rc != 0) {
        free(out);
        return NULL;
    }
    return out;
}

/* ---- config & options ------------------------------------------------- */

static void config_defaults(Config *c) {
    memset(c, 0, sizeof *c);
    c->show_art = true;
    c->show_header = true;
    c->show_stats = true;
    c->show_languages = true;
    c->show_repos = true;
    c->show_events = true;
    c->compact = false;
    c->plain = false;
    c->color = true;
    c->color_set = false;
    c->max_repos = 10;
    copy_str(c->sort, sizeof c->sort, "pushed");
    c->accent = 36;
    c->label = 34;
    c->value = 37;
    c->muted = 90;
    c->ascii_file[0] = '\0';
    c->config_path[0] = '\0';
}

static bool parse_bool(const char *v) {
    return !strcmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcasecmp(v, "on");
}

static void apply_config_line(Config *c, char *line) {
    char *hash = strchr(line, '#');
    if (hash) *hash = '\0';
    trim_newline(line);
    char *eq = strchr(line, '=');
    if (!eq) return;
    *eq = '\0';
    char *k = line, *v = eq + 1;
    while (*k == ' ' || *k == '\t') k++;
    char *ke = k + strlen(k);
    while (ke > k && isspace((unsigned char)ke[-1])) *--ke = '\0';
    while (*v == ' ' || *v == '\t') v++;
    char *ve = v + strlen(v);
    while (ve > v && isspace((unsigned char)ve[-1])) *--ve = '\0';
    if (!strcmp(k, "show_art")) c->show_art = parse_bool(v);
    else if (!strcmp(k, "show_header")) c->show_header = parse_bool(v);
    else if (!strcmp(k, "show_stats")) c->show_stats = parse_bool(v);
    else if (!strcmp(k, "show_languages")) c->show_languages = parse_bool(v);
    else if (!strcmp(k, "show_repos")) c->show_repos = parse_bool(v);
    else if (!strcmp(k, "show_events")) c->show_events = parse_bool(v);
    else if (!strcmp(k, "compact")) c->compact = parse_bool(v);
    else if (!strcmp(k, "plain")) c->plain = parse_bool(v);
    else if (!strcmp(k, "color")) { c->color = parse_bool(v); c->color_set = true; }
    else if (!strcmp(k, "max_repos")) {
        int n = atoi(v);
        if (n >= 0 && n <= 100) c->max_repos = n;
    } else if (!strcmp(k, "repos_sort") || !strcmp(k, "sort")) {
        if (!strcmp(v, "stars") || !strcmp(v, "pushed") || !strcmp(v, "name") || !strcmp(v, "created") || !strcmp(v, "forks"))
            copy_str(c->sort, sizeof c->sort, v);
    } else if (!strcmp(k, "accent")) c->accent = atoi(v);
    else if (!strcmp(k, "label")) c->label = atoi(v);
    else if (!strcmp(k, "value")) c->value = atoi(v);
    else if (!strcmp(k, "muted")) c->muted = atoi(v);
    else if (!strcmp(k, "ascii_file")) copy_str(c->ascii_file, sizeof c->ascii_file, v);
}

static void load_config_file(Config *c, const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[1024];
    while (fgets(line, sizeof line, f)) apply_config_line(c, line);
    fclose(f);
}

static void set_modules(Config *c, const char *list) {
    c->show_header = c->show_stats = c->show_languages = c->show_repos = c->show_events = false;
    char buf[256];
    copy_str(buf, sizeof buf, list);
    char *save = NULL;
    for (char *tok = strtok_r(buf, ", ", &save); tok; tok = strtok_r(NULL, ", ", &save)) {
        if (!strcmp(tok, "header")) c->show_header = true;
        else if (!strcmp(tok, "stats")) c->show_stats = true;
        else if (!strcmp(tok, "languages") || !strcmp(tok, "langs")) c->show_languages = true;
        else if (!strcmp(tok, "repos")) c->show_repos = true;
        else if (!strcmp(tok, "events") || !strcmp(tok, "activity")) c->show_events = true;
    }
}

static void print_help(void) {
    printf("ghfetch %s - customizable neofetch-like GitHub account viewer\n\n", GHFETCH_VERSION);
    printf("Usage: ghfetch [options]\n\n");
    printf("Auth: GH_TOKEN, GITHUB_TOKEN, or the token printed by 'gh auth token'.\n\n");
    printf("Options:\n");
    printf("  -c, --config PATH   config file (default ~/.config/ghfetch/config)\n");
    printf("  -m, --modules LIST  comma list: header,stats,languages,repos,events\n");
    printf("  -n, --max-repos N   repositories shown (default 10)\n");
    printf("  -s, --sort KEY      pushed | stars | forks | name | created\n");
    printf("      --no-art        hide the ASCII art\n");
    printf("      --no-color      disable ANSI colors\n");
    printf("      --color         force ANSI colors\n");
    printf("      --compact       compact layout without art\n");
    printf("      --plain         plain text, no art/colors\n");
    printf("      --json          print raw data as JSON\n");
    printf("  -h, --help          show this help\n");
    printf("  -v, --version       print version\n\n");
    printf("Config keys: show_art, show_header, show_stats, show_languages, show_repos,\n");
    printf("  show_events, compact, plain, color, max_repos, repos_sort, accent, label,\n");
    printf("  value, muted (ANSI codes), ascii_file.\n");
}

/* ---- data loading ----------------------------------------------------- */

static bool load_profile(const char *base, const char *token, Profile *p) {
    char *json = api_get_dyn(base, "/user", token);
    if (!json) return false;
    JTok *toks = NULL;
    int n = 0;
    if (!jparse(json, strlen(json), &toks, &n) || toks[0].type != JT_OBJ) {
        free(toks);
        free(json);
        return false;
    }
    memset(p, 0, sizeof *p);
    jstr(json, toks, n, 0, "login", p->login, sizeof p->login);
    jstr(json, toks, n, 0, "name", p->name, sizeof p->name);
    jstr(json, toks, n, 0, "bio", p->bio, sizeof p->bio);
    jstr(json, toks, n, 0, "company", p->company, sizeof p->company);
    jstr(json, toks, n, 0, "location", p->location, sizeof p->location);
    jstr(json, toks, n, 0, "blog", p->blog, sizeof p->blog);
    jstr(json, toks, n, 0, "twitter_username", p->twitter, sizeof p->twitter);
    jstr(json, toks, n, 0, "created_at", p->created_at, sizeof p->created_at);
    jstr(json, toks, n, 0, "html_url", p->html_url, sizeof p->html_url);
    p->public_repos = jnum(json, toks, n, 0, "public_repos");
    p->public_gists = jnum(json, toks, n, 0, "public_gists");
    p->followers = jnum(json, toks, n, 0, "followers");
    p->following = jnum(json, toks, n, 0, "following");
    free(toks);
    free(json);
    return p->login[0] != '\0';
}

static void parse_repo_page(const char *json, Repo **repos, int *count, int *cap) {
    JTok *toks = NULL;
    int n = 0;
    if (!jparse(json, strlen(json), &toks, &n) || toks[0].type != JT_ARR) {
        free(toks);
        return;
    }
    for (int i = 0; i < n; ++i) {
        if (toks[i].type != JT_OBJ || toks[i].parent != 0) continue;
        if (*count >= MAX_REPOS_FETCH) break;
        if (*count >= *cap) {
            *cap = *cap ? *cap * 2 : 64;
            *repos = xrealloc(*repos, (size_t)*cap * sizeof(Repo));
        }
        Repo *r = &(*repos)[*count];
        memset(r, 0, sizeof *r);
        jstr(json, toks, n, i, "name", r->name, sizeof r->name);
        jstr(json, toks, n, i, "full_name", r->full_name, sizeof r->full_name);
        jstr(json, toks, n, i, "description", r->description, sizeof r->description);
        jstr(json, toks, n, i, "language", r->language, sizeof r->language);
        jstr(json, toks, n, i, "pushed_at", r->pushed_at, sizeof r->pushed_at);
        jstr(json, toks, n, i, "created_at", r->created_at, sizeof r->created_at);
        jstr(json, toks, n, i, "html_url", r->html_url, sizeof r->html_url);
        r->stars = jnum(json, toks, n, i, "stargazers_count");
        r->forks = jnum(json, toks, n, i, "forks_count");
        r->open_issues = jnum(json, toks, n, i, "open_issues_count");
        r->size = jnum(json, toks, n, i, "size");
        r->fork = jbool(json, toks, n, i, "fork");
        r->archived = jbool(json, toks, n, i, "archived");
        r->is_private = jbool(json, toks, n, i, "private");
        (*count)++;
    }
    free(toks);
}

static int load_repos(const char *base, const char *token, Repo **out) {
    Repo *repos = NULL;
    int count = 0, cap = 0;
    for (int page = 1; page <= 10; ++page) {
        char path[256];
        snprintf(path, sizeof path,
                 "/user/repos?per_page=100&page=%d&sort=updated&affiliation=owner,collaborator,organization_member",
                 page);
        char *json = api_get_dyn(base, path, token);
        if (!json) break;
        int before = count;
        parse_repo_page(json, &repos, &count, &cap);
        free(json);
        if (count - before < 100) break;
    }
    *out = repos;
    return count;
}

static int load_events(const char *base, const char *token, const char *login, Event *events, int max) {
    char path[256];
    snprintf(path, sizeof path, "/users/%s/events?per_page=50", login);
    char *json = api_get_dyn(base, path, token);
    if (!json) return 0;
    JTok *toks = NULL;
    int n = 0;
    if (!jparse(json, strlen(json), &toks, &n) || toks[0].type != JT_ARR) {
        free(toks);
        free(json);
        return 0;
    }
    int count = 0;
    for (int i = 0; i < n && count < max; ++i) {
        if (toks[i].type != JT_OBJ || toks[i].parent != 0) continue;
        Event *e = &events[count];
        memset(e, 0, sizeof *e);
        jstr(json, toks, n, i, "type", e->type, sizeof e->type);
        jstr(json, toks, n, i, "created_at", e->created_at, sizeof e->created_at);
        int repoIdx = jfind(json, toks, n, i, "repo");
        if (repoIdx >= 0 && repoIdx + 1 < n) {
            int rv = repoIdx + 1;
            if (toks[rv].type == JT_OBJ && toks[rv].parent == i) {
                jstr(json, toks, n, rv, "name", e->repo, sizeof e->repo);
            }
        }
        count++;
    }
    free(toks);
    free(json);
    return count;
}

/* ---- sorting & helpers ------------------------------------------------ */

static int g_sort_mode = 0;

static int cmp_repo(const void *a, const void *b) {
    const Repo *ra = a, *rb = b;
    if (g_sort_mode == 0) {
        int c = strcmp(rb->pushed_at, ra->pushed_at);
        return c ? c : strcmp(ra->name, rb->name);
    }
    if (g_sort_mode == 1) {
        if (rb->stars != ra->stars) return rb->stars > ra->stars ? 1 : -1;
        return strcmp(ra->name, rb->name);
    }
    if (g_sort_mode == 2) {
        if (rb->forks != ra->forks) return rb->forks > ra->forks ? 1 : -1;
        return strcmp(ra->name, rb->name);
    }
    if (g_sort_mode == 3) return strcmp(ra->name, rb->name);
    return strcmp(ra->created_at, rb->created_at);
}

static void date_part(const char *ts, char *out, size_t cap) {
    if (!ts || strlen(ts) < 10) { copy_str(out, cap, "?"); return; }
    size_t n = 10;
    if (n >= cap) n = cap - 1;
    memcpy(out, ts, n);
    out[n] = '\0';
}

static long long days_from_civil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097LL + (long long)doe - 719468LL;
}

static long long parse_days(const char *ts) {
    int y = 0, m = 0, d = 0;
    if (sscanf(ts, "%d-%d-%d", &y, &m, &d) != 3) return 0;
    return days_from_civil(y, (unsigned)m, (unsigned)d);
}

static void human_size(long long kb, char *out, size_t cap) {
    if (kb < 1024) snprintf(out, cap, "%lld KB", kb);
    else if (kb < 1024 * 1024) snprintf(out, cap, "%.1f MB", (double)kb / 1024.0);
    else snprintf(out, cap, "%.2f GB", (double)kb / (1024.0 * 1024.0));
}

static void json_escape(FILE *f, const char *s) {
    fputc('"', f);
    for (; s && *s; ++s) {
        unsigned char c = (unsigned char)*s;
        switch (c) {
            case '"': fputs("\\\"", f); break;
            case '\\': fputs("\\\\", f); break;
            case '\n': fputs("\\n", f); break;
            case '\r': fputs("\\r", f); break;
            case '\t': fputs("\\t", f); break;
            default:
                if (c < 0x20) fprintf(f, "\\u%04x", c);
                else fputc(c, f);
        }
    }
    fputc('"', f);
}

/* ---- info list -------------------------------------------------------- */

static void info_add(InfoList *l, const char *label, const char *val, int style) {
    if (l->count >= l->cap) {
        l->cap = l->cap ? l->cap * 2 : 64;
        l->items = xrealloc(l->items, (size_t)l->cap * sizeof(InfoLine));
    }
    InfoLine *it = &l->items[l->count++];
    copy_str(it->label, sizeof it->label, label);
    copy_str(it->val, sizeof it->val, val);
    for (char *p = it->val; *p; ++p)
        if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    it->style = style;
}

static void color_wrap(FILE *f, bool enabled, int code, int bold, const char *s) {
    if (enabled) fprintf(f, "\x1b[%d;%dm%s\x1b[0m", bold ? 1 : 0, code, s);
    else fputs(s, f);
}

static const char *default_art(int line) {
    static const char *art[] = {
        "    .--.      ",
        "   |o_o |     ",
        "   |:_/ |     ",
        "  //   \\ \\    ",
        " (|     | )   ",
        "/'\\_   _/`\\  ",
        "\\___)=(___/  ",
        NULL
    };
    return art[line];
}

static char *load_ascii_file(const char *path, int *lines_out) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    char *data = read_stream(f, NULL);
    int lines = 0;
    for (char *p = data; *p; ++p) if (*p == '\n') lines++;
    if (*data && data[strlen(data) - 1] != '\n') lines++;
    *lines_out = lines;
    return data;
}

static char *nth_line(char *data, int n) {
    if (!data) return NULL;
    char *p = data;
    int cur = 0;
    while (*p) {
        if (cur == n) return p;
        char *nl = strchr(p, '\n');
        if (!nl) return NULL;
        p = nl + 1;
        cur++;
    }
    return NULL;
}

/* ---- main ------------------------------------------------------------- */

int main(int argc, char **argv) {
    Config cfg;
    config_defaults(&cfg);

    const char *home = getenv("HOME");
    char home_cfg[512] = "";
    if (home && *home) {
        snprintf(home_cfg, sizeof home_cfg, "%s/.config/ghfetch/config", home);
        load_config_file(&cfg, home_cfg);
    }
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) { print_help(); return 0; }
        else if (!strcmp(argv[i], "-v") || !strcmp(argv[i], "--version")) { printf("ghfetch %s\n", GHFETCH_VERSION); return 0; }
        else if (!strcmp(argv[i], "--no-art")) cfg.show_art = false;
        else if (!strcmp(argv[i], "--no-color")) { cfg.color = false; cfg.color_set = true; }
        else if (!strcmp(argv[i], "--color")) { cfg.color = true; cfg.color_set = true; }
        else if (!strcmp(argv[i], "--compact")) cfg.compact = true;
        else if (!strcmp(argv[i], "--plain")) { cfg.plain = true; cfg.compact = true; cfg.color = false; cfg.color_set = true; cfg.show_art = false; }
        else if (!strcmp(argv[i], "--json")) cfg.json_out = true;
        else if ((!strcmp(argv[i], "-c") || !strcmp(argv[i], "--config")) && i + 1 < argc) {
            const char *path = argv[++i];
            config_defaults(&cfg);
            copy_str(cfg.config_path, sizeof cfg.config_path, path);
            load_config_file(&cfg, cfg.config_path);
        } else if ((!strcmp(argv[i], "-m") || !strcmp(argv[i], "--modules")) && i + 1 < argc) {
            set_modules(&cfg, argv[++i]);
        } else if ((!strcmp(argv[i], "-n") || !strcmp(argv[i], "--max-repos")) && i + 1 < argc) {
            int n = atoi(argv[++i]);
            if (n >= 0 && n <= 100) cfg.max_repos = n;
        } else if ((!strcmp(argv[i], "-s") || !strcmp(argv[i], "--sort")) && i + 1 < argc) {
            const char *v = argv[++i];
            if (!strcmp(v, "stars") || !strcmp(v, "pushed") || !strcmp(v, "name") || !strcmp(v, "created") || !strcmp(v, "forks"))
                copy_str(cfg.sort, sizeof cfg.sort, v);
        } else {
            fprintf(stderr, "ghfetch: unknown option '%s' (try --help)\n", argv[i]);
            return 2;
        }
    }

    if (!cfg.color_set) {
        const char *no_color = getenv("NO_COLOR");
        cfg.color = isatty(STDOUT_FILENO) && !(no_color && *no_color);
    }

    char *token = find_token();
    if (!token) {
        fprintf(stderr, "ghfetch: no GitHub token found.\n"
                        "Run 'gh auth login', or set GH_TOKEN / GITHUB_TOKEN.\n");
        return 1;
    }
    if (!token_safe(token)) {
        fprintf(stderr, "ghfetch: token contains unexpected characters\n");
        free(token);
        return 1;
    }
    const char *base = getenv("GHFETCH_API");
    if (!base || !*base) base = API_DEFAULT;

    Profile prof;
    if (!load_profile(base, token, &prof)) {
        fprintf(stderr, "ghfetch: could not fetch GitHub profile (check token/network and curl)\n");
        free(token);
        return 1;
    }

    Repo *repos = NULL;
    int repo_count = load_repos(base, token, &repos);
    Event events[MAX_EVENTS];
    int event_count = load_events(base, token, prof.login, events, MAX_EVENTS);
    free(token);

    long long total_stars = 0, total_forks = 0, total_issues = 0, total_size = 0;
    int own_repos = 0, fork_repos = 0, archived = 0;
    for (int i = 0; i < repo_count; ++i) {
        total_stars += repos[i].stars;
        total_forks += repos[i].forks;
        total_issues += repos[i].open_issues;
        total_size += repos[i].size;
        if (repos[i].fork) fork_repos++; else own_repos++;
        if (repos[i].archived) archived++;
    }

    typedef struct { char name[64]; int count; long long stars; } LangStat;
    LangStat langs[64];
    int lang_count = 0;
    for (int i = 0; i < repo_count; ++i) {
        if (!repos[i].language[0]) continue;
        int found = -1;
        for (int j = 0; j < lang_count; ++j)
            if (!strcmp(langs[j].name, repos[i].language)) { found = j; break; }
        if (found < 0) {
            if (lang_count >= 64) continue;
            found = lang_count++;
            copy_str(langs[found].name, sizeof langs[found].name, repos[i].language);
            langs[found].count = 0;
            langs[found].stars = 0;
        }
        langs[found].count++;
        langs[found].stars += repos[i].stars;
    }
    for (int i = 0; i < lang_count; ++i)
        for (int j = i + 1; j < lang_count; ++j)
            if (langs[j].count > langs[i].count ||
                (langs[j].count == langs[i].count && langs[j].stars > langs[i].stars)) {
                LangStat t = langs[i];
                langs[i] = langs[j];
                langs[j] = t;
            }

    if (!strcmp(cfg.sort, "pushed")) g_sort_mode = 0;
    else if (!strcmp(cfg.sort, "stars")) g_sort_mode = 1;
    else if (!strcmp(cfg.sort, "forks")) g_sort_mode = 2;
    else if (!strcmp(cfg.sort, "name")) g_sort_mode = 3;
    else g_sort_mode = 4;
    qsort(repos, (size_t)repo_count, sizeof(Repo), cmp_repo);

    if (cfg.json_out) {
        printf("{\"profile\":{");
        printf("\"login\":"); json_escape(stdout, prof.login);
        printf(",\"name\":"); json_escape(stdout, prof.name);
        printf(",\"bio\":"); json_escape(stdout, prof.bio);
        printf(",\"company\":"); json_escape(stdout, prof.company);
        printf(",\"location\":"); json_escape(stdout, prof.location);
        printf(",\"blog\":"); json_escape(stdout, prof.blog);
        printf(",\"twitter\":"); json_escape(stdout, prof.twitter);
        printf(",\"created_at\":"); json_escape(stdout, prof.created_at);
        printf(",\"url\":"); json_escape(stdout, prof.html_url);
        printf("},\"stats\":{\"public_repos\":%lld,\"fetched_repos\":%d,\"stars\":%lld,\"forks\":%lld,"
               "\"open_issues\":%lld,\"size_kb\":%lld,\"followers\":%lld,\"following\":%lld,"
               "\"gists\":%lld,\"own_repos\":%d,\"fork_repos\":%d,\"archived\":%d},",
               prof.public_repos, repo_count, total_stars, total_forks, total_issues, total_size,
               prof.followers, prof.following, prof.public_gists, own_repos, fork_repos, archived);
        printf("\"languages\":[");
        for (int i = 0; i < lang_count && i < 12; ++i) {
            if (i) putchar(',');
            printf("{\"name\":"); json_escape(stdout, langs[i].name);
            printf(",\"repos\":%d,\"stars\":%lld}", langs[i].count, langs[i].stars);
        }
        printf("],\"repos\":[");
        for (int i = 0; i < repo_count && i < cfg.max_repos; ++i) {
            if (i) putchar(',');
            printf("{\"name\":"); json_escape(stdout, repos[i].name);
            printf(",\"description\":"); json_escape(stdout, repos[i].description);
            printf(",\"language\":"); json_escape(stdout, repos[i].language);
            printf(",\"stars\":%lld,\"forks\":%lld,\"fork\":%s,\"archived\":%s,\"pushed_at\":",
                   repos[i].stars, repos[i].forks, repos[i].fork ? "true" : "false",
                   repos[i].archived ? "true" : "false");
            json_escape(stdout, repos[i].pushed_at);
            printf("}");
        }
        printf("],\"events\":[");
        for (int i = 0; i < event_count && i < 5; ++i) {
            if (i) putchar(',');
            printf("{\"type\":"); json_escape(stdout, events[i].type);
            printf(",\"repo\":"); json_escape(stdout, events[i].repo);
            printf(",\"created_at\":"); json_escape(stdout, events[i].created_at);
            printf("}");
        }
        printf("]}\n");
        free(repos);
        return 0;
    }

    InfoList info;
    memset(&info, 0, sizeof info);
    char buf[3072], buf2[512];

    if (cfg.show_header) {
        snprintf(buf, sizeof buf, "%s@github", prof.login);
        info_add(&info, "", buf, 1);
        info_add(&info, "", "-------------------", 2);
    }
    if (cfg.show_stats) {
        if (prof.name[0]) info_add(&info, "Name", prof.name, 0);
        if (prof.bio[0]) info_add(&info, "Bio", prof.bio, 0);
        if (prof.company[0]) info_add(&info, "Company", prof.company, 0);
        if (prof.location[0]) info_add(&info, "Location", prof.location, 0);
        if (prof.blog[0]) info_add(&info, "Blog", prof.blog, 0);
        if (prof.twitter[0]) { snprintf(buf, sizeof buf, "@%s", prof.twitter); info_add(&info, "Twitter", buf, 0); }
        if (prof.created_at[0]) {
            char dp[16];
            date_part(prof.created_at, dp, sizeof dp);
            long long days = parse_days(prof.created_at);
            long long now_days = (long long)(time(NULL) / 86400);
            long long age = days > 0 && now_days > days ? now_days - days : 0;
            snprintf(buf, sizeof buf, "%s (%lld years, %lld days)", dp, age / 365, age % 365);
            info_add(&info, "Joined", buf, 0);
        }
        snprintf(buf, sizeof buf, "%lld public (%d fetched: %d own, %d forks, %d archived)",
                 prof.public_repos, repo_count, own_repos, fork_repos, archived);
        info_add(&info, "Repos", buf, 0);
        snprintf(buf, sizeof buf, "%lld stars  |  %lld forks  |  %lld open issues",
                 total_stars, total_forks, total_issues);
        info_add(&info, "Code", buf, 0);
        snprintf(buf, sizeof buf, "%lld followers  |  %lld following  |  %lld gists",
                 prof.followers, prof.following, prof.public_gists);
        info_add(&info, "Social", buf, 0);
        human_size(total_size, buf2, sizeof buf2);
        snprintf(buf, sizeof buf, "%s across %d fetched repos", buf2, repo_count);
        info_add(&info, "Size", buf, 0);
    }
    if (cfg.show_languages) {
        if (lang_count == 0) {
            info_add(&info, "Languages", "none", 2);
        } else {
            buf[0] = '\0';
            for (int i = 0; i < lang_count && i < 5; ++i) {
                char part[128];
                snprintf(part, sizeof part, "%s%s (%d, %.0f%%)", i ? "  |  " : "",
                         langs[i].name, langs[i].count,
                         repo_count ? 100.0 * langs[i].count / repo_count : 0.0);
                if (strlen(buf) + strlen(part) + 1 < sizeof buf) strcat(buf, part);
            }
            info_add(&info, "Languages", buf, 0);
        }
    }
    if (cfg.show_repos) {
        int limit = cfg.compact ? (cfg.max_repos < 5 ? cfg.max_repos : 5) : cfg.max_repos;
        for (int i = 0; i < repo_count && i < limit; ++i) {
            char meta[512];
            char dp[16];
            date_part(repos[i].pushed_at, dp, sizeof dp);
            char desc[80];
            copy_str(desc, sizeof desc, repos[i].description);
            trim_newline(desc);
            if (strlen(desc) > 55) {
                desc[52] = '.'; desc[53] = '.'; desc[54] = '.'; desc[55] = '\0';
            }
            snprintf(meta, sizeof meta, "%lld stars  %lld forks  %s  %s%s%s",
                     repos[i].stars, repos[i].forks,
                     repos[i].language[0] ? repos[i].language : "no-lang",
                     dp,
                     desc[0] ? "  -  " : "", desc);
            char label[160];
            snprintf(label, sizeof label, "%s%s", repos[i].fork ? "^" : "", repos[i].name);
            info_add(&info, label, meta, 0);
        }
        if (cfg.max_repos == 0 || repo_count == 0)
            info_add(&info, "Repos", repo_count == 0 ? "no repositories" : "hidden (max_repos=0)", 2);
    }
    if (cfg.show_events) {
        if (event_count == 0) {
            info_add(&info, "Activity", "no recent public events", 2);
        } else {
            char types[16][64];
            int counts[16];
            int tcount = 0;
            for (int i = 0; i < event_count; ++i) {
                int found = -1;
                for (int j = 0; j < tcount; ++j)
                    if (!strcmp(types[j], events[i].type)) { found = j; break; }
                if (found < 0 && tcount < 16) {
                    found = tcount++;
                    copy_str(types[found], sizeof types[found], events[i].type);
                    counts[found] = 0;
                }
                if (found >= 0) counts[found]++;
            }
            for (int i = 0; i < tcount; ++i)
                for (int j = i + 1; j < tcount; ++j)
                    if (counts[j] > counts[i]) {
                        int tc = counts[i]; counts[i] = counts[j]; counts[j] = tc;
                        char tn[64];
                        copy_str(tn, sizeof tn, types[i]);
                        copy_str(types[i], sizeof types[i], types[j]);
                        copy_str(types[j], sizeof types[j], tn);
                    }
            buf[0] = '\0';
            for (int i = 0; i < tcount && i < 4; ++i) {
                char part[96];
                snprintf(part, sizeof part, "%s%s x%d", i ? "  |  " : "", types[i], counts[i]);
                if (strlen(buf) + strlen(part) + 1 < sizeof buf) strcat(buf, part);
            }
            info_add(&info, "Activity", buf, 0);
            char dp[16];
            date_part(events[0].created_at, dp, sizeof dp);
            snprintf(buf, sizeof buf, "%s on %s (%s)", events[0].type,
                     events[0].repo[0] ? events[0].repo : "?", dp);
            info_add(&info, "Latest", buf, 0);
        }
    }

    int width = 80;
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) width = ws.ws_col;

    char *art_data = NULL;
    int art_lines = 0;
    if (cfg.show_art && !cfg.compact && !cfg.plain) {
        if (cfg.ascii_file[0]) art_data = load_ascii_file(cfg.ascii_file, &art_lines);
        if (!cfg.plain) {
            int maxw = 0;
            for (int i = 0; art_data ? i < art_lines : default_art(i) != NULL; ++i) {
                char *line = art_data ? nth_line(art_data, i) : (char *)default_art(i);
                if (!line) break;
                size_t l = strcspn(line, "\n");
                if ((int)l > maxw) maxw = (int)l;
            }
            if (maxw < 1) maxw = 16;
            int total_art = art_lines;
            if (!art_data) {
                total_art = 0;
                while (default_art(total_art)) total_art++;
            }
            if (total_art + maxw + 4 <= width) {
                for (int i = 0; i < total_art || i < info.count; ++i) {
                    char aline[256] = "";
                    if (i < total_art) {
                        char *line = art_data ? nth_line(art_data, i) : (char *)default_art(i);
                        if (line) copy_str(aline, sizeof aline, line);
                        trim_newline(aline);
                    }
                    if (cfg.color) {
                        printf("\x1b[%dm%-*s\x1b[0m  ", cfg.accent, maxw, aline);
                    } else {
                        printf("%-*s  ", maxw, aline);
                    }
                    if (i < info.count) {
                        InfoLine *it = &info.items[i];
                        if (it->style == 1) {
                            color_wrap(stdout, cfg.color, cfg.accent, 1, it->val);
                        } else if (it->style == 2) {
                            color_wrap(stdout, cfg.color, cfg.muted, 0, it->val);
                        } else if (it->label[0]) {
                            if (cfg.color) printf("\x1b[1;%dm%-12s\x1b[0m ", cfg.label, it->label);
                            else printf("%-12s ", it->label);
                            color_wrap(stdout, cfg.color, cfg.value, 0, it->val);
                        } else {
                            color_wrap(stdout, cfg.color, cfg.value, 0, it->val);
                        }
                    }
                    putchar('\n');
                }
                free(art_data);
                free(info.items);
                free(repos);
                return 0;
            }
            free(art_data);
            art_data = NULL;
        }
    }
    free(art_data);

    for (int i = 0; i < info.count; ++i) {
        InfoLine *it = &info.items[i];
        if (it->style == 1) {
            color_wrap(stdout, cfg.color, cfg.accent, 1, it->val);
        } else if (it->style == 2) {
            color_wrap(stdout, cfg.color, cfg.muted, 0, it->val);
        } else if (it->label[0]) {
            if (cfg.color) printf("\x1b[1;%dm%-12s\x1b[0m ", cfg.label, it->label);
            else printf("%-12s ", it->label);
            color_wrap(stdout, cfg.color, cfg.value, 0, it->val);
        } else {
            color_wrap(stdout, cfg.color, cfg.value, 0, it->val);
        }
        putchar('\n');
    }
    free(info.items);
    free(repos);
    return 0;
}
