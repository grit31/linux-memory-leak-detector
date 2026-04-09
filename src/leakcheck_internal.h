#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#ifndef LEAKCHECK_INTERNAL_H
#define LEAKCHECK_INTERNAL_H

#include "leakcheck.h"

#include <atomic>
#include <dlfcn.h>
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <limits.h>
#include <malloc.h>
#include <new>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

namespace leakcheck_internal {

enum {
    LEAKCHECK_BUCKET_COUNT = 4096,
    LEAKCHECK_MAX_FRAMES = 16,
    LEAKCHECK_FRAME_SCRATCH = 20,
    LEAKCHECK_ACTIVE_RECORDS_PER_SLAB = 256,
    LEAKCHECK_HISTORY_RECORDS_PER_SLAB = 256,
    LEAKCHECK_BOOTSTRAP_CAPACITY = 1 << 20,
    LEAKCHECK_DEFAULT_REPORT_FRAMES = 8,
    LEAKCHECK_DEFAULT_COMPLETED_HISTORY_LIMIT = 256,
    LEAKCHECK_MODULE_NAME_LENGTH = 160,
    LEAKCHECK_SYMBOL_NAME_LENGTH = 96,
    LEAKCHECK_TOP_LEAKS = 8
};

using malloc_fn = void *(*)(size_t);
using free_fn = void (*)(void *);
using calloc_fn = void *(*)(size_t, size_t);
using realloc_fn = void *(*)(void *, size_t);
using reallocarray_fn = void *(*)(void *, size_t, size_t);
using posix_memalign_fn = int (*)(void **, size_t, size_t);
using aligned_alloc_fn = void *(*)(size_t, size_t);
using memalign_fn = void *(*)(size_t, size_t);
using valloc_fn = void *(*)(size_t);
using pvalloc_fn = void *(*)(size_t);
using strdup_fn = char *(*)(const char *);
using strndup_fn = char *(*)(const char *, size_t);

struct real_functions_t {
    malloc_fn malloc_ptr;
    free_fn free_ptr;
    calloc_fn calloc_ptr;
    realloc_fn realloc_ptr;
    reallocarray_fn reallocarray_ptr;
    posix_memalign_fn posix_memalign_ptr;
    aligned_alloc_fn aligned_alloc_ptr;
    memalign_fn memalign_ptr;
    valloc_fn valloc_ptr;
    pvalloc_fn pvalloc_ptr;
    strdup_fn strdup_ptr;
    strndup_fn strndup_ptr;
};

struct lifetime_record_t {
    void *ptr;
    size_t size;
    unsigned long long sequence;
    unsigned long long start_event;
    unsigned long long end_event;
    unsigned long long allocation_timestamp_ns;
    unsigned long long free_timestamp_ns;
    unsigned long alloc_thread_id;
    unsigned long free_thread_id;
    const char *api_name;
    int frame_count;
    void *frames[LEAKCHECK_MAX_FRAMES];
    char module_name[LEAKCHECK_MODULE_NAME_LENGTH];
    char symbol_name[LEAKCHECK_SYMBOL_NAME_LENGTH];
    lifetime_record_t *next;
    lifetime_record_t *prev;
    lifetime_record_t *completed_next;
    lifetime_record_t *completed_prev;
};

struct allocation_record_t {
    void *ptr;
    lifetime_record_t *history;
    allocation_record_t *next;
};

struct visual_snapshot_t {
    lifetime_record_t *records;
    size_t record_count;
    size_t mapped_bytes;
    size_t active_allocations;
    size_t active_bytes;
    unsigned long long total_allocations;
    unsigned long long total_frees;
    size_t total_requested_bytes;
    size_t total_freed_bytes;
    unsigned long long dropped_history_records;
};

struct bootstrap_header_t {
    uint32_t magic;
    uint32_t reserved;
    size_t size;
};

enum {
    LEAKCHECK_BOOTSTRAP_MAGIC = 0xC0DEF00D
};

extern real_functions_t g_real;
extern pthread_once_t g_init_once;
extern pthread_mutex_t g_lock;
extern allocation_record_t *g_buckets[LEAKCHECK_BUCKET_COUNT];
extern allocation_record_t *g_free_active_records;
extern lifetime_record_t *g_history_head;
extern lifetime_record_t *g_history_tail;
extern lifetime_record_t *g_completed_history_head;
extern lifetime_record_t *g_completed_history_tail;
extern lifetime_record_t *g_free_history_records;
extern __thread int g_hook_guard;
extern __thread int g_output_error;
extern unsigned char g_bootstrap_area[LEAKCHECK_BOOTSTRAP_CAPACITY];
extern std::atomic_size_t g_bootstrap_offset;
extern std::atomic<unsigned long long> g_allocation_sequence;
extern std::atomic<unsigned long long> g_event_sequence;
extern size_t g_active_allocations;
extern size_t g_active_bytes;
extern unsigned long long g_total_allocations;
extern unsigned long long g_total_frees;
extern size_t g_total_requested_bytes;
extern size_t g_total_freed_bytes;
extern int g_auto_report;
extern int g_abort_on_leak;
extern int g_report_frame_limit;
extern size_t g_completed_history_limit;
extern size_t g_completed_history_count;
extern unsigned long long g_dropped_history_records;
extern char g_report_path[PATH_MAX];
extern char g_visual_report_path[PATH_MAX];
extern char g_self_module_path[PATH_MAX];

size_t align_up_size(size_t value, size_t alignment);
unsigned long current_thread_id(void);
unsigned long long current_time_ns(void);
void copy_string(char *destination, size_t capacity, const char *source);
const char *path_basename(const char *path);
const char *display_module_name(const lifetime_record_t *record);
const char *display_symbol_name(const lifetime_record_t *record);
int safe_mul_size(size_t left, size_t right, size_t *out);

void *allocate_with_api(size_t size, const char *api_name);
void *allocate_aligned_with_api(size_t size, size_t alignment, const char *api_name);
void *bootstrap_malloc(size_t size);
int is_bootstrap_ptr(const void *ptr);
void *bootstrap_realloc(void *ptr, size_t size);
void ensure_initialized(void);
void track_allocation(void *ptr, size_t size, const char *api_name);
void track_free(void *ptr);
void track_reallocation(void *old_ptr, void *new_ptr, size_t new_size, const char *api_name);
int lifetime_is_live(const lifetime_record_t *record);
void release_active_record_locked(allocation_record_t *record);
void release_history_record_locked(lifetime_record_t *record);

void reset_output_error(void);
int current_output_error(void);
void write_raw_bytes(int fd, const char *data, size_t length);
void write_raw_text(int fd, const char *text);
int open_report_fd(void);
int open_path_fd(const char *path);
void write_report_line(int fd, const char *format, ...);
void report_frame(int fd, void *frame);
void initialize_visual_snapshot(visual_snapshot_t *snapshot);
void release_visual_snapshot(visual_snapshot_t *snapshot);
int capture_visual_snapshot(visual_snapshot_t *snapshot);
void write_visual_report_snapshot(int fd, const visual_snapshot_t *snapshot);
void leakcheck_atexit(void);

}  // namespace leakcheck_internal

#endif
