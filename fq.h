#ifndef FQ_H
#define FQ_H

#include <stdatomic.h>
#include <time.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

wchar_t *decode(const char *s, size_t n, size_t *len);
char *encode(const wchar_t *s, size_t n, size_t *len);
double monotonic(void);

#define FQ_VERSION "0.9.0"

extern wchar_t fq_upper[65536];
extern wchar_t fq_lower[65536];
void fold_init(void);

enum {
    CL_DIGIT = 1, CL_NDIGIT = 2, CL_WORD = 4, CL_NWORD = 8, CL_SPACE = 16, CL_NSPACE = 32
};
typedef struct {
    wchar_t *lo, *hi;
    int n, cap;
    unsigned builtin;
    bool neg;
} Class;

bool class_add(Class *c, wchar_t lo, wchar_t hi);
bool class_has(const Class *c, wchar_t ch, bool icase);

typedef struct Regex Regex;
typedef struct RxScratch RxScratch;

enum { PAT_ALL, PAT_SUBSTR, PAT_GLOB, PAT_REGEX };

typedef struct {
    int kind;
    bool icase;
    wchar_t *text;
    size_t len;
    struct Glob *globs;
    int nglobs;
    Regex *re;
} Pattern;

bool pattern_compile(Pattern *p, const wchar_t *pat, int kind, bool icase, const char **err);
bool pattern_match(const Pattern *p, RxScratch *rx, const wchar_t *name, size_t n);

enum { TYPE_ANY, TYPE_TEXT, TYPE_IMAGE, TYPE_VIDEO, TYPE_AUDIO, TYPE_ARCHIVE };
int type_of_name(const wchar_t *name, size_t n);
int type_parse(const wchar_t *s);
const char *type_label(int type);

typedef struct {
    Pattern pat;
    wchar_t **exts;
    size_t nexts;
    int type;
    uint64_t min_size, max_size;
    int64_t mtime_lo, mtime_hi;
    int64_t ctime_lo, ctime_hi;
    bool files, dirs;
    bool hidden;
    bool follow;
    bool skip;
    uint32_t max_depth;
    uint64_t max_results;
} Query;

bool ext_matches(const Query *q, const wchar_t *name, size_t n);
bool skip_dir(const wchar_t *name, size_t n, bool at_drive_root);

Regex *regex_compile(const wchar_t *pat, bool icase, const char **err);
RxScratch *regex_scratch(const Regex *re);
bool regex_match(const Regex *re, RxScratch *s, const wchar_t *text, size_t n);

enum { COLOR_AUTO, COLOR_ALWAYS, COLOR_NEVER };

typedef struct {
    const wchar_t *out_file;
    int color;
    bool json;
    int preview;
} OutOptions;

typedef struct {
    const wchar_t *path;
    size_t len;
    size_t name;
    const wchar_t *open;
    bool dir;
    uint64_t size;
    int64_t mtime, ctime;
} Hit;

typedef struct {
    wchar_t *path;
    bool dir;
    uint64_t size;
    int64_t mtime, ctime;
} Rec;

typedef struct {
    wchar_t *buf;
    size_t len, cap;
    Rec *recs;
    size_t nrec, caprec;
} OutBuf;

bool out_open(const OutOptions *o);
void out_hit(OutBuf *b, const Hit *h);
void out_flush(OutBuf *b);
void out_finish(OutBuf *bufs, int n);
bool out_close(void);

void fq_err(const char *fmt, ...);

typedef struct {
    uint64_t dirs, files, hits, unreadable, steals;
    int threads;
    bool timed_out;
} WalkStats;

typedef struct {
    const wchar_t *open;
    const wchar_t *show;
    int threads;
    uint32_t timeout_ms;
    bool preview;
} WalkOptions;

extern atomic_bool fq_stop;

bool walk(const Query *q, const WalkOptions *o, WalkStats *st);

void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
wchar_t *wdup(const wchar_t *s, size_t n);
char *utf8(const wchar_t *s);

#endif
