/* Checks the host harness itself: blocking, timeouts, deferred work. */
#include <kernel/ktest.h>
#include <kernel/sched.h>
#include <kernel/sync.h>

static struct waitq queue = WAITQ_INIT(queue);
static int value;

static void producer(void *arg)
{
    msleep(50);
    value = *(int *)arg;
    waitq_wake_all(&queue);
}
KTEST(shim_threads)
{
    int number = 7;
    u64 start = ktime_ns();
    value = 0;
    kthread_create("producer", producer, &number);
    KEXPECT_EQ(wait_event_interruptible(&queue, value != 0), 0);
    KEXPECT_EQ(value, 7);
    KEXPECT(ktime_ns() - start >= 50 * NSEC_PER_MSEC);
    KEXPECT_EQ(wait_event_timeout(&queue, value == 99, NSEC_PER_SEC), -ETIMEDOUT);
}
static int work_runs;
static void work_fn(struct work *w) { work_runs++; }
KTEST(shim_work)
{
    struct work w;
    work_init(&w, work_fn);
    work_runs = 0;
    work_queue(&w);
    work_queue(&w);
    work_flush();
    KEXPECT_EQ(work_runs, 1);
}
static struct mutex lock = MUTEX_INIT(lock);
static int order;
static void contender(void *arg)
{
    mutex_lock(&lock);
    order = 2;
    mutex_unlock(&lock);
}
KTEST(shim_mutex)
{
    mutex_lock(&lock);
    kthread_create("contender", contender, NULL);
    order = 1;
    msleep(10);
    KEXPECT_EQ(order, 1);
    mutex_unlock(&lock);
    msleep(10);
    KEXPECT_EQ(order, 2);
}
