#include "leakcheck_internal.h"

namespace leakcheck_internal {

real_functions_t g_real = {};
pthread_once_t g_init_once = PTHREAD_ONCE_INIT;
pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
allocation_record_t *g_buckets[LEAKCHECK_BUCKET_COUNT] = {0};
allocation_record_t *g_free_active_records = NULL;
lifetime_record_t *g_history_head = NULL;
lifetime_record_t *g_history_tail = NULL;
lifetime_record_t *g_completed_history_head = NULL;
lifetime_record_t *g_completed_history_tail = NULL;
lifetime_record_t *g_free_history_records = NULL;
__thread int g_hook_guard = 0;
unsigned char g_bootstrap_area[LEAKCHECK_BOOTSTRAP_CAPACITY];
std::atomic_size_t g_bootstrap_offset = 0;
std::atomic<unsigned long long> g_allocation_sequence = 1;
std::atomic<unsigned long long> g_event_sequence = 1;
size_t g_active_allocations = 0;
size_t g_active_bytes = 0;
unsigned long long g_total_allocations = 0;
unsigned long long g_total_frees = 0;
size_t g_total_requested_bytes = 0;
size_t g_total_freed_bytes = 0;
int g_auto_report = 1;
int g_abort_on_leak = 0;
int g_report_frame_limit = LEAKCHECK_DEFAULT_REPORT_FRAMES;
size_t g_completed_history_limit = LEAKCHECK_DEFAULT_COMPLETED_HISTORY_LIMIT;
size_t g_completed_history_count = 0;
unsigned long long g_dropped_history_records = 0;
char g_report_path[PATH_MAX] = {0};
char g_visual_report_path[PATH_MAX] = {0};
char g_self_module_path[PATH_MAX] = {0};

size_t align_up_size(size_t value, size_t alignment) {
    size_t remainder = value % alignment;
    if (remainder == 0) {
        return value;
    }
    return value + (alignment - remainder);
}

unsigned long current_thread_id(void) {
    return (unsigned long)syscall(SYS_gettid);
}

unsigned long long current_time_ns(void) {
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }

    return ((unsigned long long)ts.tv_sec * 1000000000ULL) + (unsigned long long)ts.tv_nsec;
}

void copy_string(char *destination, size_t capacity, const char *source) {
    size_t index = 0;

    if (capacity == 0) {
        return;
    }

    if (source == NULL) {
        destination[0] = '\0';
        return;
    }

    while (source[index] != '\0' && index + 1U < capacity) {
        destination[index] = source[index];
        ++index;
    }

    destination[index] = '\0';
}

const char *path_basename(const char *path) {
    const char *cursor;

    if (path == NULL || *path == '\0') {
        return "unknown";
    }

    cursor = strrchr(path, '/');
    return cursor == NULL ? path : cursor + 1;
}

const char *display_module_name(const lifetime_record_t *record) {
    if (record == NULL || record->module_name[0] == '\0') {
        return "unknown module";
    }
    return record->module_name;
}

const char *display_symbol_name(const lifetime_record_t *record) {
    if (record == NULL || record->symbol_name[0] == '\0') {
        return "unknown symbol";
    }
    return record->symbol_name;
}

int safe_mul_size(size_t left, size_t right, size_t *out) {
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

}  // namespace leakcheck_internal

void leakcheck_reset(void) {
    size_t bucket;
    leakcheck_internal::lifetime_record_t *history_record;

    leakcheck_internal::ensure_initialized();
    leakcheck_internal::g_hook_guard += 1;

    pthread_mutex_lock(&leakcheck_internal::g_lock);
    for (bucket = 0; bucket < leakcheck_internal::LEAKCHECK_BUCKET_COUNT; ++bucket) {
        leakcheck_internal::allocation_record_t *record = leakcheck_internal::g_buckets[bucket];
        while (record != NULL) {
            leakcheck_internal::allocation_record_t *next = record->next;
            leakcheck_internal::release_active_record_locked(record);
            record = next;
        }
        leakcheck_internal::g_buckets[bucket] = NULL;
    }

    history_record = leakcheck_internal::g_history_head;
    while (history_record != NULL) {
        leakcheck_internal::lifetime_record_t *next = history_record->next;
        leakcheck_internal::release_history_record_locked(history_record);
        history_record = next;
    }

    leakcheck_internal::g_history_head = NULL;
    leakcheck_internal::g_history_tail = NULL;
    leakcheck_internal::g_completed_history_head = NULL;
    leakcheck_internal::g_completed_history_tail = NULL;
    leakcheck_internal::g_completed_history_count = 0;
    leakcheck_internal::g_active_allocations = 0;
    leakcheck_internal::g_active_bytes = 0;
    leakcheck_internal::g_total_allocations = 0;
    leakcheck_internal::g_total_frees = 0;
    leakcheck_internal::g_total_requested_bytes = 0;
    leakcheck_internal::g_total_freed_bytes = 0;
    leakcheck_internal::g_dropped_history_records = 0;
    leakcheck_internal::g_allocation_sequence.store(1);
    leakcheck_internal::g_event_sequence.store(1);
    pthread_mutex_unlock(&leakcheck_internal::g_lock);

    leakcheck_internal::g_hook_guard -= 1;
}

size_t leakcheck_active_allocations(void) {
    size_t count;

    leakcheck_internal::ensure_initialized();
    pthread_mutex_lock(&leakcheck_internal::g_lock);
    count = leakcheck_internal::g_active_allocations;
    pthread_mutex_unlock(&leakcheck_internal::g_lock);

    return count;
}

size_t leakcheck_active_bytes(void) {
    size_t bytes;

    leakcheck_internal::ensure_initialized();
    pthread_mutex_lock(&leakcheck_internal::g_lock);
    bytes = leakcheck_internal::g_active_bytes;
    pthread_mutex_unlock(&leakcheck_internal::g_lock);

    return bytes;
}
