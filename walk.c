#include "fq.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

atomic_bool fq_stop;

typedef struct {
    wchar_t *rel;
    uint32_t len;
    uint32_t depth;
    uint64_t *anc;
    uint32_t nanc;
} Job;

typedef struct {
    Job *v;
    size_t head, tail, cap;
} Deque;

typedef struct {
    Deque dq;
    pthread_t thread;
    int id;
    wchar_t *path;
    size_t pathcap;
    wchar_t *line;
    size_t linecap;
    wchar_t *open;
    size_t opencap;
    uint64_t *anc;
    uint32_t nanc, capanc;
    OutBuf out;
    RxScratch *rx;
    uint64_t dirs, files, hits, unreadable, steals;
    char pad[64];
} Worker;

static struct {
    const Query *q;
    Worker *w;
    int n;
    size_t pending, queued;
    atomic_uint_fast64_t hits;
    atomic_bool expired;
    double deadline;
    pthread_mutex_t lock;
    pthread_cond_t available;
    const wchar_t *open;
    size_t open_len;
    const wchar_t *show;
    size_t show_len;
    bool drive_root;
    bool preview;
} W = {.lock = PTHREAD_MUTEX_INITIALIZER, .available = PTHREAD_COND_INITIALIZER};

static bool stopped(void)
{
    if (!fq_stop && W.deadline && monotonic() >= W.deadline) {
        W.expired = true;
        fq_stop = true;
    }
    return fq_stop;
}

static void reserve(wchar_t **p, size_t *cap, size_t n)
{
    if (n > *cap) {
        *cap = n < 512 ? 512 : n * 2;
        *p = xrealloc(*p, *cap * sizeof **p);
    }
}

static bool enter(Worker *w, const Job *j, int fd)
{
    struct stat st;
    if (fstat(fd, &st))
        return false;
    for (uint32_t i = 0; i < j->nanc; i++)
        if (j->anc[2*i] == st.st_dev && j->anc[2*i+1] == st.st_ino)
            return false;
    if (j->nanc + 1 > w->capanc) {
        w->capanc = (j->nanc + 1) * 2;
        w->anc = xrealloc(w->anc, w->capanc * 2 * sizeof *w->anc);
    }
    if (j->nanc)
        memcpy(w->anc, j->anc, j->nanc * 2 * sizeof *w->anc);
    w->anc[2*j->nanc] = st.st_dev;
    w->anc[2*j->nanc+1] = st.st_ino;
    w->nanc = j->nanc + 1;
    return true;
}

static void push(Worker *w, Job j)
{
    Deque *d = &w->dq;
    pthread_mutex_lock(&W.lock);
    W.pending++;
    if (d->tail == d->cap) {
        if (d->head > 0) {
            memmove(d->v, d->v + d->head, (d->tail - d->head) * sizeof *d->v);
            d->tail -= d->head;
            d->head = 0;
        }
        if (d->tail == d->cap) {
            d->cap = d->cap ? d->cap * 2 : 64;
            d->v = xrealloc(d->v, d->cap * sizeof *d->v);
        }
    }
    d->v[d->tail++] = j;
    W.queued++;
    pthread_cond_signal(&W.available);
    pthread_mutex_unlock(&W.lock);
}

static bool take(Deque *d, Job *j, bool newest)
{
    bool got = false;
    if (d->tail > d->head) {
        *j = newest ? d->v[--d->tail] : d->v[d->head++];
        if (d->head == d->tail)
            d->head = d->tail = 0;
        got = true;
    }
    return got;
}

static bool next_job(Worker *w, Job *j)
{
    pthread_mutex_lock(&W.lock);
    while (!W.queued && W.pending)
        pthread_cond_wait(&W.available, &W.lock);
    bool found = take(&w->dq, j, true);
    for (int k = 1; !found && W.queued && k < W.n; k++) {
        Worker *other = &W.w[(w->id + k) % W.n];
        found = take(&other->dq, j, false);
        if (found)
            w->steals++;
    }
    if (found)
        W.queued--;
    pthread_mutex_unlock(&W.lock);
    return found;
}

static bool in(int64_t v, int64_t lo, int64_t hi) { return v >= lo && v <= hi; }

