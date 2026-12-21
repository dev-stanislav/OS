/* waitpid(2) and resource usage. */
#include "proc.h"

#include <kernel/string.h>

static struct timeval ns_to_timeval(u64 ns)
{
    return (struct timeval){(s64)(ns / NSEC_PER_SEC), (s64)(ns % NSEC_PER_SEC / NSEC_PER_USEC)};
}

/* The scheduler counts switches but not why they happened: all of them are
 * reported as voluntary. */
static void fill_rusage(struct rusage *ru, u64 user, u64 system, u64 maxrss_pages, u64 faults,
                        u64 switches, u64 read_bytes, u64 write_bytes)
{
    memset(ru, 0, sizeof(*ru));
    ru->ru_utime = ns_to_timeval(user);
    ru->ru_stime = ns_to_timeval(system);
    ru->ru_maxrss = (s64)(maxrss_pages * (PAGE_SIZE / 1024));
    ru->ru_minflt = (s64)faults;
    ru->ru_inblock = (s64)(read_bytes / 512);
    ru->ru_oublock = (s64)(write_bytes / 512);
    ru->ru_nvcsw = (s64)switches;
}

/* Everything `p` and the descendants it waited for have used. */
static void usage_total(struct process *p, struct rusage *ru)
{
    struct proc_ext *px = PX(p);
    u64 user, system;
    process_times(p, &user, &system);
    process_sample_rss(p);
    fill_rusage(ru, user + p->children_user_ns, system + p->children_system_ns,
                MAX(px->maxrss, px->kids.maxrss), p->page_faults + px->kids.faults,
                process_switches(p) + px->kids.switches, p->read_bytes + px->kids.read_bytes,
                p->write_bytes + px->kids.write_bytes);
}

static bool wait_matches(const struct process *me, const struct process *child, int pid)
{
    if (pid > 0) return child->pid == pid;
    if (pid == 0) return child->pgid == me->pgid;
    return pid == -1 || child->pgid == -pid;
}

/* A child with something to report, or NULL; *any tells whether a matching
 * child exists at all.  A reported stop or continue is consumed. */
static struct process *wait_pick(struct process *me, int pid, int options, bool *any,
                                 int *status)
{
    struct process *child;
    *any = false;
    list_for_each(child, &me->children, sibling) {
        if (!wait_matches(me, child, pid)) continue;
        *any = true;
        if (child->zombie) {
            *status = child->exit_status;
            return child;
        }
        if ((options & WUNTRACED) && child->stopped && !child->stop_reported) {
            child->stop_reported = true;
            *status = (child->stop_signal << 8) | 0x7f;
            return child;
        }
        if ((options & WCONTINUED) && child->continued) {
            child->continued = false;
            *status = 0xffff;
            return child;
        }
    }
    return NULL;
}

SYSCALL4(waitpid, int, pid, int __user *, ustatus, int, options, struct rusage __user *, uru)
{
    struct process *me = current_proc, *child = NULL;
    struct proc_ext *px = PX(me);
    struct rusage ru;
    int status = 0;
    bool any = false;
    if (options & ~(WNOHANG | WUNTRACED | WCONTINUED)) return -EINVAL;
    int r = wait_event_interruptible(
        &me->child_wait,
        (child = wait_pick(me, pid, options, &any, &status)) || !any || (options & WNOHANG));
    if (!child) return !any ? -ECHILD : r ? -ERESTARTSYS : 0;

    int result = child->pid;
    usage_total(child, &ru);
    if (child->zombie) {
        struct proc_ext *cx = PX(child);
        u64 user, system;
        process_times(child, &user, &system);
        me->children_user_ns += user + child->children_user_ns;
        me->children_system_ns += system + child->children_system_ns;
        px->kids.maxrss = MAX(px->kids.maxrss, MAX(cx->maxrss, cx->kids.maxrss));
        px->kids.faults += child->page_faults + cx->kids.faults;
        px->kids.switches += cx->dead_switches + cx->kids.switches;
        px->kids.read_bytes += child->read_bytes + cx->kids.read_bytes;
        px->kids.write_bytes += child->write_bytes + cx->kids.write_bytes;
        process_reap(child);
    }
    /* The child is gone even if the caller's pointers are bad, as elsewhere. */
    if (ustatus && copy_to_user(ustatus, &status, sizeof(status))) return -EFAULT;
    if (uru && copy_to_user(uru, &ru, sizeof(ru))) return -EFAULT;
    return result;
}

SYSCALL2(getrusage, int, who, struct rusage __user *, uru)
{
    struct process *p = current_proc;
    struct proc_ext *px = PX(p);
    struct rusage ru;
    u64 user, system;
    if (who == RUSAGE_SELF) {
        process_times(p, &user, &system);
        process_sample_rss(p);
        fill_rusage(&ru, user, system, px->maxrss, p->page_faults, process_switches(p),
                    p->read_bytes, p->write_bytes);
    } else if (who == RUSAGE_CHILDREN) {
        fill_rusage(&ru, p->children_user_ns, p->children_system_ns, px->kids.maxrss,
                    px->kids.faults, px->kids.switches, px->kids.read_bytes,
                    px->kids.write_bytes);
    } else {
        return -EINVAL;
    }
    return copy_to_user(uru, &ru, sizeof(ru)) ? -EFAULT : 0;
}
