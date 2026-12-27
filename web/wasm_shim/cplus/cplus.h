/* Minimal stand-in for the C+ 0.4.0 SDK header when compiling lowered C for wasm32. */
#ifndef CPLUS_CPLUS_H
#define CPLUS_CPLUS_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifndef CPLUS_NULLABLE
#define CPLUS_NULLABLE
#endif
#ifndef cplus_nullable
#define cplus_nullable
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  CPLUS_EXIT_OK = 0,
  CPLUS_EXIT_BOUNDS = 101,
  CPLUS_EXIT_NULL_POINTER = 102,
  CPLUS_EXIT_USE_AFTER_FREE = 103,
  CPLUS_EXIT_DOUBLE_FREE = 104,
  CPLUS_EXIT_TYPE_CONFUSION = 105,
  CPLUS_EXIT_OWNERSHIP = 106,
  CPLUS_EXIT_RESOURCE = 107,
  CPLUS_EXIT_UNSUPPORTED = 108,
  CPLUS_EXIT_IO = 109,
  CPLUS_EXIT_ARITHMETIC = 110,
  CPLUS_EXIT_CONVERSION = 111
} cplus_exit_code;

void cplus_fatal(cplus_exit_code code, const char *kind, const char *file,
                 int line, const char *msg);
extern void (*cplus_fatal_hook)(cplus_exit_code code, const char *kind);

void cplus_check_bounds(const void *base, size_t count, size_t index,
                        const char *file, int line, const char *expr);
void cplus_check_nonnull(const void *ptr, const char *file, int line,
                         const char *expr);
void cplus_check_ptr_formation(const void *base, size_t count, int64_t index,
                               const char *file, int line, const char *expr);
size_t cplus_check_index(size_t index, size_t count, const char *file,
                         int line, const char *expr);


void *cplus_alloc(size_t size);
void *cplus_zalloc(size_t size);
void *cplus_alloc_array(size_t count, size_t element_size);
void *cplus_realloc(void *ptr, size_t size);
void cplus_zero(void *p, size_t size);
void cplus_release(void *ptr);
size_t cplus_alloc_bytes(const void *ptr);
size_t cplus_alloc_count(const void *ptr, size_t elem_size);
void cplus_check_live(const void *ptr);
uint64_t cplus_allocation_generation(const void *ptr);
uint64_t cplus_epoch(void);
int cplus_address_retired(const void *ptr);
int cplus_retired_ledger_full(void);
void *cplus_register_allocation(void *p, size_t bytes, const char *file, int line);
void cplus_free_registered(void *p, const char *file, int line);
void *cplus_realloc_registered(void *oldp, void *newp, size_t bytes,
                               const char *file, int line);

void cplus_stl_fail(cplus_exit_code code, const char *message,
                    const char *file, int line);
void cplus_set_auto_runtime(int enabled);
void cplus_exception_enter(void *frame);
void cplus_exception_pop(void);
void cplus_exception_raise(int code, const char *message, const char *file,
                           int line);

static inline void *cplus_memcpy(void *dest, const void *src, size_t n) {
  return memcpy(dest, src, n);
}
static inline void *cplus_memmove(void *dest, const void *src, size_t n) {
  return memmove(dest, src, n);
}
static inline size_t cplus_strnlen(const char *s, size_t max) {
  const char *end = (const char *)memchr(s, '\0', max);
  return end ? (size_t)(end - s) : max;
}
static inline int cplus_strcpy(char *dest, size_t dest_size, const char *src) {
  int written = snprintf(dest, dest_size, "%s", src);
  if (written < 0)
    cplus_fatal(CPLUS_EXIT_IO, "string copy failed", NULL, 0, "snprintf");
  if ((size_t)written >= dest_size)
    cplus_fatal(CPLUS_EXIT_BOUNDS, "string overflow", NULL, 0,
                "source does not fit in destination");
  return written;
}

#ifdef __cplusplus
}
#endif

#endif
