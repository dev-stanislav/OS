/* The heap.
 *
 * Memory comes from the kernel in regions of a megabyte or more, which are
 * divided into chunks.  A chunk starts with a header holding its size, state
 * bits, a check word and, when the chunk in front of it is free, the size of
 * that one, so neighbours are merged immediately in both directions.
 * Free chunks are kept in two-level segregated lists (TLSF): finding a good
 * fit takes constant time.  Blocks of MMAP_LIMIT bytes and more are mapped
 * separately and go back to the kernel when freed.
 *
 * Small freed blocks first go to a per-thread cache, which serves most
 * requests without locking.  Other threads change `prev` of a used chunk but
 * never its size, state or check word, so the owner may read those unlocked.
 *
 * The check word is a keyed hash of address, size and state.  A block that is
 * freed twice, was not returned by malloc(), or whose header (or successor's
 * header) was overwritten stops the program with a message. */
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/random.h>
#include "libc.h"

struct chunk {
    size_t size;                        /* including this header, | state bits */
    uint32_t check;
    uint32_t prev;                      /* free predecessor: its size / UNIT */
} __attribute__((__aligned__(16)));
struct free_chunk {
    struct chunk h;
    struct free_chunk *next, *prev;
};
struct region {
    size_t size;
    struct region *next, *prev;
} __attribute__((__aligned__(16)));

#define HEADER sizeof(struct chunk)
#define UNIT 16u                        /* alignment of blocks */
#define MIN_CHUNK sizeof(struct free_chunk)
#define MMAP_LIMIT (256u << 10)
#define REGION_MIN (1u << 20)
#define REGION_MAX (16u << 20)

/* FIRST marks the first chunk of a region. */
enum { USED = 1, FIRST = 2, MAPPED = 4, CACHED = 8, STATE = 15 };
#define SIZE(c) ((c)->size & ~(size_t)STATE)
#define NEXT(c) ((struct chunk *)((char *)(c) + SIZE(c)))
#define BLOCK(c) ((void *)((char *)(c) + HEADER))
#define CHUNK(p) ((struct chunk *)((char *)(p) - HEADER))
#define FIRST_CHUNK(r) ((struct chunk *)((r) + 1))

/* Lists: sizes below 256 have one list per 16 bytes, above that every power
 * of two is divided into 16 steps. */
#define ROWS 20
static struct free_chunk *lists[ROWS][16];
static uint32_t row_map, list_map[ROWS];

static struct region *regions;
static size_t next_region = REGION_MIN;
static unsigned empty_regions;
static lock_t heap_lock;
static uint32_t secret;
static struct mallinfo2 info;

static void heap_enter(void) { if (__libc.threaded) lock(&heap_lock); }
static void heap_leave(void) { if (__libc.threaded) unlock(&heap_lock); }

/* --- Headers ------------------------------------------------------------- */
static uint32_t hash(const struct chunk *c, size_t size)
{
    /* CACHED is left out: the owner flips it while others may verify. */
    size &= ~(size_t)CACHED;
    uint64_t v = ((uint64_t)(uintptr_t)c >> 3) * 0x9e3779b97f4a7c15u ^ size;
    v = (v ^ secret) * 0xff51afd7ed558ccdu;
    return (uint32_t)(v >> 32);
}
static void set(struct chunk *c, size_t size_and_state)
{
    c->size = size_and_state;
    c->check = hash(c, size_and_state);
}
__attribute__((__noinline__, __noreturn__)) static void corrupt(const char *what)
{
    heap_lock = 0;
    __fatal(what);
}
static void verify(const struct chunk *c)
{
    if (unlikely(c->check != hash(c, c->size)))
        corrupt("malloc: heap corrupted (block header overwritten or invalid pointer)");
}
/* The header of a block the program passes to us. */
static struct chunk *user_chunk(void *p)
{
    struct chunk *c = CHUNK(p);
    if (unlikely((uintptr_t)p % UNIT)) corrupt("free: invalid pointer");
    verify(c);
    if (unlikely((c->size & (USED | CACHED)) != USED)) corrupt("free: block was already freed");
    return c;
}

