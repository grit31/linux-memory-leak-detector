#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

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
#include <unistd.h>

enum {
    LEAKCHECK_BUCKET_COUNT = 4096,
    LEAKCHECK_MAX_FRAMES = 16,
    LEAKCHECK_FRAME_SCRATCH = 20,
    LEAKCHECK_RECORDS_PER_SLAB = 256,
    LEAKCHECK_BOOTSTRAP_CAPACITY = 1 << 20,
    LEAKCHECK_DEFAULT_REPORT_FRAMES = 8
};

typedef void *(*malloc_fn)(size_t);
typedef void (*free_fn)(void *);
typedef void *(*calloc_fn)(size_t, size_t);
typedef void *(*realloc_fn)(void *, size_t);
typedef void *(*reallocarray_fn)(void *, size_t, size_t);
typedef int (*posix_memalign_fn)(void **, size_t, size_t);
typedef void *(*aligned_alloc_fn)(size_t, size_t);
typedef void *(*memalign_fn)(size_t, size_t);
typedef void *(*valloc_fn)(size_t);
typedef void *(*pvalloc_fn)(size_t);
typedef char *(*strdup_fn)(const char *);
typedef char *(*strndup_fn)(const char *, size_t);

typedef struct {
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
} real_functions_t;

typedef struct allocation_record allocation_record_t;

struct allocation_record {
    void *ptr;
    size_t size;
    unsigned long long sequence;
    unsigned long thread_id;
    const char *api_name;
    int frame_count;
    void *frames[LEAKCHECK_MAX_FRAMES];
    allocation_record_t *next;
};

typedef struct {
    uint32_t magic;
    uint32_t reserved;
    size_t size;
} bootstrap_header_t;

enum {
    LEAKCHECK_BOOTSTRAP_MAGIC = 0xC0DEF00D
};

static real_functions_t g_real = {};
static pthread_once_t g_init_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static allocation_record_t *g_buckets[LEAKCHECK_BUCKET_COUNT] = {0};
static allocation_record_t *g_free_records = NULL;
// Guard against recursive allocations triggered by libc internals such as printf or dladdr.
static __thread int g_hook_guard = 0;
// Keep a tiny bootstrap arena so the tracker can survive very early allocations.
static unsigned char g_bootstrap_area[LEAKCHECK_BOOTSTRAP_CAPACITY];
static std::atomic_size_t g_bootstrap_offset = 0;
static std::atomic<unsigned long long> g_sequence = 1;
static size_t g_active_allocations = 0;
static size_t g_active_bytes = 0;
static unsigned long long g_total_allocations = 0;
static unsigned long long g_total_frees = 0;
static size_t g_total_requested_bytes = 0;
static size_t g_total_freed_bytes = 0;
static int g_auto_report = 1;
static int g_abort_on_leak = 0;
static int g_report_frame_limit = LEAKCHECK_DEFAULT_REPORT_FRAMES;
static char g_report_path[PATH_MAX] = {0};

static size_t align_up_size(size_t value, size_t alignment) {
    size_t remainder = value % alignment;
    if (remainder == 0) {
        return value;
    }
    return value + (alignment - remainder);
}

static int parse_bool_env(const char *name, int default_value) {
    const char *value = getenv(name);
    if (value == NULL || *value == '\0') {
        return default_value;
    }

    if (strcmp(value, "1") == 0 || strcmp(value, "true") == 0 ||
        strcmp(value, "TRUE") == 0 || strcmp(value, "yes") == 0 ||
        strcmp(value, "on") == 0) {
        return 1;
    }

    if (strcmp(value, "0") == 0 || strcmp(value, "false") == 0 ||
        strcmp(value, "FALSE") == 0 || strcmp(value, "no") == 0 ||
        strcmp(value, "off") == 0) {
        return 0;
    }

    return default_value;
}

static unsigned long current_thread_id(void) {
    return (unsigned long)syscall(SYS_gettid);
}

static void *allocate_with_api(size_t size, const char *api_name);
static void *allocate_aligned_with_api(size_t size, size_t alignment, const char *api_name);

