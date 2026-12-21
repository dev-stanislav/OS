/* Included before every kernel file of these suites: collects initcalls in a
 * section the linker brackets with __start_/__stop_ symbols. */
#include <kernel/init.h>
#undef __INITCALL
#define __INITCALL(level, func)                                                \
    static const struct initcall __initcall_##func                             \
        __used __section("initcall_host") __aligned(sizeof(void *)) = {func, #func}
