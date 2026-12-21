/* Memory system calls: mmap, munmap, mprotect, msync. */
#include "proc.h"

#include <kernel/file.h>
#include <kernel/vfs.h>

#define MAP_KNOWN (MAP_SHARED | MAP_PRIVATE | MAP_FIXED | MAP_ANONYMOUS | MAP_STACK)
#define PROT_ALL (PROT_READ | PROT_WRITE | PROT_EXEC)

/* Memory is never writable and executable at the same time: code that is
 * generated at run time is written first and then switched with mprotect. */
static bool writable_code(u32 prot) { return (prot & PROT_WRITE) && (prot & PROT_EXEC); }

SYSCALL6(mmap, vaddr_t, addr, size_t, len, u32, prot, u32, flags, int, fd, uintptr_t, pgoff)
{
    struct vmspace *vm = current_proc->vm;
    u32 sharing = flags & (MAP_SHARED | MAP_PRIVATE);
    if (!len || len > USER_END || (flags & ~(u32)MAP_KNOWN) || (prot & ~(u32)PROT_ALL) ||
        (sharing != MAP_SHARED && sharing != MAP_PRIVATE))
        return -EINVAL;
    if ((flags & MAP_FIXED) && !IS_ALIGNED(addr, PAGE_SIZE)) return -EINVAL;
    if (writable_code(prot)) return -EACCES;
    len = ALIGN_UP(len, PAGE_SIZE);
    int r;
    if (flags & MAP_ANONYMOUS) {
        r = vm_map_anon(vm, &addr, len, prot, flags);
        return r ? r : (long)addr;
    }

    u64 offset = (u64)pgoff << PAGE_SHIFT;
    if (offset >> PAGE_SHIFT != pgoff || offset + len < offset) return -EOVERFLOW;
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    u32 mode = f->flags & O_ACCMODE;
    flags &= MAP_SHARED | MAP_PRIVATE | MAP_FIXED;
    if (mode == O_WRONLY || ((flags & MAP_SHARED) && (prot & PROT_WRITE) && mode != O_RDWR)) {
        r = -EACCES;
    } else if ((prot & PROT_EXEC) && f->path.mnt && (f->path.mnt->flags & MS_NOEXEC)) {
        r = -EPERM;
    } else if (f->ops->mmap) {
        r = f->ops->mmap(f, vm, &addr, len, prot, flags, offset);       /* devices, shm */
    } else if (f->vnode && S_ISREG(f->vnode->mode)) {
        /* Pages behind the end of the file read as zeroes. */
        u64 size = f->vnode->size;
        u64 bytes = offset < size ? MIN((u64)len, size - offset) : 0;
        r = vm_map_file(vm, &addr, len, prot, flags, f, offset, bytes);
    } else {
        r = -ENODEV;
    }
    file_put(f);
    return r ? r : (long)addr;
}

SYSCALL2(munmap, vaddr_t, addr, size_t, len)
{
    if (!len || len > USER_END || !IS_ALIGNED(addr, PAGE_SIZE)) return -EINVAL;
    return vm_unmap(current_proc->vm, addr, ALIGN_UP(len, PAGE_SIZE));
}

SYSCALL3(mprotect, vaddr_t, addr, size_t, len, u32, prot)
{
    if (len > USER_END || !IS_ALIGNED(addr, PAGE_SIZE) || (prot & ~(u32)PROT_ALL)) return -EINVAL;
    if (writable_code(prot)) return -EACCES;
    if (!len) return 0;
    return vm_protect(current_proc->vm, addr, ALIGN_UP(len, PAGE_SIZE), prot);
}

/* Shared file mappings are read-only views and shared memory has no file
 * behind it, so there is never anything to write back: only the arguments
 * are checked. */
SYSCALL3(msync, vaddr_t, addr, size_t, len, int, flags)
{
    struct vmspace *vm = current_proc->vm;
    if ((flags != MS_ASYNC && flags != MS_SYNC) || !IS_ALIGNED(addr, PAGE_SIZE) ||
        len > USER_END || addr >= USER_END || len > USER_END - addr)
        return -EINVAL;
    vaddr_t end = addr + ALIGN_UP(len, PAGE_SIZE), covered = addr;
    struct vm_area *a;
    mutex_lock(&vm->lock);
    list_for_each(a, &vm->areas, node) {
        if (a->end <= covered) continue;
        if (a->start > covered || covered >= end) break;
        covered = a->end;
    }
    mutex_unlock(&vm->lock);
    return covered >= end ? 0 : -ENOMEM;
}
