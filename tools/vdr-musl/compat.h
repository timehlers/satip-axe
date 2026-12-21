#pragma once
#include <limits.h>
#include <stdlib.h>
#define ACCESSPERMS 0777
#define canonicalize_file_name(path) realpath(path, nullptr)
#define PTHREAD_MUTEX_ERRORCHECK_NP PTHREAD_MUTEX_ERRORCHECK
// musl has no configurable rwlock preference.
#define pthread_rwlockattr_setkind_np(attr, kind) ((void)0)
#define DEFFILEMODE 0666
#define __attribute_format_arg__(n) __attribute__((format_arg(n)))
typedef int (*__compar_fn_t)(const void *, const void *);
// VDR uses this check only to choose readdir over readdir_r.
#define __GLIBC_PREREQ(major, minor) 1
