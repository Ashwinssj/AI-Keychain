// What the chip's C library (newlib) has and glibc lacks; forced into every file of the lwIP build.
#pragma once
#include <assert.h>
#include <stddef.h>
#include <sys/ioctl.h>
#include <sys/uio.h>
#undef SIOCATMARK                                // lwIP brings its own
#define iovec iovec                              // tells lwIP that the struct exists
#ifdef __cplusplus
extern "C" {
#endif
void __assert_func(const char* file, int line, const char* func, const char* what) __attribute__((noreturn));
int mailboxFor(int chip);                        // see stack_lwip.cpp
#ifdef __cplusplus
}
#endif
#define __ASSERT_FUNC __func__
#define __containerof(ptr, type, member) ((type*)((char*)(ptr) - offsetof(type, member)))
