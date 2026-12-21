/* Access to the memory of the current process.  The copying itself is in
 * usercopy.asm; a fault there is resolved by vm_fault() or ends the copy. */
#include <arch/x86.h>
#include <kernel/string.h>
#include <kernel/vm.h>

bool access_ok(const void __user *ptr, size_t n)
{
    uintptr_t start = (uintptr_t)ptr;
    return n == 0 || (start >= USER_START && start < USER_END && n <= USER_END - start);
}

int copy_from_user(void *dst, const void __user *src, size_t n)
{
    if (!access_ok(src, n)) return -EFAULT;
    size_t left = n ? arch_user_copy(dst, src, n) : 0;
    if (!left) return 0;
    /* Never leave uninitialised kernel memory behind a failed copy. */
    memset((char *)dst + (n - left), 0, left);
    return -EFAULT;
}

int copy_to_user(void __user *dst, const void *src, size_t n)
{
    if (!access_ok(dst, n)) return -EFAULT;
    return n && arch_user_copy(dst, src, n) ? -EFAULT : 0;
}

int clear_user(void __user *dst, size_t n)
{
    if (!access_ok(dst, n)) return -EFAULT;
    return n && arch_user_clear(dst, n) ? -EFAULT : 0;
}

ssize_t strncpy_from_user(char *dst, const char __user *src, size_t size)
{
    uintptr_t start = (uintptr_t)src;
    if (start < USER_START || start >= USER_END) return -EFAULT;
    if (!size) return -ENAMETOOLONG;
    size_t max = MIN(size, (size_t)(USER_END - start));
    ssize_t n = arch_user_strncpy(dst, src, max);
    if (n < 0) return -EFAULT;
    if ((size_t)n < max) return n;
    /* No terminator: the buffer is too small, or user space ended. */
    return max < size ? -EFAULT : -ENAMETOOLONG;
}
