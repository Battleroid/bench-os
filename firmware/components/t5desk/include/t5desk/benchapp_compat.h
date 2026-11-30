/* Included first into every native app's file (bench_app_elf). A loaded app can't use thread-local
 * variables (the loader has no thread-local storage for it), and picolibc's errno is one: so errno
 * here is the firmware's, through a function. */
#pragma once
#include <errno.h>
#ifdef __cplusplus
extern "C" {
#endif
int *bench_errno(void);
#ifdef __cplusplus
}
#endif
#undef errno
#define errno (*bench_errno())
