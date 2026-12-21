/* Configuration of the Tiny C Compiler for MiniOS; tcc.h includes it.
 *
 * ONE_SOURCE=0 and TCC_TARGET_I386 or TCC_TARGET_X86_64 come from the command
 * line.  The same sources also build a cross compiler that runs on Linux
 * (userspace/ports/tests). */
#ifndef TCC_MINIOS_CONFIG_H
#define TCC_MINIOS_CONFIG_H

#define TCC_VERSION "0.9.27"
#define TCC_TARGET_MINIOS 1
#define CONFIG_TCC_STATIC 1             /* no <dlfcn.h> */

/* {B} is CONFIG_TCCDIR or the directory given with -B. */
#ifndef CONFIG_TCCDIR
#define CONFIG_TCCDIR "/Developer/lib"
#endif
#define CONFIG_TCC_SYSINCLUDEPATHS "{B}/../include"
#define CONFIG_TCC_LIBPATHS "{B}"
#define CONFIG_TCC_CRTPREFIX "{B}"

#endif