static void *bootstrap_malloc(size_t size) {
    const size_t alignment = alignof(max_align_t);
    const size_t request_size = size == 0 ? 1 : size;
    const size_t total_size = align_up_size(sizeof(bootstrap_header_t) + request_size, alignment);
    size_t current = g_bootstrap_offset.load();

    for (;;) {
        size_t aligned = align_up_size(current, alignment);
        size_t next = aligned + total_size;
        bootstrap_header_t *header;

        if (next > sizeof(g_bootstrap_area)) {
            return NULL;
        }

        if (g_bootstrap_offset.compare_exchange_weak(current, next)) {
            header = (bootstrap_header_t *)(g_bootstrap_area + aligned);
            header->magic = LEAKCHECK_BOOTSTRAP_MAGIC;
            header->reserved = 0;
            header->size = request_size;
            return (void *)(header + 1);
        }
    }
}

static bootstrap_header_t *bootstrap_header_from_ptr(const void *ptr) {
    bootstrap_header_t *header;

    if (ptr == NULL) {
        return NULL;
    }

    header = ((bootstrap_header_t *)ptr) - 1;
    if ((const unsigned char *)header < g_bootstrap_area ||
        (const unsigned char *)header >= g_bootstrap_area + sizeof(g_bootstrap_area)) {
        return NULL;
    }

    if (header->magic != LEAKCHECK_BOOTSTRAP_MAGIC) {
        return NULL;
    }

    return header;
}

static int is_bootstrap_ptr(const void *ptr) {
    return bootstrap_header_from_ptr(ptr) != NULL;
}

static size_t bootstrap_size(const void *ptr) {
    bootstrap_header_t *header = bootstrap_header_from_ptr(ptr);
    return header == NULL ? 0 : header->size;
}

static void *bootstrap_realloc(void *ptr, size_t size) {
    void *new_ptr;
    size_t old_size;

    if (ptr == NULL) {
        return bootstrap_malloc(size);
    }

    if (size == 0) {
        return NULL;
    }

    old_size = bootstrap_size(ptr);
    new_ptr = bootstrap_malloc(size);
    if (new_ptr == NULL) {
        return NULL;
    }

    memcpy(new_ptr, ptr, old_size < size ? old_size : size);
    return new_ptr;
}

static size_t hash_pointer(const void *ptr) {
    uintptr_t value = (uintptr_t)ptr;
    return (value >> 4U) & (LEAKCHECK_BUCKET_COUNT - 1U);
}

static void write_report_line(int fd, const char *format, ...) {
    char buffer[1024];
    va_list args;
    int length;
    size_t to_write;
    ssize_t write_result;

    va_start(args, format);
    length = vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    if (length <= 0) {
        return;
    }

    to_write = (size_t)length;
    if (to_write >= sizeof(buffer)) {
        to_write = sizeof(buffer) - 1U;
    }

    write_result = write(fd, buffer, to_write);
    (void)write_result;
}

static int safe_mul_size(size_t left, size_t right, size_t *out) {
    if (left == 0 || right == 0) {
        *out = 0;
        return 1;
    }

    if (left > SIZE_MAX / right) {
        return 0;
    }

    *out = left * right;
    return 1;
}

static int capture_frames(void **frames, int max_frames) {
    void *scratch[LEAKCHECK_FRAME_SCRATCH];
    int count;
    int skip = 2;

    count = backtrace(scratch, LEAKCHECK_FRAME_SCRATCH);
    if (count <= skip) {
        return 0;
    }

    count -= skip;
    if (count > max_frames) {
        count = max_frames;
    }

    memcpy(frames, scratch + skip, (size_t)count * sizeof(void *));
    return count;
}

