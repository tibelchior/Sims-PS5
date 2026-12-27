/* File handles cached in memory, included by runtime/win32/files.c on the console. The game loads and saves through
 * millions of SetFilePointer calls and hundreds of thousands of small ReadFile/WriteFile calls; on the console each
 * system call on a file costs far more than on a PC, and a write tens of milliseconds however small it is.
 *
 * A file opened for writing is held whole in memory, shared by every handle opened on it meanwhile, and written when a
 * writing handle is closed: the game saves a character file in over a hundred writes, mostly of a few bytes. It is
 * also written when anything else looks at it (a path lookup, a listing of its folder) and at exit.
 *
 * The console lets a title have only about 250 files open (whatever getrlimit says), and the game keeps every archive
 * and many other files open. So only the FC_POOL handles used last keep a real descriptor: the others close theirs and
 * open the file again when next needed (every read and write names its position). A file held whole keeps none: it is
 * opened to be written and closed again.
 *
 * Every other handle keeps its own position and one 64 KiB block for reading (and, for a file too large to hold,
 * gathering writes; only one handle at a time has such unwritten data, fc_dirty). */
#define FC_BLOCK (64u * 1024)
#define FC_WHOLE_MAX (32u << 20)
#ifndef FC_POOL
#define FC_POOL 64          /* (a test build names fewer) */
#endif

typedef struct Held {
    struct Held *next;
    char *path;
    uint8_t *mem;
    size_t size, cap, disk_size;
    int unsaved, refs, gone;         /* gone: no longer held, the handles that still point here go back to the file */
} Held;

static pthread_mutex_t fc_lock = PTHREAD_MUTEX_INITIALIZER;
static File *fc_dirty;
static Held *fc_whole;               /* the files held whole */
static uint64_t fc_generation = 1;   /* moves whenever a file's content may have changed: older blocks are reread */
static File *fc_pool[FC_POOL];       /* the handles that have a descriptor */
static uint64_t fc_clock;

