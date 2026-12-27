/* Names in folders, remembered: included by runtime/win32/files.c on the console. A Windows path ignores case and the
 * console's file system does not, so each part of a path whose capitals differ is looked for by reading the whole
 * folder, which costs an open; the game asks for the same names tens of thousands of times on its first start.
 *
 * /app0/game never changes while the title runs (writes go into data/): each of its folders is read once. Elsewhere a
 * remembered name is checked with a stat, and a folder is read again only for a name it did not have, after something
 * was created or renamed (ps5_fs_generation, iostats.c) or the folder's own time changed. */
typedef struct DirList { struct DirList *next; char *path, **names; int n; unsigned long generation; long sec, nsec; } DirList;
static pthread_mutex_t dc_lock = PTHREAD_MUTEX_INITIALIZER;
static DirList *dc_lists[1024];
extern unsigned long ps5_fs_generation;

#ifndef DC_ROOT
#define DC_ROOT "/app0/game"    /* (a test build on a PC names the game folder) */
#endif
static int dc_cmp(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }
static void dc_read(DirList *l, const struct stat *st)
{
    for (int i = 0; i < l->n; i++) free(l->names[i]);
    l->n = 0;
    l->generation = __atomic_load_n(&ps5_fs_generation, __ATOMIC_RELAXED);
    l->sec = (long)st->st_mtimespec.tv_sec; l->nsec = st->st_mtimespec.tv_nsec;
    DIR *d = opendir(l->path);
    struct dirent *e; int room = 0;
    while (d && (e = readdir(d))) {
        if (l->n == room) { room = room ? room * 2 : 64; l->names = realloc(l->names, (size_t)room * sizeof *l->names); }
        l->names[l->n++] = strdup(e->d_name);
    }
    if (d) closedir(d);
    if (l->n) qsort(l->names, (size_t)l->n, sizeof *l->names, dc_cmp);
}
static char **dc_find(const DirList *l, const char *name) { return l->n ? bsearch(&name, l->names, (size_t)l->n, sizeof *l->names, dc_cmp) : NULL; }
/* 1 found (its real name in out), 0 not there */
static int dc_lookup(const char *dir, const char *name, char *out, size_t cap)
{
    const int fixed = !strncmp(dir, DC_ROOT, sizeof DC_ROOT - 1);
    char path[2048]; struct stat st, one;
    if (!fixed) {                                   /* the usual case: the capitals are right */
        snprintf(path, sizeof path, "%s/%s", dir, name);
        if (!stat(path, &one)) { snprintf(out, cap, "%s", name); return 1; }
    }
    unsigned h = 2166136261u;
    for (const char *s = dir; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    pthread_mutex_lock(&dc_lock);
    DirList *l = dc_lists[h % 1024];
    while (l && strcmp(l->path, dir)) l = l->next;
    int fresh = 0;
    if (!l) {
        if (stat(dir, &st)) { pthread_mutex_unlock(&dc_lock); return 0; }
        l = calloc(1, sizeof *l); l->path = strdup(dir);
        dc_read(l, &st); fresh = 1;
        l->next = dc_lists[h % 1024]; dc_lists[h % 1024] = l;
    }
    char **hit = dc_find(l, name);
    if (!fixed && !fresh) {
        int again = 0;
        if (hit) { snprintf(path, sizeof path, "%s/%s", dir, *hit); again = stat(path, &one) != 0; if (again && stat(dir, &st)) { pthread_mutex_unlock(&dc_lock); return 0; } }
        else again = !stat(dir, &st) && (l->generation != __atomic_load_n(&ps5_fs_generation, __ATOMIC_RELAXED) ||
                                         l->sec != (long)st.st_mtimespec.tv_sec || l->nsec != st.st_mtimespec.tv_nsec);
        if (again) { dc_read(l, &st); hit = dc_find(l, name); }
    }
    const int found = hit != NULL;
    if (found) snprintf(out, cap, "%s", *hit);
    pthread_mutex_unlock(&dc_lock);
    return found;
}
