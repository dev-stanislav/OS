/* kmalloc: small objects come from per-size slabs (one page each, managed
 * through its struct page), larger ones straight from the page allocator.
 *
 * Debug builds put a header in front of every small object and a canary
 * behind the requested size, poison freed memory, and panic with the caller's
 * address on overflow, double free or a write after free. */
#define LOG_CHANNEL "mm"
#include "buddy.h"
#include <arch/x86.h>
#include <kernel/internal.h>
#include <kernel/log.h>
#include <kernel/string.h>

static const u16 class_sizes[] = {16, 32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 2048};
#define CLASSES ARRAY_SIZE(class_sizes)
#define SLAB_MAX 2048

struct slab_class {
    list_t partial;             /* slabs with free objects */
    unsigned empty;             /* of those, completely free ones */
};
static struct slab_class classes[CLASSES];
static struct spinlock lock = SPINLOCK_INIT;

#ifdef CONFIG_DEBUG
struct debug_head {
    void *link;                 /* free list; the allocating caller when used */
    u32 magic, size;
} __aligned(16);
#define HEAD sizeof(struct debug_head)
#define TAIL 8
#define MAGIC_USED 0x4B4D4131u
#define MAGIC_FREE 0x46524545u
#define POISON_FREE 0x6B
#define POISON_NEW 0xA5
static const u8 canary[TAIL] = {0xDE, 0xAD, 0xC0, 0xDE, 0xFE, 0xED, 0xFA, 0xCE};
#else
#define HEAD 0
#define TAIL 0
#endif

void heap_init(void)
{
    for (unsigned i = 0; i < CLASSES; i++) list_init(&classes[i].partial);
}

static int class_for(size_t need)
{
    for (unsigned i = 0; i < CLASSES; i++)
        if (need <= class_sizes[i]) return (int)i;
    return -1;
}

static struct page *slab_new(unsigned index)
{
    struct page *page = page_alloc(0, 0);
    if (!page) return NULL;
    unsigned size = class_sizes[index];
    char *base = page_address(page);
#ifdef CONFIG_DEBUG
    memset(base, POISON_FREE, PAGE_SIZE);
#endif
    void *list = NULL;
    for (unsigned off = (PAGE_SIZE / size) * size; off >= size; off -= size) {
        void **object = (void **)(base + off - size);
#ifdef CONFIG_DEBUG
        ((struct debug_head *)object)->magic = MAGIC_FREE;
#endif
        *object = list;
        list = object;
    }
    page->flags |= PG_SLAB;
    page->__pad = (u8)index;
    page->priv = list;
    page->refcount = 0;                 /* objects in use */
    return page;
}

static void *slab_alloc(unsigned index)
{
    irqflags_t flags = spin_lock(&lock);
    struct slab_class *c = &classes[index];
    if (list_empty(&c->partial)) {
        spin_unlock(&lock, flags);
        struct page *fresh = slab_new(index);
        if (!fresh) return NULL;
        flags = spin_lock(&lock);
        list_push_back(&c->partial, &fresh->node);
        c->empty++;
    }
    struct page *page = list_first(&c->partial, struct page, node);
    void **object = page->priv;
    page->priv = *object;
    if (page->refcount++ == 0) c->empty--;
    if (!page->priv) list_remove(&page->node);          /* full */
    mm_heap_bytes += class_sizes[index];
    mm_alloc_count++;
    spin_unlock(&lock, flags);
    return object;
}

static void slab_free(struct page *page, void *raw)
{
    unsigned index = page->__pad;
    irqflags_t flags = spin_lock(&lock);
    struct slab_class *c = &classes[index];
    *(void **)raw = page->priv;
    if (!page->priv) list_push_front(&c->partial, &page->node);
    page->priv = raw;
    mm_heap_bytes -= class_sizes[index];
    mm_free_count++;
    bool release = false;
    if (--page->refcount == 0) {
        /* Keep one empty slab per size so that alloc/free pairs at the
         * boundary do not go to the page allocator every time. */
        if (c->empty) {
            list_remove(&page->node);
            release = true;
        } else {
            c->empty++;
        }
    }
    spin_unlock(&lock, flags);
    if (release) {
        page->flags &= ~PG_SLAB;
        page->refcount = 1;
        page->priv = NULL;
        page_free(page, 0);
    }
}

#ifdef CONFIG_DEBUG
static void __noreturn heap_bug(const char *what, const void *ptr, void *caller)
{
    uintptr_t offset = 0;
    const char *name = ksym_lookup((uintptr_t)caller, &offset);
    panic("heap: %s, object %p, caller %p %s+%#lx", what, ptr, caller, name ?: "?",
          (unsigned long)offset);
}
#endif

static void *large_alloc(size_t size)
{
    unsigned order = 0;
    while ((PAGE_SIZE << order) < size && order <= MAX_ORDER) order++;
    if (order > MAX_ORDER) {
        /* Too big to be contiguous.  vmalloc needs thread context. */
        return in_interrupt() ? NULL : vmalloc(size);
    }
    struct page *page = page_alloc(order, 0);
    if (!page) return NULL;
    page->flags |= PG_LARGE;
    page->priv = (void *)size;
    char *p = page_address(page);
#ifdef CONFIG_DEBUG
    size_t slack = MIN((PAGE_SIZE << order) - size, (size_t)TAIL);
    memcpy(p + size, canary, slack);
#endif
    irqflags_t flags = irq_save();
    mm_heap_bytes += PAGE_SIZE << order;
    mm_alloc_count++;
    irq_restore(flags);
    return p;
}

