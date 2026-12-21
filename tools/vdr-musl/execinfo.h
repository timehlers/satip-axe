#pragma once
// No libc backtrace API on musl. Leave diagnostic traces empty.
static inline int backtrace(void **, int) { return 0; }
static inline char **backtrace_symbols(void *const *, int) { return nullptr; }
