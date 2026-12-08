/* aeabi.c - ARM EABI memory helpers that clang emits for struct copies / zeroing on armv7-none-eabi.
 * Linked into every binary so we do not depend on the QNX libc exporting them. */
#include <stddef.h>
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
#define V __attribute__((visibility("hidden")))
V void __aeabi_memcpy(void *d, const void *s, size_t n) { memcpy(d, s, n); }
V void __aeabi_memcpy4(void *d, const void *s, size_t n) { memcpy(d, s, n); }
V void __aeabi_memcpy8(void *d, const void *s, size_t n) { memcpy(d, s, n); }
V void __aeabi_memmove(void *d, const void *s, size_t n) { memmove(d, s, n); }
V void __aeabi_memmove4(void *d, const void *s, size_t n) { memmove(d, s, n); }
V void __aeabi_memmove8(void *d, const void *s, size_t n) { memmove(d, s, n); }
V void __aeabi_memset(void *d, size_t n, int c) { memset(d, c, n); }
V void __aeabi_memset4(void *d, size_t n, int c) { memset(d, c, n); }
V void __aeabi_memset8(void *d, size_t n, int c) { memset(d, c, n); }
V void __aeabi_memclr(void *d, size_t n) { memset(d, 0, n); }
V void __aeabi_memclr4(void *d, size_t n) { memset(d, 0, n); }
V void __aeabi_memclr8(void *d, size_t n) { memset(d, 0, n); }