void *kmalloc(size_t size)
{
    if (!size) size = 1;
    if (size > SLAB_MAX - HEAD - TAIL) return large_alloc(size);
    char *raw = slab_alloc((unsigned)class_for(size + HEAD + TAIL));
    if (!raw) return NULL;
#ifdef CONFIG_DEBUG
    struct debug_head *head = (struct debug_head *)raw;
    unsigned room = class_sizes[class_for(size + HEAD + TAIL)] - HEAD;
    if (head->magic != MAGIC_FREE)
        heap_bug("free list corrupted", raw + HEAD, __builtin_return_address(0));
    for (unsigned i = 0; i < room; i++)
        if ((u8)raw[HEAD + i] != POISON_FREE)
            heap_bug("written after free", raw + HEAD, __builtin_return_address(0));
    head->magic = MAGIC_USED;
    head->size = (u32)size;
    head->link = __builtin_return_address(0);
    memset(raw + HEAD, POISON_NEW, size);
    memcpy(raw + HEAD + size, canary, TAIL);
#endif
    return raw + HEAD;
}

void kfree(const void *ptr)
{
    if (!ptr) return;
    if (vmalloc_owns(ptr)) {
        vfree(ptr);
        return;
    }
    struct page *page = is_direct_mapped(ptr) ? phys_to_page(virt_to_phys(ptr)) : NULL;
    if (!page) panic("kfree: %p is not heap memory", ptr);
    if (page->flags & PG_SLAB) {
        char *raw = (char *)ptr - HEAD;
        unsigned size = class_sizes[page->__pad];
        if (((uintptr_t)raw & (PAGE_SIZE - 1)) % size)
            panic("kfree: %p does not point at an object", ptr);
#ifdef CONFIG_DEBUG
        struct debug_head *head = (struct debug_head *)raw;
        void *caller = __builtin_return_address(0);
        if (head->magic == MAGIC_FREE) heap_bug("double free", ptr, caller);
        if (head->magic != MAGIC_USED || head->size > size - HEAD - TAIL)
            heap_bug("header overwritten (underflow)", ptr, caller);
        if (memcmp(raw + HEAD + head->size, canary, TAIL))
            heap_bug("buffer overflow", ptr, head->link);
        head->magic = MAGIC_FREE;
        memset(raw + HEAD, POISON_FREE, size - HEAD);
#endif
        slab_free(page, raw);
        return;
    }
    if (!(page->flags & PG_LARGE) || ((uintptr_t)ptr & (PAGE_SIZE - 1)))
        panic("kfree: %p is not an allocated object (double free?)", ptr);
#ifdef CONFIG_DEBUG
    size_t size = (size_t)page->priv;
    size_t slack = MIN((PAGE_SIZE << page->order) - size, (size_t)TAIL);
    if (memcmp((const char *)ptr + size, canary, slack))
        heap_bug("buffer overflow", ptr, __builtin_return_address(0));
#endif
    irqflags_t flags = irq_save();
    mm_heap_bytes -= PAGE_SIZE << page->order;
    mm_free_count++;
    irq_restore(flags);
    page->flags &= ~PG_LARGE;
    page_free(page, page->order);
}

size_t ksize(const void *ptr)
{
    if (!ptr) return 0;
    if (vmalloc_owns(ptr)) return vmalloc_size(ptr);
    struct page *page = is_direct_mapped(ptr) ? phys_to_page(virt_to_phys(ptr)) : NULL;
    if (!page) panic("ksize: %p is not heap memory", ptr);
#ifdef CONFIG_DEBUG
    /* Exactly what was asked for, or the canary would be useless. */
    if (page->flags & PG_SLAB) return ((const struct debug_head *)ptr - 1)->size;
    return (size_t)page->priv;
#else
    if (page->flags & PG_SLAB) return class_sizes[page->__pad];
    return PAGE_SIZE << page->order;
#endif
}

void *kzalloc(size_t size)
{
    void *p = kmalloc(size);
    if (p) memset(p, 0, size);
    return p;
}

void *kcalloc(size_t n, size_t size)
{
    size_t total;
    if (__builtin_mul_overflow(n, size, &total)) return NULL;
    return kzalloc(total);
}

void *krealloc(void *ptr, size_t size)
{
    if (!ptr) return kmalloc(size);
    if (!size) {
        kfree(ptr);
        return NULL;
    }
    size_t old = ksize(ptr);
#ifndef CONFIG_DEBUG
    if (size <= old && !vmalloc_owns(ptr)) return ptr;  /* fits in place */
#endif
    void *p = kmalloc(size);
    if (!p) return NULL;
    memcpy(p, ptr, MIN(old, size));
    kfree(ptr);
    return p;
}

char *kstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = kmalloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

char *kasprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *p = kmalloc((size_t)n + 1);
    if (!p) return NULL;
    va_start(ap, fmt);
    vsnprintf(p, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return p;
}
