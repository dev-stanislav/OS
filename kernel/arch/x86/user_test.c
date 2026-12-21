/* Real user mode: two threads of a made-up process run a small program
 * (user_test.asm) in ring 3.  Covers the first user frame, C-ABI arguments,
 * int 0x80, preemption by the tick, TLS and per-thread FPU/SSE state. */
#include <arch/x86.h>
#include <kernel/arch.h>
#include <kernel/internal.h>
#include <kernel/ktest.h>
#include <kernel/process.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>

#define CODE ((vaddr_t)0x00400000)
#define DATA ((vaddr_t)0x00500000)
#define STACKS ((vaddr_t)0x00700000)
#define TEST_KIND 15            /* an unused sysinfo kind, for the exit path */

extern const u8 user_test_code[], user_test_code_end[];

struct slot {
    u32 ping, nosys, tls, fpu;
    u64 regs;
    u32 stop, progress;
};
static struct process test_proc;
static volatile int exits, setup_errors;

static ssize_t exit_provider(void *buf, size_t size, uintptr_t arg)
{
    (void)buf, (void)size, (void)arg;
    if (current->proc != &test_proc) return -EINVAL;
    exits++;
    thread_exit(0);
}

static void user_thread(void *arg)
{
    uintptr_t index = (uintptr_t)arg, slot = DATA + index * sizeof(struct slot);
    struct trapframe tf;
    arch_user_frame_init(&tf, CODE, 0);
    if (arch_user_call(&tf, CODE, STACKS + (index + 1) * 0x10000, 0, 1, &slot)) {
        setup_errors++;
        thread_exit(1);
    }
    arch_enter_user(&tf);
}

KTEST(user_mode_threads)
{
    const u32 rw = PROT_READ | PROT_WRITE;
    struct vmspace *vm = vmspace_create();
    KEXPECT(!IS_ERR(vm));
    memset(&test_proc, 0, sizeof(test_proc));
    strlcpy(test_proc.name, "ktest-user", sizeof(test_proc.name));
    list_init(&test_proc.threads);
    list_init(&test_proc.children);
    waitq_init(&test_proc.child_wait);
    test_proc.vm = vm;
    exits = setup_errors = 0;

    /* The test thread prepares the address space through its own process. */
    kernel_process.vm = vm;
    vm_activate(vm);
    vaddr_t code = CODE, data = DATA;
    size_t code_size = (size_t)(user_test_code_end - user_test_code);
    int error = vm_map_anon(vm, &code, PAGE_SIZE, rw, MAP_PRIVATE | MAP_FIXED);
    if (!error) error = copy_to_user((void *)CODE, user_test_code, code_size);
    if (!error) error = vm_protect(vm, CODE, PAGE_SIZE, PROT_READ | PROT_EXEC);
    if (!error) error = vm_map_anon(vm, &data, PAGE_SIZE, rw, MAP_PRIVATE | MAP_FIXED);
    struct thread *threads[2] = {NULL, NULL};
    for (uintptr_t i = 0; i < 2 && !error; i++) {
        vaddr_t stack = STACKS + i * 0x10000;
        u32 tls_word = 0x7150 + (u32)i;
        vaddr_t tls = DATA + 0x800 + i * 16;
        error = vm_map_anon(vm, &stack, 0x10000, rw, MAP_PRIVATE | MAP_FIXED);
        if (!error) error = copy_to_user((void *)tls, &tls_word, sizeof(tls_word));
        if (error) break;
        struct thread *t = thread_create(&test_proc, "ktest-user", user_thread, (void *)i);
        if (IS_ERR(t) || arch_thread_user_init(t, NULL)) {
            error = -ENOMEM;
            break;
        }
        arch_set_tls(t, tls);
        threads[i] = t;
    }
    if (!error) error = sysinfo_register(TEST_KIND, exit_provider);
    if (error) {
        ktest_fail(__FILE__, __LINE__, "setup failed: %d", error);
    } else {
        KEXPECT_EQ(test_proc.nthreads, 2);
        KEXPECT(threads[0]->tid > 0 && threads[0]->tid < 0x40000000);
        thread_wake(threads[0]);
        thread_wake(threads[1]);

        /* Both spin in user mode without ever entering the kernel on their
         * own: this sleep only ends on time if the tick preempts them. */
        u64 start = ktime_ns();
        msleep(120);
        u64 elapsed = ktime_ns() - start;
        struct slot slots[2];
        int copied = copy_from_user(slots, (void *)DATA, sizeof(slots));
        u32 stop = 1;
        for (unsigned i = 0; i < 2; i++)
            error |= copy_to_user((void *)(DATA + i * sizeof(struct slot) +
                                           offsetof(struct slot, stop)), &stop, sizeof(stop));
        for (int i = 0; i < 250 && exits < 2; i++) msleep(4);
        struct slot final[2];
        copied |= copy_from_user(final, (void *)DATA, sizeof(final));
        sysinfo_unregister(TEST_KIND);
        if (exits == 2) {
            KEXPECT_EQ(copied | error, 0);
            KEXPECT_EQ(setup_errors, 0);
            KEXPECT(elapsed < 250 * NSEC_PER_MSEC);
            /* Each got a share of the CPU while both were spinning. */
            KEXPECT(slots[0].progress > 100 && slots[1].progress > 100);
            for (unsigned i = 0; i < 2; i++) {
                KEXPECT_EQ(final[i].ping, SYS_PING_MAGIC);
                KEXPECT_EQ((s32)final[i].nosys, -ENOSYS);
                KEXPECT_EQ(final[i].tls, 0x7150 + i);
                KEXPECT_EQ(final[i].fpu, 1);    /* xmm0 survived every switch */
                KEXPECT_EQ(final[i].regs, 0);   /* no kernel values at entry */
            }
            KEXPECT_EQ(test_proc.nthreads, 0);
            KEXPECT(list_empty(&test_proc.threads));
            KEXPECT(vm->resident >= 4);
        } else {
            ktest_fail(__FILE__, __LINE__, "user threads did not finish (%d of 2)", exits);
        }
    }
    work_flush();                               /* dead threads are reaped */
    kernel_process.vm = NULL;
    vm_activate(NULL);
    if (exits == 2 || error) vmspace_put(vm);   /* else: still in use, leak it */
}
