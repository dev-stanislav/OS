/* Runner for the in-kernel tests; the protocol is described in ktest.h. */
#include <arch/cpu.h>
#include <kernel/internal.h>
#include <kernel/ktest.h>
#include <kernel/string.h>

extern const struct ktest __ktest_start[], __ktest_end[];
static const char *running;
static unsigned failures;

static void report(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line) - 1, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof(line) - 2) n = sizeof(line) - 2;
    line[n++] = '\n';
    irqflags_t flags = irq_save();
    log_emit(LOG_INFO, line, (size_t)n);
    irq_restore(flags);
}

void ktest_fail(const char *file, int line, const char *fmt, ...)
{
    char text[300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    report("[KTEST] FAIL %s: %s:%d: %s", running ?: "?", file, line, text);
    failures++;
}

int ktest_run_all(const char *prefix)
{
    unsigned passed = 0, failed = 0;
    size_t prefix_len = prefix ? strlen(prefix) : 0;
    for (const struct ktest *t = __ktest_start; t < __ktest_end; t++) {
        if (prefix_len && strncmp(t->name, prefix, prefix_len)) continue;
        running = t->name;
        failures = 0;
        report("[KTEST] RUN %s", t->name);
        t->fn();
        current->sig_pending = 0;       /* tests may signal themselves */
        if (failures) {
            failed++;
        } else {
            passed++;
            report("[KTEST] PASS %s", t->name);
        }
        cond_resched();
    }
    running = NULL;
    report("[KTEST] DONE passed=%u failed=%u", passed, failed);
    return (int)failed;
}