static void emit(Worker *w, const Job *j, size_t pathlen, const wchar_t *name, size_t n, bool dir,
                 uint64_t size, int64_t mtime, int64_t ctime)
{
    const Query *q = W.q;
    uint64_t k = 0;
    if (q->max_results) {
        k = atomic_fetch_add(&W.hits, 1) + 1;
        if ((uint64_t)k > q->max_results) {
            fq_stop = true;
            return;
        }
    }

    size_t len = W.show_len + j->len + 1 + n;
    reserve(&w->line, &w->linecap, len + 1);
    wchar_t *p = w->line;
    memcpy(p, W.show, W.show_len * sizeof *p);
    p += W.show_len;
    if (j->len) {
        memcpy(p, j->rel, j->len * sizeof *p);
        p += j->len;
        *p++ = '/';
    }
    size_t name_at = (size_t)(p - w->line);
    memcpy(p, name, n * sizeof *p);
    p += n;
    *p = 0;

    Hit h = {w->line, (size_t)(p - w->line), name_at, NULL, dir, size, mtime, ctime};
    if (W.preview) {
        reserve(&w->open, &w->opencap, pathlen + n + 2);
        memcpy(w->open, w->path, pathlen * sizeof *w->open);
        size_t m = pathlen;
        if (w->open[m - 1] != '/')
            w->open[m++] = '/';
        memcpy(w->open + m, name, n * sizeof *w->open);
        w->open[m + n] = 0;
        h.open = w->open;
    }
    out_hit(&w->out, &h);
    w->hits++;
    if (q->max_results && (uint64_t)k == q->max_results)
        fq_stop = true;
}

static void entry(Worker *w, const Job *j, size_t pathlen, const wchar_t *name, size_t n,
                  bool dir, bool link, uint64_t size, int64_t mtime, int64_t ctime)
{
    const Query *q = W.q;
    if (dir) {
        if (q->dirs && in(mtime, q->mtime_lo, q->mtime_hi) && in(ctime, q->ctime_lo, q->ctime_hi) &&
            pattern_match(&q->pat, w->rx, name, n))
            emit(w, j, pathlen, name, n, true, 0, mtime, ctime);

        if (fq_stop || j->depth >= q->max_depth || (link && !q->follow) ||
            (q->skip && skip_dir(name, n, j->depth == 0 && W.drive_root)))
            return;

        Job c;
        c.len = (uint32_t)(j->len + (j->len ? 1 : 0) + n);
        c.rel = xmalloc((c.len + 1) * sizeof *c.rel);
        wchar_t *p = c.rel;
        if (j->len) {
            memcpy(p, j->rel, j->len * sizeof *p);
            p += j->len;
            *p++ = '/';
        }
        memcpy(p, name, n * sizeof *p);
        c.rel[c.len] = 0;
        c.depth = j->depth + 1;
        c.anc = NULL;
        c.nanc = 0;
        if (q->follow && w->nanc) {
            c.nanc = w->nanc;
            c.anc = xmalloc(c.nanc * 2 * sizeof *c.anc);
            memcpy(c.anc, w->anc, c.nanc * 2 * sizeof *c.anc);
        }
        push(w, c);
        return;
    }

    w->files++;
    if (!q->files || (uint64_t)size < q->min_size || (uint64_t)size > q->max_size ||
        !in(mtime, q->mtime_lo, q->mtime_hi) || !in(ctime, q->ctime_lo, q->ctime_hi) ||
        !ext_matches(q, name, n) || (q->type != TYPE_ANY && type_of_name(name, n) != q->type) ||
        !pattern_match(&q->pat, w->rx, name, n))
        return;
    emit(w, j, pathlen, name, n, false, (uint64_t)size, mtime, ctime);
}