/* --- Free lists ---------------------------------------------------------- */
static void locate(size_t size, unsigned *row, unsigned *col)
{
    if (size < 256) {
        *row = 0;
        *col = (unsigned)size / 16;
        return;
    }
    unsigned top = 8 * sizeof(long) - 1 - (unsigned)__builtin_clzl(size);
    *row = top - 7;
    *col = (unsigned)(size >> (top - 4)) & 15;
    if (*row >= ROWS) *row = ROWS - 1, *col = 15;
}

static void list_add(struct chunk *c, size_t size)
{
    struct free_chunk *f = (struct free_chunk *)c;
    unsigned row, col;
    locate(size, &row, &col);
    f->prev = 0;
    if ((f->next = lists[row][col])) f->next->prev = f;
    lists[row][col] = f;
    list_map[row] |= 1u << col;
    row_map |= 1u << row;
    info.ordblks++;
    info.fordblks += size;
}
static void list_remove(struct chunk *c)
{
    struct free_chunk *f = (struct free_chunk *)c;
    unsigned row, col;
    verify(c);
    locate(SIZE(c), &row, &col);
    if ((f->next && f->next->prev != f) || (f->prev ? f->prev->next : lists[row][col]) != f)
        corrupt("malloc: heap corrupted (freed block was modified)");
    if (f->next) f->next->prev = f->prev;
    if (f->prev) f->prev->next = f->next;
    else if (!(lists[row][col] = f->next) && !(list_map[row] &= ~(1u << col)))
        row_map &= ~(1u << row);
    info.ordblks--;
    info.fordblks -= SIZE(c);
}
static struct chunk *list_find(size_t size)
{
    unsigned row, col;
    locate(size, &row, &col);
    /* The list of this size class may hold smaller chunks: try its head,
     * then take anything from the next larger class. */
    struct free_chunk *f = lists[row][col];
    if (f && SIZE(&f->h) >= size) return &f->h;
    uint32_t map = col < 15 ? list_map[row] & (~0u << (col + 1)) : 0;
    if (!map) {
        uint32_t rows = row_map & (~0u << row << 1);
        if (!rows) return 0;
        row = (unsigned)__builtin_ctz(rows);
        map = list_map[row];
    }
    f = lists[row][__builtin_ctz(map)];
    /* The very last list collects every size beyond the table. */
    while (f && SIZE(&f->h) < size) f = f->next;
    return f ? &f->h : 0;
}