static int fc_off(void)   /* FILECACHE=0 in data/settings.txt: every call goes to the file */
{
    static int off = -1;
    if (off < 0) { const char *e = getenv("FILECACHE"); off = e && !strcmp(e, "0"); if (off) fprintf(stderr, "[files] cache off\n"); }
    return off;
}
static void fc_put(int fd, const uint8_t *p, size_t n, off_t at, const char *path, int *failed)
{
    for (size_t done = 0; done < n;) {
        const ssize_t w = pwrite(fd, p + done, n - done, at + (off_t)done);
        if (w <= 0) { if (failed) *failed = 1; fprintf(stderr, "[files] writing %s failed: %d\n", path, errno); break; }
        done += (size_t)w;
    }
}
/* fc_lock held: f takes a place among the open ones, which may close the one unused longest */
static void fc_place(File *f)
{
    int to = -1;
    for (int i = 0; i < FC_POOL; i++) {
        File *o = fc_pool[i];
        if (!o || o == f) { to = i; if (o == f) break; continue; }
        if ((to < 0 || (fc_pool[to] && o->used < fc_pool[to]->used)) && o != fc_dirty) to = i;
    }
    if (to < 0) return;                  /* (a pool of one, holding unwritten data) */
    if (fc_pool[to] && fc_pool[to] != f) { close(fc_pool[to]->fd); fc_pool[to]->fd = -1; }
    fc_pool[to] = f;
    f->used = ++fc_clock;
}
static void fc_leave(File *f) { for (int i = 0; i < FC_POOL; i++) if (fc_pool[i] == f) fc_pool[i] = NULL; }
/* fc_lock held: the handle's descriptor, opened again if it was closed for another; -1 if the file is gone */
static int fc_live(File *f)
{
    if (f->is_dir || f->pinned) return f->fd;
    if (f->fd < 0) {
        f->fd = open(f->path, f->writable ? O_RDWR : O_RDONLY);
        if (f->fd < 0) { fprintf(stderr, "[files] opening %s again failed: %d\n", f->path, errno); return -1; }
    }
    fc_place(f);
    return f->fd;
}
static void fc_write_out(void)       /* fc_lock held */
{
    File *f = fc_dirty;
    if (!f) return;
    fc_put(fc_live(f), f->block, f->len, f->at, f->path, &f->failed);
    f->generation = ++fc_generation;   /* what was written is also a valid block to read from */
    fc_dirty = NULL;
}
static void fc_save(Held *h)         /* fc_lock held: a whole file, if the disk is behind */
{
    if (!h->unsaved) return;
    const int fd = open(h->path, O_WRONLY);
    if (fd < 0) { fprintf(stderr, "[files] saving %s failed: %d\n", h->path, errno); return; }
    fc_put(fd, h->mem, h->size, 0, h->path, NULL);
    if (h->disk_size > h->size && ftruncate(fd, (off_t)h->size)) fprintf(stderr, "[files] cutting %s failed: %d\n", h->path, errno);
    close(fd);
    h->disk_size = h->size; h->unsaved = 0; ++fc_generation;
}
static Held *fc_find(const char *path)
{
    Held *h = fc_whole;
    while (h && strcasecmp(h->path, path)) h = h->next;
    return h;
}
static void fc_let_go(Held *h)       /* fc_lock held: written, and no longer held */
{
    fc_save(h);
    for (Held **p = &fc_whole; *p; p = &(*p)->next)
        if (*p == h) { *p = h->next; break; }
    free(h->mem); h->mem = NULL; h->gone = 1;
}
static void fc_detach(File *f)       /* fc_lock held */
{
    Held *h = f->held;
    if (!h) return;
    f->held = NULL; f->generation = 0;
    if (--h->refs) return;
    if (!h->gone) fc_let_go(h);
    free(h->path); free(h);
}
/* the handle's file in memory, or NULL */
static Held *fc_held(File *f)
{
    if (f->held && f->held->gone) fc_detach(f);
    return f->held;
}
/* a path was looked up: what is held of it goes to disk first */
void fc_flush_path(const char *path)
{
    pthread_mutex_lock(&fc_lock);
    fc_write_out();
    Held *h = fc_find(path);
    if (h) fc_save(h);
    pthread_mutex_unlock(&fc_lock);
}
void fc_flush_dir(const char *dir)   /* a folder is about to be listed, with sizes */
{
    const size_t n = strlen(dir);
    pthread_mutex_lock(&fc_lock);
    fc_write_out();
    for (Held *h = fc_whole; h; h = h->next) if (!strncasecmp(h->path, dir, n) && h->path[n] == '/') fc_save(h);
    pthread_mutex_unlock(&fc_lock);
}
void fc_flush_all(void)
{
    pthread_mutex_lock(&fc_lock);
    fc_write_out();
    for (Held *h = fc_whole; h; h = h->next) fc_save(h);
    pthread_mutex_unlock(&fc_lock);
}
static void fc_changed(void) { pthread_mutex_lock(&fc_lock); fc_write_out(); ++fc_generation; pthread_mutex_unlock(&fc_lock); }
/* after CreateFile: joins the file already held, or reads one opened for writing into memory. emptied: the open cut it */
static void fc_opened(File *f, int emptied)
{
    if (f->is_dir) return;
    pthread_mutex_lock(&fc_lock);
    fc_place(f);
    if (fc_off()) { pthread_mutex_unlock(&fc_lock); return; }
    Held *h = fc_find(f->path);
    if (h && emptied) { h->size = h->disk_size = 0; h->unsaved = 0; }
    struct stat st;
    if (!h && f->writable && !fstat(fc_live(f), &st) && st.st_size <= (off_t)FC_WHOLE_MAX) {
        const size_t size = (size_t)st.st_size;
        h = calloc(1, sizeof *h);
        h->cap = size < 4096 ? 4096 : size + size / 2;
        h->mem = malloc(h->cap);
        const int fd = open(f->path, O_RDONLY);   /* the handle itself may be for writing only */
        size_t done = 0;
        while (h->mem && fd >= 0 && done < size) {
            const ssize_t r = pread(fd, h->mem + done, size - done, (off_t)done);
            if (r <= 0) break;
            done += (size_t)r;
        }
        if (h->mem && fd >= 0 && done == size) {
            h->size = h->disk_size = size; h->path = strdup(f->path);
            h->next = fc_whole; fc_whole = h;
        } else { free(h->mem); free(h); h = NULL; }
        if (fd >= 0) close(fd);
    }
    if (h) { h->refs++; f->held = h; }
    pthread_mutex_unlock(&fc_lock);
}
static int fc_stat(File *f, struct stat *st)
{
    pthread_mutex_lock(&fc_lock);
    fc_write_out();
    const Held *h = fc_held(f);
    const int r = fstat(fc_live(f), st);
    if (!r && h) st->st_size = (off_t)h->size;
    pthread_mutex_unlock(&fc_lock);
    return r;
}