static void scan(Worker *w, const Job *j, size_t len)
{
    char *path = utf8(w->path);
    int flags = O_DIRECTORY | O_CLOEXEC | O_RDONLY;
    if (j->depth && !W.q->follow)
        flags |= O_NOFOLLOW;
    int fd = open(path, flags);
    free(path);
    DIR *dir = fd < 0 ? NULL : fdopendir(fd);
    if (!dir) {
        if (fd >= 0)
            close(fd);
        w->unreadable++;
        return;
    }
    if (W.q->follow && !enter(w, j, fd)) {
        closedir(dir);
        return;
    }
    while (!stopped()) {
        errno = 0;
        struct dirent *e = readdir(dir);
        if (!e) {
            if (errno)
                w->unreadable++;
            break;
        }
        const char *name = e->d_name;
        if (name[0] == '.' && (!W.q->hidden || !strcmp(name, ".") || !strcmp(name, "..")))
            continue;
        struct statx st;
        unsigned mask = STATX_BASIC_STATS | STATX_BTIME;
        if (statx(fd, name, AT_SYMLINK_NOFOLLOW, mask, &st))
            continue;
        bool link = S_ISLNK(st.stx_mode);
        if (link && statx(fd, name, 0, mask, &st))
            continue;
        if (!S_ISREG(st.stx_mode) && !S_ISDIR(st.stx_mode))
            continue;
        size_t n;
        wchar_t *wide = decode(name, strlen(name), &n);
        int64_t created = st.stx_mask & STATX_BTIME ? st.stx_btime.tv_sec : st.stx_ctime.tv_sec;
        entry(w, j, len, wide, n, S_ISDIR(st.stx_mode), link, st.stx_size,
              st.stx_mtime.tv_sec, created);
        free(wide);
    }
    closedir(dir);
}

static void run(Worker *w, const Job *j)
{
    if (fq_stop)
        return;
    size_t len = W.open_len;
    reserve(&w->path, &w->pathcap, len + 1 + j->len + 3);
    memcpy(w->path, W.open, len * sizeof *w->path);
    if (j->len) {
        if (w->path[len - 1] != '/')
            w->path[len++] = '/';
        memcpy(w->path + len, j->rel, j->len * sizeof *w->path);
        len += j->len;
    }
    w->path[len] = 0;
    w->dirs++;
    scan(w, j, len);
}

static void *worker(void *arg)
{
    Worker *w = arg;
    Job j;
    while (next_job(w, &j)) {
        run(w, &j);
        free(j.rel);
        free(j.anc);
        pthread_mutex_lock(&W.lock);
        bool idle = !W.queued;
        if (--W.pending == 0)
            pthread_cond_broadcast(&W.available);
        pthread_mutex_unlock(&W.lock);
        if (idle)
            out_flush(&w->out);
    }
    out_flush(&w->out);
    return NULL;
}

static int default_threads(void)
{
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    return cpus < 1 ? 1 : cpus > 8 ? 8 : (int)cpus;
}

bool walk(const Query *q, const WalkOptions *o, WalkStats *st)
{
    W.q = q;
    W.open = o->open;
    W.open_len = wcslen(o->open);
    W.show = o->show;
    W.show_len = wcslen(o->show);
    W.drive_root = !wcscmp(o->open, L"/");
    W.preview = o->preview;
    if (o->timeout_ms)
        W.deadline = monotonic() + o->timeout_ms / 1000.0;
    W.n = o->threads > 0 ? (o->threads > 256 ? 256 : o->threads) : default_threads();
    W.w = xmalloc(W.n * sizeof *W.w);
    memset(W.w, 0, W.n * sizeof *W.w);
    for (int i = 0; i < W.n; i++) {
        Worker *w = &W.w[i];
        w->id = i;
        w->rx = q->pat.kind == PAT_REGEX ? regex_scratch(q->pat.re) : NULL;
    }

    Job root = {wdup(L"", 0), 0, 0, NULL, 0};
    push(&W.w[0], root);
    int started = 0;
    while (started < W.n) {
        Worker *w = &W.w[started];
        if (pthread_create(&w->thread, NULL, worker, w)) {
            fq_stop = true;
            fq_err("fq: cannot start threads\n");
            break;
        }
        started++;
    }
    for (int i = 0; i < started; i++)
        pthread_join(W.w[i].thread, NULL);
    if (started != W.n)
        return false;
    st->timed_out = W.expired;
    OutBuf *bufs = xmalloc(W.n * sizeof *bufs);
    for (int i = 0; i < W.n; i++) {
        Worker *w = &W.w[i];
        st->dirs += w->dirs;
        st->files += w->files;
        st->hits += w->hits;
        st->unreadable += w->unreadable;
        st->steals += w->steals;
        bufs[i] = w->out;
    }
    st->threads = W.n;
    out_finish(bufs, W.n);
    free(bufs);
    return true;
}