/* --- Regions ------------------------------------------------------------- */
static void *map_pages(void *hint, size_t size)
{
    long r = SC(SYS_mmap, hint, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return is_error(r) ? 0 : (void *)r;
}

/* Marks a chunk free and tells its successor. */
static void make_free(struct chunk *c, size_t size)
{
    set(c, size | (c->size & FIRST));
    NEXT(c)->prev = (uint32_t)(size / UNIT);
    list_add(c, size);
}

static int add_region(size_t need)
{
    static int seeded;
    if (!seeded) {
        seeded = 1;
        if (is_error(SC(SYS_getrandom, &secret, sizeof(secret), 0)))
            secret = (uint32_t)((uintptr_t)&need >> 4) * 2654435761u;
    }
    need = ALIGN_UP(need + sizeof(struct region) + HEADER, PAGE);
    size_t size = need > next_region ? need : next_region;
    struct region *r = map_pages(0, size);
    if (!r && size > need) r = map_pages(0, size = need);
    if (!r) return 0;
    if (next_region < REGION_MAX) next_region *= 2;
    r->size = size;
    r->prev = 0;
    if ((r->next = regions)) regions->prev = r;
    regions = r;
    info.arena += size;
    struct chunk *first = FIRST_CHUNK(r);
    size_t span = size - sizeof(*r) - HEADER;
    struct chunk *end = (struct chunk *)((char *)first + span);
    set(end, USED);                     /* size 0: end mark */
    first->size = FIRST;
    first->prev = 0;
    make_free(first, span);
    empty_regions++;
    return 1;
}
/* The region that consists of nothing but this free chunk, if so. */
static struct region *region_of_whole(struct chunk *c)
{
    return (c->size & FIRST) && !SIZE(NEXT(c)) ? (struct region *)c - 1 : 0;
}
static void drop_region(struct region *r)
{
    list_remove(FIRST_CHUNK(r));
    if (r->next) r->next->prev = r->prev;
    if (r->prev) r->prev->next = r->next;
    else regions = r->next;
    info.arena -= r->size;
    empty_regions--;
    SC(SYS_munmap, r, r->size);
}

/* --- Allocation from the regions (locked) --------------------------------- */
/* Shortens a used chunk to `size` and frees the rest if that is worth it. */
static void trim(struct chunk *c, size_t size)
{
    size_t have = SIZE(c), rest = have - size;
    if (rest < MIN_CHUNK) return;
    set(c, size | (c->size & STATE));
    struct chunk *tail = NEXT(c), *next = (struct chunk *)((char *)c + have);
    tail->size = 0;
    tail->prev = 0;
    if (!(next->size & USED)) {
        list_remove(next);
        rest += SIZE(next);
    }
    make_free(tail, rest);
}

static struct chunk *heap_alloc(size_t size)
{
    struct chunk *c = list_find(size);
    if (!c) {
        if (!add_region(size)) return 0;
        c = list_find(size);
    }
    if (region_of_whole(c)) empty_regions--;
    list_remove(c);
    size_t have = SIZE(c);
    set(c, have | USED | (c->size & FIRST));
    verify(NEXT(c));
    NEXT(c)->prev = 0;
    trim(c, size);
    info.uordblks += SIZE(c);
    return c;
}

static void heap_free(struct chunk *c)
{
    size_t size = SIZE(c);
    struct chunk *next = NEXT(c);
    verify(next);                       /* the program wrote past the end */
    info.uordblks -= size;
    set(c, size | (c->size & FIRST));   /* recognise a second free() */
    if (!(next->size & USED)) {
        list_remove(next);
        size += SIZE(next);
    }
    if (c->prev) {
        struct chunk *prev = (struct chunk *)((char *)c - (size_t)c->prev * UNIT);
        verify(prev);
        if (SIZE(prev) != (size_t)c->prev * UNIT || (prev->size & USED))
            corrupt("malloc: heap corrupted (freed block was modified)");
        list_remove(prev);
        size += SIZE(prev);
        c = prev;
    }
    make_free(c, size);
    struct region *r = region_of_whole(c);
    /* Keep one empty region to avoid mapping and unmapping in a loop. */
    if (r && ++empty_regions > 1) drop_region(r);
}

/* --- Separately mapped blocks -------------------------------------------- */
/* `prev` holds the distance from the start of the mapping, / UNIT. */
static struct chunk *map_alloc(size_t size, size_t align)
{
    size_t total = ALIGN_UP(size + align, PAGE);
    char *base = map_pages(0, total);
    if (!base) return 0;
    struct chunk *c = CHUNK(ALIGN_UP(base + HEADER, align));
    /* Give pages in front of a strongly aligned block back. */
    size_t skip = ((uintptr_t)c & ~(uintptr_t)(PAGE - 1)) - (uintptr_t)base;
    if (skip) SC(SYS_munmap, base, skip), base += skip, total -= skip;
    size_t offset = (size_t)((char *)c - base);
    c->prev = (uint32_t)(offset / UNIT);
    set(c, (total - offset) | USED | MAPPED);
    __atomic_add_fetch(&info.hblks, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&info.hblkhd, total, __ATOMIC_RELAXED);
    return c;
}
static char *mapping(struct chunk *c, size_t *total)
{
    size_t offset = (size_t)c->prev * UNIT;
    char *base = (char *)c - offset;
    if ((uintptr_t)base % PAGE || offset >= PAGE)
        corrupt("malloc: heap corrupted (block header overwritten)");
    *total = offset + SIZE(c);
    return base;
}
static void map_free(struct chunk *c)
{
    size_t total;
    char *base = mapping(c, &total);
    __atomic_sub_fetch(&info.hblks, 1, __ATOMIC_RELAXED);
    __atomic_sub_fetch(&info.hblkhd, total, __ATOMIC_RELAXED);
    SC(SYS_munmap, base, total);
}
/* Grows or shrinks without moving; 0 if there is no room. */
static int map_resize(struct chunk *c, size_t size)
{
    size_t total, offset = (size_t)c->prev * UNIT;
    char *base = mapping(c, &total);
    size_t want = ALIGN_UP(offset + size, PAGE);
    if (want < total) {
        SC(SYS_munmap, base + want, total - want);
    } else if (want > total) {
        void *more = map_pages(base + total, want - total);
        if (more != base + total) {
            if (more) SC(SYS_munmap, more, want - total);
            return 0;
        }
    }
    __atomic_add_fetch(&info.hblkhd, want - total, __ATOMIC_RELAXED);
    set(c, (want - offset) | USED | MAPPED);
    return 1;
}

/* --- Per-thread cache ---------------------------------------------------- */
#define CACHE_MAX (UNIT * (TCACHE_BINS - 1))    /* chunk size */
#define CACHE_DEPTH 24

static void *cache_get(size_t size)
{
    struct __pthread *self = __self();
    struct tcache_entry *e = self->cache[size / UNIT];
    if (!e) return 0;
    struct chunk *c = CHUNK(e);
    if (unlikely(c->check != hash(c, c->size) || !(c->size & CACHED)))
        corrupt("malloc: heap corrupted (freed block was modified)");
    self->cache[size / UNIT] = e->next;
    self->cache_count[size / UNIT]--;
    c->size &= ~(size_t)CACHED;
    return e;
}
static void cache_flush(struct __pthread *self, unsigned bin, unsigned keep)
{
    heap_enter();
    while (self->cache_count[bin] > keep) {
        struct tcache_entry *e = self->cache[bin];
        self->cache[bin] = e->next;
        self->cache_count[bin]--;
        struct chunk *c = CHUNK(e);
        verify(c);
        c->size &= ~(size_t)CACHED;
        heap_free(c);
    }
    heap_leave();
}
static int cache_put(struct chunk *c)
{
    struct __pthread *self = __self();
    unsigned bin = (unsigned)(SIZE(c) / UNIT);
    if (self->cache_off) return 0;
    if (self->cache_count[bin] >= CACHE_DEPTH) cache_flush(self, bin, CACHE_DEPTH / 2);
    /* Finds overruns close to the bug; the neighbour's header is only stable
     * without the lock while there is a single thread. */
    if (!__libc.threaded) verify(NEXT(c));
    c->size |= CACHED;
    struct tcache_entry *e = BLOCK(c);
    e->next = self->cache[bin];
    self->cache[bin] = e;
    self->cache_count[bin]++;
    return 1;
}
void __malloc_thread_exit(struct __pthread *self)
{
    self->cache_off = 1;                /* later free() calls go to the heap */
    for (unsigned i = 0; i < TCACHE_BINS; i++)
        if (self->cache_count[i]) cache_flush(self, i, 0);
}

/* --- Public functions ---------------------------------------------------- */
static size_t chunk_size(size_t n)
{
    size_t size = ALIGN_UP(n + HEADER, UNIT);
    return size < MIN_CHUNK ? MIN_CHUNK : size;
}
static void *no_memory(void)
{
    errno = ENOMEM;
    return 0;
}

void *malloc(size_t n)
{
    void *p;
    struct chunk *c;
    if (unlikely(n > PTRDIFF_MAX - 2 * PAGE)) return no_memory();
    size_t size = chunk_size(n);
    if (size <= CACHE_MAX && (p = cache_get(size))) return p;
    if (size >= MMAP_LIMIT) {
        c = map_alloc(size, UNIT);
    } else {
        heap_enter();
        c = heap_alloc(size);
        heap_leave();
    }
    return c ? BLOCK(c) : no_memory();
}

void free(void *p)
{
    if (!p) return;
    int saved = errno;
    struct chunk *c = user_chunk(p);
    if (c->size & MAPPED) {
        map_free(c);
    } else if (SIZE(c) > CACHE_MAX || !cache_put(c)) {
        heap_enter();
        heap_free(c);
        heap_leave();
    }
    errno = saved;
}

void *calloc(size_t n, size_t size)
{
    size_t total;
    if (__builtin_mul_overflow(n, size, &total)) return no_memory();
    void *p = malloc(total);
    if (p && !(CHUNK(p)->size & MAPPED)) memset(p, 0, total);   /* maps are zero */
    return p;
}

void *realloc(void *p, size_t n)
{
    if (!p) return malloc(n);
    if (n > PTRDIFF_MAX - 2 * PAGE) return no_memory();
    struct chunk *c = user_chunk(p);
    size_t size = chunk_size(n), have = SIZE(c);
    if (c->size & MAPPED) {
        if (size >= MMAP_LIMIT / 2 && map_resize(c, size)) return p;
    } else if (size < MMAP_LIMIT) {
        if (size <= have && have - size < MIN_CHUNK) return p;
        heap_enter();
        struct chunk *next = NEXT(c);
        verify(next);
        if (size > have && !(next->size & USED) && have + SIZE(next) >= size) {
            list_remove(next);
            set(c, (have + SIZE(next)) | (c->size & STATE));
            NEXT(c)->prev = 0;
        }
        if (SIZE(c) >= size) {
            trim(c, size);
            info.uordblks += SIZE(c) - have;
            heap_leave();
            return p;
        }
        heap_leave();
    }
    void *fresh = malloc(n);
    if (!fresh) return 0;
    size_t old = have - HEADER;
    memcpy(fresh, p, old < n ? old : n);
    free(p);
    return fresh;
}
void *reallocarray(void *p, size_t n, size_t size)
{
    size_t total;
    return __builtin_mul_overflow(n, size, &total) ? no_memory() : realloc(p, total);
}

void *memalign(size_t align, size_t n)
{
    if (!align || (align & (align - 1))) {
        errno = EINVAL;
        return 0;
    }
    if (align <= UNIT) return malloc(n);
    if (n > PTRDIFF_MAX - 2 * PAGE || align > PTRDIFF_MAX - 2 * PAGE - n) return no_memory();
    size_t size = chunk_size(n), room = size + align + MIN_CHUNK;
    struct chunk *c;
    if (room >= MMAP_LIMIT) {
        c = map_alloc(size, align);
        return c ? BLOCK(c) : no_memory();
    }
    heap_enter();
    if ((c = heap_alloc(room))) {
        uintptr_t block = ALIGN_UP(BLOCK(c), align);
        size_t front = block - (uintptr_t)BLOCK(c), have = SIZE(c);
        if (front) {
            /* The part in front must be able to live as a chunk. */
            if (front < MIN_CHUNK) front += align;
            struct chunk *head = c;
            c = (struct chunk *)((char *)head + front);
            c->size = 0;
            c->prev = 0;
            set(c, (have - front) | USED);
            set(head, front | (head->size & STATE));
            heap_free(head);
        }
        size_t before = SIZE(c);
        trim(c, size);
        info.uordblks -= before - SIZE(c);
    }
    heap_leave();
    return c ? BLOCK(c) : no_memory();
}
void *aligned_alloc(size_t align, size_t n) { return memalign(align, n); }
void *valloc(size_t n) { return memalign(PAGE, n); }
int posix_memalign(void **result, size_t align, size_t n)
{
    if (align < sizeof(void *) || (align & (align - 1))) return EINVAL;
    int saved = errno;
    void *p = memalign(align, n);
    errno = saved;
    if (!p) return ENOMEM;
    *result = p;
    return 0;
}

size_t malloc_usable_size(void *p) { return p ? SIZE(user_chunk(p)) - HEADER : 0; }
int malloc_trim(size_t pad)
{
    (void)pad;
    int released = 0;
    __malloc_thread_exit(__self());
    __self()->cache_off = 0;
    heap_enter();
    for (struct region *r = regions, *next; r; r = next) {
        next = r->next;
        struct chunk *c = FIRST_CHUNK(r);
        if (!(c->size & USED) && region_of_whole(c)) drop_region(r), released = 1;
    }
    heap_leave();
    return released;
}
struct mallinfo2 mallinfo2(void)
{
    heap_enter();
    struct mallinfo2 copy = info;
    heap_leave();
    return copy;
}
void __malloc_fork(int stage)
{
    if (!stage) lock(&heap_lock);
    else if (stage == 1) unlock(&heap_lock);
    else heap_lock = 0;
}