static ssize_t fc_read(File *f, void *out, size_t n)
{
    pthread_mutex_lock(&fc_lock);
    if (fc_off()) { const ssize_t r = pread(fc_live(f), out, n, f->pos); if (r > 0) f->pos += r; pthread_mutex_unlock(&fc_lock); return r; }
    const Held *h = fc_held(f);
    if (h) {
        const size_t at = (size_t)f->pos, part = at >= h->size ? 0 : n < h->size - at ? n : h->size - at;
        memcpy(out, h->mem + at, part);
        f->pos += (off_t)part;
        pthread_mutex_unlock(&fc_lock);
        return (ssize_t)part;
    }
    if (fc_dirty) fc_write_out();
    size_t done = 0; ssize_t result = 0;
    while (done < n) {
        if (f->generation == fc_generation && f->pos >= f->at && f->pos < f->at + (off_t)f->len) {
            size_t part = (size_t)(f->at + (off_t)f->len - f->pos);
            if (part > n - done) part = n - done;
            memcpy((uint8_t *)out + done, f->block + (f->pos - f->at), part);
            done += part; f->pos += (off_t)part;
            continue;
        }
        if (!f->block) f->block = malloc(FC_BLOCK);
        if (!f->block || n - done >= FC_BLOCK) {   /* large reads go straight to their destination */
            result = pread(fc_live(f), (uint8_t *)out + done, n - done, f->pos);
            if (result > 0) { done += (size_t)result; f->pos += result; continue; }
            break;
        }
        result = pread(fc_live(f), f->block, FC_BLOCK, f->pos);
        if (result <= 0) { f->len = 0; break; }
        f->at = f->pos; f->len = (size_t)result; f->generation = fc_generation;
    }
    pthread_mutex_unlock(&fc_lock);
    return done || result >= 0 ? (ssize_t)done : -1;
}

static ssize_t fc_write(File *f, const void *in, size_t n)
{
    pthread_mutex_lock(&fc_lock);
    if (fc_off()) { const ssize_t r = pwrite(fc_live(f), in, n, f->pos); if (r > 0) f->pos += r; pthread_mutex_unlock(&fc_lock); return r; }
    if (!f->writable) { pthread_mutex_unlock(&fc_lock); return -1; }
    Held *h = fc_held(f);
    if (h) {
        const size_t at = (size_t)f->pos, end = at + n;
        if (end > h->cap && end <= FC_WHOLE_MAX) {
            uint8_t *bigger = realloc(h->mem, end + end / 2);
            if (bigger) { h->mem = bigger; h->cap = end + end / 2; }
        }
        if (end <= h->cap) {
            if (at > h->size) memset(h->mem + h->size, 0, at - h->size);
            memcpy(h->mem + at, in, n);
            if (end > h->size) h->size = end;
            f->pos += (off_t)n; h->unsaved = 1;
            pthread_mutex_unlock(&fc_lock);
            return (ssize_t)n;
        }
        fc_let_go(h);                        /* too large to hold */
        fc_detach(f);
    }
    ssize_t result = (ssize_t)n;
    if (fc_dirty && (fc_dirty != f || f->pos != f->at + (off_t)f->len || f->len + n > FC_BLOCK)) fc_write_out();
    if (!f->block) f->block = malloc(FC_BLOCK);
    if (f->failed) result = -1;
    else if (!f->block || n >= FC_BLOCK) {
        result = pwrite(fc_live(f), in, n, f->pos);
        ++fc_generation; f->len = 0;
        if (result > 0) f->pos += result;
    } else {
        if (fc_dirty != f) { fc_dirty = f; f->at = f->pos; f->len = 0; f->generation = 0; }
        memcpy(f->block + f->len, in, n);
        f->len += n; f->pos += (off_t)n;
    }
    pthread_mutex_unlock(&fc_lock);
    return result;
}

/* method: SEEK_SET, SEEK_CUR, SEEK_END; the new position, or -1 */
static off_t fc_seek(File *f, int64_t off, int method)
{
    pthread_mutex_lock(&fc_lock);
    int64_t from = method == SEEK_CUR ? f->pos : 0;
    if (method == SEEK_END) {
        const Held *h = fc_held(f);
        struct stat st;
        fc_write_out();
        from = h ? (int64_t)h->size : fstat(fc_live(f), &st) ? -1 : (int64_t)st.st_size;
    }
    const int64_t to = from < 0 || from + off < 0 ? -1 : from + off;
    if (to >= 0) f->pos = to;
    pthread_mutex_unlock(&fc_lock);
    return to;
}

/* for code that uses the descriptor itself: everything written, the descriptor at the handle's position */
static int fc_fd(File *f)
{
    pthread_mutex_lock(&fc_lock);
    Held *h = fc_held(f);
    if (h) { fc_let_go(h); fc_detach(f); }
    fc_live(f);
    fc_leave(f); f->pinned = 1;          /* the caller uses the descriptor itself: it stays */
    pthread_mutex_unlock(&fc_lock);
    fc_changed();
    lseek(f->fd, f->pos, SEEK_SET);
    return f->fd;
}

static void fc_close(File *f)
{
    pthread_mutex_lock(&fc_lock);
    if (fc_dirty == f) fc_write_out();
    Held *h = fc_held(f);
    if (h && f->writable) fc_save(h);
    fc_detach(f);
    fc_leave(f);
    pthread_mutex_unlock(&fc_lock);
    free(f->block);
}
