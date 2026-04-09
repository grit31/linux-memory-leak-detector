#include "leakcheck_internal.h"

namespace leakcheck_internal {

namespace {

// Bootstrap allocations are tagged in-place so the tracker can recognize them
// later without consulting the main hash tables.
bootstrap_header_t *bootstrap_header_from_ptr(const void *ptr) {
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

size_t bootstrap_size(const void *ptr) {
    bootstrap_header_t *header = bootstrap_header_from_ptr(ptr);
    return header == NULL ? 0 : header->size;
}

size_t hash_pointer(const void *ptr) {
    uintptr_t value = (uintptr_t)ptr;
    return (value >> 4U) & (LEAKCHECK_BUCKET_COUNT - 1U);
}

int capture_frames(void **frames, int max_frames) {
    void *scratch[LEAKCHECK_FRAME_SCRATCH];
    int count;
    int skip = 2;

    // Drop the tracker frames so attribution starts at the intercepted caller.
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

void resolve_origin(void **frames,
                    int frame_count,
                    char *module_name,
                    size_t module_capacity,
                    char *symbol_name,
                    size_t symbol_capacity) {
    int index;
    const char *fallback_module = NULL;
    const char *fallback_symbol = NULL;

    if (module_capacity > 0) {
        module_name[0] = '\0';
    }
    if (symbol_capacity > 0) {
        symbol_name[0] = '\0';
    }

    // Prefer the first non-tracker frame for module ownership, but keep a
    // fallback in case every resolved frame still points back to LeakCheck.
    for (index = 0; index < frame_count; ++index) {
        Dl_info info;

        if (dladdr(frames[index], &info) == 0) {
            continue;
        }

        if (fallback_module == NULL && info.dli_fname != NULL) {
            fallback_module = info.dli_fname;
        }

        if (fallback_symbol == NULL && info.dli_sname != NULL) {
            fallback_symbol = info.dli_sname;
        }

        if (g_self_module_path[0] != '\0' &&
            info.dli_fname != NULL &&
            strcmp(info.dli_fname, g_self_module_path) == 0) {
            continue;
        }

        if (module_name[0] == '\0' && info.dli_fname != NULL) {
            copy_string(module_name, module_capacity, info.dli_fname);
        }

        if (symbol_name[0] == '\0' && info.dli_sname != NULL) {
            copy_string(symbol_name, symbol_capacity, info.dli_sname);
        }

        if (module_name[0] != '\0' && symbol_name[0] != '\0') {
            break;
        }
    }

    if (module_name[0] == '\0' && fallback_module != NULL) {
        copy_string(module_name, module_capacity, fallback_module);
    }

    if (symbol_name[0] == '\0' && fallback_symbol != NULL) {
        copy_string(symbol_name, symbol_capacity, fallback_symbol);
    }
}

allocation_record_t *acquire_active_record(void) {
    allocation_record_t *record;
    allocation_record_t *slab;
    size_t slab_size;
    size_t index;

    pthread_mutex_lock(&g_lock);

    if (g_free_active_records == NULL) {
        // Metadata comes from mmap-backed slabs so tracking malloc does not
        // need to call malloc again.
        slab_size = sizeof(allocation_record_t) * LEAKCHECK_ACTIVE_RECORDS_PER_SLAB;
        slab = (allocation_record_t *)mmap(NULL, slab_size, PROT_READ | PROT_WRITE,
                                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (slab != MAP_FAILED) {
            for (index = 0; index < LEAKCHECK_ACTIVE_RECORDS_PER_SLAB; ++index) {
                slab[index].next = g_free_active_records;
                g_free_active_records = &slab[index];
            }
        }
    }

    record = g_free_active_records;
    if (record != NULL) {
        g_free_active_records = record->next;
    }

    pthread_mutex_unlock(&g_lock);

    if (record != NULL) {
        memset(record, 0, sizeof(*record));
    }

    return record;
}

lifetime_record_t *acquire_history_record(void) {
    lifetime_record_t *record;
    lifetime_record_t *slab;
    size_t slab_size;
    size_t index;

    pthread_mutex_lock(&g_lock);

    if (g_free_history_records == NULL) {
        // History records are also slab-backed because they are allocated on
        // the hot path of every intercepted allocation.
        slab_size = sizeof(lifetime_record_t) * LEAKCHECK_HISTORY_RECORDS_PER_SLAB;
        slab = (lifetime_record_t *)mmap(NULL, slab_size, PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (slab != MAP_FAILED) {
            for (index = 0; index < LEAKCHECK_HISTORY_RECORDS_PER_SLAB; ++index) {
                slab[index].next = g_free_history_records;
                g_free_history_records = &slab[index];
            }
        }
    }

    record = g_free_history_records;
    if (record != NULL) {
        g_free_history_records = record->next;
    }

    pthread_mutex_unlock(&g_lock);

    if (record != NULL) {
        memset(record, 0, sizeof(*record));
    }

    return record;
}

void append_history_locked(lifetime_record_t *record) {
    if (record == NULL) {
        return;
    }

    record->next = NULL;
    record->prev = g_history_tail;
    if (g_history_tail == NULL) {
        g_history_head = record;
        g_history_tail = record;
        return;
    }

    g_history_tail->next = record;
    g_history_tail = record;
}

void unlink_history_locked(lifetime_record_t *record) {
    if (record == NULL) {
        return;
    }

    if (record->prev != NULL) {
        record->prev->next = record->next;
    } else {
        g_history_head = record->next;
    }

    if (record->next != NULL) {
        record->next->prev = record->prev;
    } else {
        g_history_tail = record->prev;
    }

    record->next = NULL;
    record->prev = NULL;
}

void append_completed_history_locked(lifetime_record_t *record) {
    if (record == NULL) {
        return;
    }

    // Completed lifetimes stay in recency order so the visual report can keep a
    // bounded tail of recent frees without ever evicting live allocations.
    record->completed_next = NULL;
    record->completed_prev = g_completed_history_tail;
    if (g_completed_history_tail == NULL) {
        g_completed_history_head = record;
        g_completed_history_tail = record;
    } else {
        g_completed_history_tail->completed_next = record;
        g_completed_history_tail = record;
    }

    g_completed_history_count += 1U;
}

void unlink_completed_history_locked(lifetime_record_t *record) {
    if (record == NULL) {
        return;
    }

    if (record->completed_prev != NULL) {
        record->completed_prev->completed_next = record->completed_next;
    } else {
        g_completed_history_head = record->completed_next;
    }

    if (record->completed_next != NULL) {
        record->completed_next->completed_prev = record->completed_prev;
    } else {
        g_completed_history_tail = record->completed_prev;
    }

    record->completed_next = NULL;
    record->completed_prev = NULL;
    if (g_completed_history_count > 0) {
        g_completed_history_count -= 1U;
    }
}

void trim_completed_history_locked(void) {
    while (g_completed_history_count > g_completed_history_limit) {
        lifetime_record_t *record = g_completed_history_head;

        if (record == NULL) {
            g_completed_history_count = 0;
            g_completed_history_tail = NULL;
            break;
        }

        // Evict the oldest completed lifetime from both linked views before
        // recycling the record back into the slab free list.
        unlink_completed_history_locked(record);
        unlink_history_locked(record);
        release_history_record_locked(record);
        g_dropped_history_records += 1U;
    }
}

lifetime_record_t *remove_record_locked(void *ptr, size_t *size_out) {
    allocation_record_t **slot;
    allocation_record_t *record;
    lifetime_record_t *history;

    if (size_out != NULL) {
        *size_out = 0;
    }

    slot = &g_buckets[hash_pointer(ptr)];
    while (*slot != NULL && (*slot)->ptr != ptr) {
        slot = &(*slot)->next;
    }

    if (*slot == NULL) {
        return NULL;
    }

    record = *slot;
    history = record->history;
    *slot = record->next;

    if (size_out != NULL && history != NULL) {
        *size_out = history->size;
    }

    release_active_record_locked(record);
    return history;
}

}  // namespace

void *bootstrap_malloc(size_t size) {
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

int is_bootstrap_ptr(const void *ptr) {
    return bootstrap_header_from_ptr(ptr) != NULL;
}

void *bootstrap_realloc(void *ptr, size_t size) {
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

void release_active_record_locked(allocation_record_t *record) {
    if (record == NULL) {
        return;
    }

    record->next = g_free_active_records;
    g_free_active_records = record;
}

void release_history_record_locked(lifetime_record_t *record) {
    if (record == NULL) {
        return;
    }

    record->next = NULL;
    record->prev = NULL;
    record->completed_next = NULL;
    record->completed_prev = NULL;
    record->next = g_free_history_records;
    g_free_history_records = record;
}

int lifetime_is_live(const lifetime_record_t *record) {
    return record != NULL && record->end_event == 0;
}

void track_allocation(void *ptr, size_t size, const char *api_name) {
    allocation_record_t *active_record;
    lifetime_record_t *history_record;

    if (ptr == NULL) {
        return;
    }

    active_record = acquire_active_record();
    history_record = acquire_history_record();
    if (active_record == NULL || history_record == NULL) {
        pthread_mutex_lock(&g_lock);
        release_active_record_locked(active_record);
        release_history_record_locked(history_record);
        pthread_mutex_unlock(&g_lock);
        return;
    }

    // Capture the expensive per-allocation metadata before publishing the
    // record into global structures, which keeps the lock hold time smaller.
    history_record->ptr = ptr;
    history_record->size = size;
    history_record->sequence = g_allocation_sequence.fetch_add(1);
    history_record->start_event = g_event_sequence.fetch_add(1);
    history_record->allocation_timestamp_ns = current_time_ns();
    history_record->alloc_thread_id = current_thread_id();
    history_record->api_name = api_name;
    history_record->frame_count = capture_frames(history_record->frames, LEAKCHECK_MAX_FRAMES);
    resolve_origin(history_record->frames,
                   history_record->frame_count,
                   history_record->module_name,
                   sizeof(history_record->module_name),
                   history_record->symbol_name,
                   sizeof(history_record->symbol_name));

    active_record->ptr = ptr;
    active_record->history = history_record;

    pthread_mutex_lock(&g_lock);
    active_record->next = g_buckets[hash_pointer(ptr)];
    g_buckets[hash_pointer(ptr)] = active_record;
    append_history_locked(history_record);
    g_active_allocations += 1U;
    g_active_bytes += size;
    g_total_allocations += 1U;
    g_total_requested_bytes += size;
    pthread_mutex_unlock(&g_lock);
}

void track_free(void *ptr) {
    lifetime_record_t *history_record;
    size_t size = 0;
    unsigned long long timestamp_ns;
    unsigned long thread_id;

    if (ptr == NULL) {
        return;
    }

    timestamp_ns = current_time_ns();
    thread_id = current_thread_id();

    pthread_mutex_lock(&g_lock);
    history_record = remove_record_locked(ptr, &size);
    if (history_record != NULL) {
        // Closing a lifetime updates the live counters and also feeds the
        // bounded "recently freed" history used by the visual report.
        history_record->end_event = g_event_sequence.fetch_add(1);
        history_record->free_timestamp_ns = timestamp_ns;
        history_record->free_thread_id = thread_id;
        append_completed_history_locked(history_record);
        trim_completed_history_locked();
        g_active_allocations -= 1U;
        g_active_bytes -= size;
        g_total_frees += 1U;
        g_total_freed_bytes += size;
    }
    pthread_mutex_unlock(&g_lock);
}

void track_reallocation(void *old_ptr, void *new_ptr, size_t new_size, const char *api_name) {
    if (old_ptr != NULL) {
        track_free(old_ptr);
    }

    if (new_ptr != NULL) {
        track_allocation(new_ptr, new_size, api_name);
    }
}

void *allocate_with_api(size_t size, const char *api_name) {
    void *ptr;

    ensure_initialized();
    if (g_hook_guard > 0) {
        return g_real.malloc_ptr != NULL ? g_real.malloc_ptr(size) : bootstrap_malloc(size);
    }

    // Funnel the allocation front doors through one helper so recursion
    // handling and metadata capture stay consistent across APIs.
    g_hook_guard += 1;
    ptr = g_real.malloc_ptr != NULL ? g_real.malloc_ptr(size) : bootstrap_malloc(size);
    track_allocation(ptr, size, api_name);
    g_hook_guard -= 1;
    return ptr;
}

void *allocate_aligned_with_api(size_t size, size_t alignment, const char *api_name) {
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

}  // namespace leakcheck_internal