static allocation_record_t *acquire_record(void) {
    allocation_record_t *record;
    allocation_record_t *slab;
    size_t slab_size;
    size_t i;

    pthread_mutex_lock(&g_lock);

    if (g_free_records == NULL) {
        // Store tracking metadata in mmap-backed slabs so the tracker does not depend on malloc.
        slab_size = sizeof(allocation_record_t) * LEAKCHECK_RECORDS_PER_SLAB;
        slab = (allocation_record_t *)mmap(NULL, slab_size, PROT_READ | PROT_WRITE,
                                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (slab != MAP_FAILED) {
            for (i = 0; i < LEAKCHECK_RECORDS_PER_SLAB; ++i) {
                slab[i].next = g_free_records;
                g_free_records = &slab[i];
            }
        }
    }

    record = g_free_records;
    if (record != NULL) {
        g_free_records = record->next;
    }

    pthread_mutex_unlock(&g_lock);

    if (record != NULL) {
        memset(record, 0, sizeof(*record));
    }

    return record;
}

static void release_record_locked(allocation_record_t *record) {
    if (record == NULL) {
        return;
    }

    record->next = g_free_records;
    g_free_records = record;
}

static int remove_record_locked(void *ptr, size_t *size_out) {
    allocation_record_t **slot;
    allocation_record_t *record;

    if (size_out != NULL) {
        *size_out = 0;
    }

    slot = &g_buckets[hash_pointer(ptr)];
    while (*slot != NULL && (*slot)->ptr != ptr) {
        slot = &(*slot)->next;
    }

    if (*slot == NULL) {
        return 0;
    }

    record = *slot;
    *slot = record->next;

    if (size_out != NULL) {
        *size_out = record->size;
    }

    release_record_locked(record);
    return 1;
}

static void track_allocation(void *ptr, size_t size, const char *api_name) {
    allocation_record_t *record;

    if (ptr == NULL) {
        return;
    }

    record = acquire_record();
    if (record == NULL) {
        return;
    }

    record->ptr = ptr;
    record->size = size;
    record->api_name = api_name;
    record->thread_id = current_thread_id();
    record->sequence = g_sequence.fetch_add(1);
    record->frame_count = capture_frames(record->frames, LEAKCHECK_MAX_FRAMES);

    pthread_mutex_lock(&g_lock);
    record->next = g_buckets[hash_pointer(ptr)];
    g_buckets[hash_pointer(ptr)] = record;
    g_active_allocations += 1U;
    g_active_bytes += size;
    g_total_allocations += 1U;
    g_total_requested_bytes += size;
    pthread_mutex_unlock(&g_lock);
}

static void track_free(void *ptr) {
    int removed;
    size_t size = 0;

    if (ptr == NULL) {
        return;
    }

    pthread_mutex_lock(&g_lock);
    removed = remove_record_locked(ptr, &size);
    if (removed) {
        g_active_allocations -= 1U;
        g_active_bytes -= size;
        g_total_frees += 1U;
        g_total_freed_bytes += size;
    }
    pthread_mutex_unlock(&g_lock);
}

static void track_reallocation(void *old_ptr, void *new_ptr, size_t new_size) {
    int removed = 0;
    size_t old_size = 0;

    if (old_ptr != NULL) {
        pthread_mutex_lock(&g_lock);
        removed = remove_record_locked(old_ptr, &old_size);
        if (removed) {
            g_active_allocations -= 1U;
            g_active_bytes -= old_size;
            g_total_frees += 1U;
            g_total_freed_bytes += old_size;
        }
        pthread_mutex_unlock(&g_lock);
    }

    if (new_ptr != NULL) {
        track_allocation(new_ptr, new_size, "realloc");
    }
}

static void report_frame(int fd, void *frame) {
    Dl_info info;

    if (dladdr(frame, &info) != 0 && info.dli_fname != NULL) {
        unsigned long module_offset = 0;
        unsigned long symbol_offset = 0;

        if (info.dli_fbase != NULL) {
            module_offset = (unsigned long)((uintptr_t)frame - (uintptr_t)info.dli_fbase);
        }

        if (info.dli_saddr != NULL) {
            symbol_offset = (unsigned long)((uintptr_t)frame - (uintptr_t)info.dli_saddr);
        }

        if (info.dli_sname != NULL) {
            write_report_line(
                fd,
                "      %p  %s (%s+0x%lx, module+0x%lx)\n",
                frame,
                info.dli_fname,
                info.dli_sname,
                symbol_offset,
                module_offset
            );
        } else {
            write_report_line(fd, "      %p  %s (module+0x%lx)\n", frame, info.dli_fname, module_offset);
        }
        return;
    }

    write_report_line(fd, "      %p\n", frame);
}

static int open_report_fd(void) {
    int fd;

    if (g_report_path[0] == '\0') {
        return STDERR_FILENO;
    }

    fd = open(g_report_path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (fd < 0) {
        return STDERR_FILENO;
    }

    return fd;
}

static void initialize_real_functions(void);

static void ensure_initialized(void) {
    (void)pthread_once(&g_init_once, initialize_real_functions);
}

static void leakcheck_atexit(void) {
    if (g_auto_report) {
        leakcheck_report();
    }
}

static void initialize_real_functions(void) {
    const char *path_env;
    const char *frame_env;
    char *endptr = NULL;
    long parsed_frames;

    g_hook_guard += 1;

    g_real.malloc_ptr = (malloc_fn)dlsym(RTLD_NEXT, "malloc");
    g_real.free_ptr = (free_fn)dlsym(RTLD_NEXT, "free");
    g_real.calloc_ptr = (calloc_fn)dlsym(RTLD_NEXT, "calloc");
    g_real.realloc_ptr = (realloc_fn)dlsym(RTLD_NEXT, "realloc");
    g_real.reallocarray_ptr = (reallocarray_fn)dlsym(RTLD_NEXT, "reallocarray");
    g_real.posix_memalign_ptr = (posix_memalign_fn)dlsym(RTLD_NEXT, "posix_memalign");
    g_real.aligned_alloc_ptr = (aligned_alloc_fn)dlsym(RTLD_NEXT, "aligned_alloc");
    g_real.memalign_ptr = (memalign_fn)dlsym(RTLD_NEXT, "memalign");
    g_real.valloc_ptr = (valloc_fn)dlsym(RTLD_NEXT, "valloc");
    g_real.pvalloc_ptr = (pvalloc_fn)dlsym(RTLD_NEXT, "pvalloc");
    g_real.strdup_ptr = (strdup_fn)dlsym(RTLD_NEXT, "strdup");
    g_real.strndup_ptr = (strndup_fn)dlsym(RTLD_NEXT, "strndup");

    g_auto_report = parse_bool_env("LEAKCHECK_AUTO_REPORT", 1);
    g_abort_on_leak = parse_bool_env("LEAKCHECK_ABORT_ON_LEAK", 0);

    path_env = getenv("LEAKCHECK_REPORT_PATH");
    if (path_env != NULL && *path_env != '\0') {
        snprintf(g_report_path, sizeof(g_report_path), "%s", path_env);
    }

    frame_env = getenv("LEAKCHECK_MAX_FRAMES");
    if (frame_env != NULL && *frame_env != '\0') {
        parsed_frames = strtol(frame_env, &endptr, 10);
        if (endptr != frame_env &&
            parsed_frames > 0 &&
            parsed_frames <= LEAKCHECK_MAX_FRAMES) {
            g_report_frame_limit = (int)parsed_frames;
        }
    }

    (void)atexit(leakcheck_atexit);
    g_hook_guard -= 1;
}

void leakcheck_reset(void) {
    size_t bucket;

    ensure_initialized();
    g_hook_guard += 1;

    pthread_mutex_lock(&g_lock);
    for (bucket = 0; bucket < LEAKCHECK_BUCKET_COUNT; ++bucket) {
        allocation_record_t *record = g_buckets[bucket];
        while (record != NULL) {
            allocation_record_t *next = record->next;
            release_record_locked(record);
            record = next;
        }
        g_buckets[bucket] = NULL;
    }

    g_active_allocations = 0;
    g_active_bytes = 0;
    g_total_allocations = 0;
    g_total_frees = 0;
    g_total_requested_bytes = 0;
    g_total_freed_bytes = 0;
    g_sequence.store(1);
    pthread_mutex_unlock(&g_lock);

    g_hook_guard -= 1;
}

size_t leakcheck_active_allocations(void) {
    size_t count;

    ensure_initialized();
    pthread_mutex_lock(&g_lock);
    count = g_active_allocations;
    pthread_mutex_unlock(&g_lock);

    return count;
}

size_t leakcheck_active_bytes(void) {
    size_t bytes;

    ensure_initialized();
    pthread_mutex_lock(&g_lock);
    bytes = g_active_bytes;
    pthread_mutex_unlock(&g_lock);

    return bytes;
}

void leakcheck_report(void) {
    int fd;
    int should_close = 0;
    size_t bucket;
    size_t leaked_allocations;
    size_t leaked_bytes;

    ensure_initialized();

    if (g_hook_guard > 0) {
        return;
    }

    g_hook_guard += 1;

    fd = open_report_fd();
    if (fd != STDERR_FILENO) {
        should_close = 1;
    }

    pthread_mutex_lock(&g_lock);
    leaked_allocations = g_active_allocations;
    leaked_bytes = g_active_bytes;

    // Emit the report using write/open based helpers to keep shutdown reporting predictable.
    write_report_line(fd, "========== LeakCheck Report ==========\n");
    write_report_line(fd, "Active allocations: %zu\n", leaked_allocations);
    write_report_line(fd, "Active bytes      : %zu\n", leaked_bytes);
    write_report_line(fd, "Total allocations : %llu\n", g_total_allocations);
    write_report_line(fd, "Total frees       : %llu\n", g_total_frees);
    write_report_line(fd, "Requested bytes   : %zu\n", g_total_requested_bytes);
    write_report_line(fd, "Freed bytes       : %zu\n", g_total_freed_bytes);

    if (leaked_allocations == 0) {
        write_report_line(fd, "Leak summary      : no leaks detected\n");
    } else {
        write_report_line(fd, "Leak summary      : %zu leaked allocation(s)\n", leaked_allocations);
        for (bucket = 0; bucket < LEAKCHECK_BUCKET_COUNT; ++bucket) {
            allocation_record_t *record = g_buckets[bucket];
            while (record != NULL) {
                int frame_index;
                int frame_limit = record->frame_count;

                if (frame_limit > g_report_frame_limit) {
                    frame_limit = g_report_frame_limit;
                }

                write_report_line(
                    fd,
                    "\n[#%llu] ptr=%p size=%zu api=%s tid=%lu\n",
                    record->sequence,
                    record->ptr,
                    record->size,
                    record->api_name == NULL ? "unknown" : record->api_name,
                    record->thread_id
                );

                for (frame_index = 0; frame_index < frame_limit; ++frame_index) {
                    report_frame(fd, record->frames[frame_index]);
                }

                record = record->next;
            }
        }
    }

    write_report_line(fd, "======================================\n");
    pthread_mutex_unlock(&g_lock);

    if (should_close) {
        close(fd);
    }

    if (g_abort_on_leak && leaked_allocations > 0) {
        abort();
    }

    g_hook_guard -= 1;
}

// Route every allocation API through the same guarded tracking path.
static void *allocate_with_api(size_t size, const char *api_name) {
    void *ptr;

    ensure_initialized();
    if (g_hook_guard > 0) {
        return g_real.malloc_ptr != NULL ? g_real.malloc_ptr(size) : bootstrap_malloc(size);
    }

    g_hook_guard += 1;
    ptr = g_real.malloc_ptr != NULL ? g_real.malloc_ptr(size) : bootstrap_malloc(size);
    track_allocation(ptr, size, api_name);
    g_hook_guard -= 1;
    return ptr;
}

static void *allocate_aligned_with_api(size_t size, size_t alignment, const char *api_name) {
    void *ptr = NULL;
    int result;

    ensure_initialized();
    if (g_hook_guard > 0) {
        if (g_real.posix_memalign_ptr == NULL) {
            return NULL;
        }
        result = g_real.posix_memalign_ptr(&ptr, alignment, size == 0 ? 1 : size);
        return result == 0 ? ptr : NULL;
    }

    g_hook_guard += 1;
    if (g_real.posix_memalign_ptr == NULL) {
        g_hook_guard -= 1;
        return NULL;
    }

    result = g_real.posix_memalign_ptr(&ptr, alignment, size == 0 ? 1 : size);
    if (result == 0) {
        track_allocation(ptr, size, api_name);
    }
    g_hook_guard -= 1;
    return result == 0 ? ptr : NULL;
}

void *malloc(size_t size) {
    return allocate_with_api(size, "malloc");
}

void free(void *ptr) {
    ensure_initialized();
    if (ptr == NULL) {
        return;
    }

    if (is_bootstrap_ptr(ptr)) {
        return;
    }

    if (g_hook_guard > 0) {
        if (g_real.free_ptr != NULL) {
            g_real.free_ptr(ptr);
        }
        return;
    }

    g_hook_guard += 1;
    track_free(ptr);
    if (g_real.free_ptr != NULL) {
        g_real.free_ptr(ptr);
    }
    g_hook_guard -= 1;
}

void *calloc(size_t nmemb, size_t size) {
    void *ptr;
    size_t requested = 0;

    ensure_initialized();
    if (g_hook_guard > 0) {
        if (!safe_mul_size(nmemb, size, &requested)) {
            return NULL;
        }
        if (g_real.calloc_ptr != NULL) {
            return g_real.calloc_ptr(nmemb, size);
        }
        ptr = bootstrap_malloc(requested);
        if (ptr != NULL) {
            memset(ptr, 0, requested);
        }
        return ptr;
    }

    g_hook_guard += 1;
    if (!safe_mul_size(nmemb, size, &requested)) {
        g_hook_guard -= 1;
        errno = ENOMEM;
        return NULL;
    }
    if (g_real.calloc_ptr != NULL) {
        ptr = g_real.calloc_ptr(nmemb, size);
    } else {
        ptr = bootstrap_malloc(requested);
        if (ptr != NULL) {
            memset(ptr, 0, requested);
        }
    }

    track_allocation(ptr, requested, "calloc");
    g_hook_guard -= 1;
    return ptr;
}

void *realloc(void *ptr, size_t size) {
    void *new_ptr;

    ensure_initialized();

    if (g_hook_guard > 0) {
        if (is_bootstrap_ptr(ptr)) {
            return bootstrap_realloc(ptr, size);
        }
        return g_real.realloc_ptr != NULL ? g_real.realloc_ptr(ptr, size) : bootstrap_realloc(ptr, size);
    }

    if (ptr == NULL) {
        return malloc(size);
    }

    if (size == 0) {
        free(ptr);
        return NULL;
    }

    g_hook_guard += 1;
    if (is_bootstrap_ptr(ptr)) {
        new_ptr = bootstrap_realloc(ptr, size);
    } else if (g_real.realloc_ptr != NULL) {
        new_ptr = g_real.realloc_ptr(ptr, size);
    } else {
        new_ptr = bootstrap_realloc(ptr, size);
    }

    if (new_ptr != NULL) {
        track_reallocation(ptr, new_ptr, size);
    }
    g_hook_guard -= 1;
    return new_ptr;
}

void *reallocarray(void *ptr, size_t nmemb, size_t size) {
    size_t total_size;

    ensure_initialized();

    if (!safe_mul_size(nmemb, size, &total_size)) {
        errno = ENOMEM;
        return NULL;
    }

    if (g_hook_guard > 0) {
        if (g_real.reallocarray_ptr != NULL) {
            return g_real.reallocarray_ptr(ptr, nmemb, size);
        }
        return realloc(ptr, total_size);
    }

    return realloc(ptr, total_size);
}

int posix_memalign(void **memptr, size_t alignment, size_t size) {
    int result;

    ensure_initialized();
    if (g_hook_guard > 0) {
        if (g_real.posix_memalign_ptr != NULL) {
            return g_real.posix_memalign_ptr(memptr, alignment, size);
        }
        *memptr = NULL;
        return ENOSYS;
    }

    g_hook_guard += 1;
    if (g_real.posix_memalign_ptr != NULL) {
        result = g_real.posix_memalign_ptr(memptr, alignment, size);
    } else {
        *memptr = NULL;
        result = ENOSYS;
    }

    if (result == 0) {
        track_allocation(*memptr, size, "posix_memalign");
    }
    g_hook_guard -= 1;
    return result;
}

void *aligned_alloc(size_t alignment, size_t size) {
    void *ptr;

    ensure_initialized();
    if (g_hook_guard > 0) {
        return g_real.aligned_alloc_ptr != NULL ? g_real.aligned_alloc_ptr(alignment, size) : NULL;
    }

    g_hook_guard += 1;
    ptr = g_real.aligned_alloc_ptr != NULL ? g_real.aligned_alloc_ptr(alignment, size) : NULL;
    track_allocation(ptr, size, "aligned_alloc");
    g_hook_guard -= 1;
    return ptr;
}

void *memalign(size_t alignment, size_t size) {
    void *ptr;

    ensure_initialized();
    if (g_hook_guard > 0) {
        return g_real.memalign_ptr != NULL ? g_real.memalign_ptr(alignment, size) : NULL;
    }

    g_hook_guard += 1;
    ptr = g_real.memalign_ptr != NULL ? g_real.memalign_ptr(alignment, size) : NULL;
    track_allocation(ptr, size, "memalign");
    g_hook_guard -= 1;
    return ptr;
}

void *valloc(size_t size) {
    void *ptr;

    ensure_initialized();
    if (g_hook_guard > 0) {
        return g_real.valloc_ptr != NULL ? g_real.valloc_ptr(size) : NULL;
    }

    g_hook_guard += 1;
    ptr = g_real.valloc_ptr != NULL ? g_real.valloc_ptr(size) : NULL;
    track_allocation(ptr, size, "valloc");
    g_hook_guard -= 1;
    return ptr;
}

void *pvalloc(size_t size) {
    void *ptr;

    ensure_initialized();
    if (g_hook_guard > 0) {
        return g_real.pvalloc_ptr != NULL ? g_real.pvalloc_ptr(size) : NULL;
    }

    g_hook_guard += 1;
    ptr = g_real.pvalloc_ptr != NULL ? g_real.pvalloc_ptr(size) : NULL;
    track_allocation(ptr, size, "pvalloc");
    g_hook_guard -= 1;
    return ptr;
}

char *strdup(const char *source) {
    char *ptr;
    size_t size;

    ensure_initialized();
    if (g_hook_guard > 0) {
        return g_real.strdup_ptr != NULL ? g_real.strdup_ptr(source) : NULL;
    }

    g_hook_guard += 1;
    ptr = g_real.strdup_ptr != NULL ? g_real.strdup_ptr(source) : NULL;
    size = strlen(source) + 1U;
    track_allocation(ptr, size, "strdup");
    g_hook_guard -= 1;
    return ptr;
}

char *strndup(const char *source, size_t max_length) {
    char *ptr;
    size_t source_length;

    ensure_initialized();
    if (g_hook_guard > 0) {
        return g_real.strndup_ptr != NULL ? g_real.strndup_ptr(source, max_length) : NULL;
    }

    g_hook_guard += 1;
    ptr = g_real.strndup_ptr != NULL ? g_real.strndup_ptr(source, max_length) : NULL;
    source_length = strnlen(source, max_length) + 1U;
    track_allocation(ptr, source_length, "strndup");
    g_hook_guard -= 1;
    return ptr;
}

void *operator new(size_t size) {
    // Surface C++ allocations with their own API name instead of collapsing them into plain malloc.
    void *ptr = allocate_with_api(size == 0 ? 1 : size, "operator new");
    if (ptr == NULL) {
        throw std::bad_alloc();
    }
    return ptr;
}

void *operator new[](size_t size) {
    void *ptr = allocate_with_api(size == 0 ? 1 : size, "operator new[]");
    if (ptr == NULL) {
        throw std::bad_alloc();
    }
    return ptr;
}

void *operator new(size_t size, const std::nothrow_t &) noexcept {
    return allocate_with_api(size == 0 ? 1 : size, "operator new nothrow");
}

void *operator new[](size_t size, const std::nothrow_t &) noexcept {
    return allocate_with_api(size == 0 ? 1 : size, "operator new[] nothrow");
}

void *operator new(size_t size, std::align_val_t alignment) {
    void *ptr = allocate_aligned_with_api(size == 0 ? 1 : size,
                                          (size_t)alignment,
                                          "operator new aligned");
    if (ptr == NULL) {
        throw std::bad_alloc();
    }
    return ptr;
}

void *operator new[](size_t size, std::align_val_t alignment) {
    void *ptr = allocate_aligned_with_api(size == 0 ? 1 : size,
                                          (size_t)alignment,
                                          "operator new[] aligned");
    if (ptr == NULL) {
        throw std::bad_alloc();
    }
    return ptr;
}

void *operator new(size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    return allocate_aligned_with_api(size == 0 ? 1 : size,
                                     (size_t)alignment,
                                     "operator new aligned nothrow");
}

void *operator new[](size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    return allocate_aligned_with_api(size == 0 ? 1 : size,
                                     (size_t)alignment,
                                     "operator new[] aligned nothrow");
}

void operator delete(void *ptr) noexcept {
    free(ptr);
}

void operator delete[](void *ptr) noexcept {
    free(ptr);
}

void operator delete(void *ptr, size_t) noexcept {
    free(ptr);
}

void operator delete[](void *ptr, size_t) noexcept {
    free(ptr);
}

void operator delete(void *ptr, const std::nothrow_t &) noexcept {
    free(ptr);
}

void operator delete[](void *ptr, const std::nothrow_t &) noexcept {
    free(ptr);
}

void operator delete(void *ptr, std::align_val_t) noexcept {
    free(ptr);
}

void operator delete[](void *ptr, std::align_val_t) noexcept {
    free(ptr);
}

void operator delete(void *ptr, std::align_val_t, size_t) noexcept {
    free(ptr);
}

void operator delete[](void *ptr, std::align_val_t, size_t) noexcept {
    free(ptr);
}

void operator delete(void *ptr, std::align_val_t, const std::nothrow_t &) noexcept {
    free(ptr);
}

void operator delete[](void *ptr, std::align_val_t, const std::nothrow_t &) noexcept {
    free(ptr);
}

__attribute__((constructor))
static void leakcheck_constructor(void) {
    ensure_initialized();
}
