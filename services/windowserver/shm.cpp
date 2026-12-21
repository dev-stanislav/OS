// Client memory is mapped read-only and may be truncated behind our back.  The
// size is checked first; a later truncation makes the kernel deliver SIGBUS
// when we read, and the handler then replaces the mapping by zero pages so the
// read continues.  The loop notices the flag and disconnects the owner.
#include <errno.h>
#include <minios.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "server.h"

namespace ws {

namespace {
constexpr int kSlots = 8192;
struct Slot {
    volatile uintptr_t addr;
    volatile size_t size;
    volatile sig_atomic_t faulted;
};
Slot slots[kSlots];
volatile sig_atomic_t slotLimit = 0;    // slots below this may be in use
volatile sig_atomic_t anyFault = 0;

void onFault(int sig, siginfo_t* info, void*)
{
    uintptr_t at = (uintptr_t)info->si_addr;
    for (int i = 0; i < slotLimit; i++) {
        uintptr_t base = slots[i].addr;
        size_t size = slots[i].size;
        if (!base || at < base || at - base >= size) continue;
        void* p = mmap((void*)base, size, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        if (p == MAP_FAILED) break;
        slots[i].faulted = 1;
        anyFault = 1;
        return;                         // the instruction runs again and reads zeros
    }
    // Not ours: a real bug.  Fall back to the default action.
    struct sigaction dfl {};
    dfl.sa_handler = SIG_DFL;
    sigaction(sig, &dfl, nullptr);
}
}  // namespace

void installFaultHandler()
{
    struct sigaction sa {};
    sa.sa_sigaction = onFault;
    sa.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGBUS, &sa, nullptr);
    sigaction(SIGSEGV, &sa, nullptr);
}

bool mapShared(int fd, size_t size, Mapping* out)
{
    struct stat st;
    if (!size || fstat(fd, &st) < 0) return false;
    if (st.st_size < 0 || (uint64_t)st.st_size < size) {
        errno = EINVAL;
        return false;
    }
    int slot = -1;
    for (int i = 0; i < kSlots; i++)
        if (!slots[i].addr) {
            slot = i;
            break;
        }
    if (slot < 0) {
        errno = ENOMEM;
        return false;
    }
    void* p = mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) return false;
    slots[slot].faulted = 0;
    slots[slot].size = size;
    slots[slot].addr = (uintptr_t)p;    // last: the handler looks at addr first
    if (slot >= slotLimit) slotLimit = slot + 1;
    out->addr = p;
    out->size = size;
    out->slot = slot;
    return true;
}

void unmapShared(Mapping& m)
{
    if (!m.addr) return;
    if (m.slot >= 0) slots[m.slot].addr = 0;
    munmap(m.addr, m.size);
    m = Mapping{};
}

bool mappingFaulted(const Mapping& m)
{
    return m.slot >= 0 && slots[m.slot].faulted;
}

bool anyMappingFaulted()
{
    if (!anyFault) return false;
    anyFault = 0;
    return true;
}

int createShm(const char* name, size_t size)
{
    return minios_shm_create(name, size);
}

bool readFully(int fd, void* out, size_t size, size_t offset)
{
    char* p = (char*)out;
    while (size) {
        ssize_t n = pread(fd, p, size, (off_t)offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;       // shorter than announced
        p += n;
        offset += (size_t)n;
        size -= (size_t)n;
    }
    return true;
}

}  // namespace ws
