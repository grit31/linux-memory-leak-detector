#include "leakcheck_internal.h"

int leakcheck_write_visual_report(const char *path) {
    int fd;
    int close_result;
    int output_error;
    leakcheck_internal::visual_snapshot_t snapshot;

    leakcheck_internal::ensure_initialized();

    if (leakcheck_internal::g_hook_guard > 0) {
        errno = EBUSY;
        return -1;
    }

    leakcheck_internal::g_hook_guard += 1;
    leakcheck_internal::initialize_visual_snapshot(&snapshot);
    if (leakcheck_internal::capture_visual_snapshot(&snapshot) != 0) {
        leakcheck_internal::g_hook_guard -= 1;
        return -1;
    }

    fd = leakcheck_internal::open_path_fd(path);
    if (fd < 0) {
        leakcheck_internal::release_visual_snapshot(&snapshot);
        leakcheck_internal::g_hook_guard -= 1;
        return -1;
    }

    leakcheck_internal::reset_output_error();
    leakcheck_internal::write_visual_report_snapshot(fd, &snapshot);
    output_error = leakcheck_internal::current_output_error();
    leakcheck_internal::reset_output_error();
    close_result = close(fd);
    leakcheck_internal::release_visual_snapshot(&snapshot);

    leakcheck_internal::g_hook_guard -= 1;

    if (output_error != 0) {
        errno = output_error;
        return -1;
    }

    if (close_result != 0) {
        return -1;
    }

    return 0;
}

void leakcheck_report(void) {
    int fd;
    int should_close = 0;
    size_t bucket;
    size_t leaked_allocations;
    size_t leaked_bytes;

    leakcheck_internal::ensure_initialized();

    if (leakcheck_internal::g_hook_guard > 0) {
        return;
    }

    leakcheck_internal::g_hook_guard += 1;

    fd = leakcheck_internal::open_report_fd();
    if (fd != STDERR_FILENO) {
        should_close = 1;
    }

    leakcheck_internal::reset_output_error();
    pthread_mutex_lock(&leakcheck_internal::g_lock);
    leaked_allocations = leakcheck_internal::g_active_allocations;
    leaked_bytes = leakcheck_internal::g_active_bytes;

    leakcheck_internal::write_report_line(fd, "========== LeakCheck Report ==========\n");
    leakcheck_internal::write_report_line(fd, "Active allocations: %zu\n", leaked_allocations);
    leakcheck_internal::write_report_line(fd, "Active bytes      : %zu\n", leaked_bytes);
    leakcheck_internal::write_report_line(fd, "Total allocations : %llu\n", leakcheck_internal::g_total_allocations);
    leakcheck_internal::write_report_line(fd, "Total frees       : %llu\n", leakcheck_internal::g_total_frees);
    leakcheck_internal::write_report_line(fd, "Requested bytes   : %zu\n", leakcheck_internal::g_total_requested_bytes);
    leakcheck_internal::write_report_line(fd, "Freed bytes       : %zu\n", leakcheck_internal::g_total_freed_bytes);
    if (leakcheck_internal::g_visual_report_path[0] != '\0') {
        leakcheck_internal::write_report_line(fd, "Visual report     : %s\n", leakcheck_internal::g_visual_report_path);
    }

    if (leaked_allocations == 0) {
        leakcheck_internal::write_report_line(fd, "Leak summary      : no leaks detected\n");
    } else {
        leakcheck_internal::write_report_line(fd, "Leak summary      : %zu leaked allocation(s)\n", leaked_allocations);
        for (bucket = 0; bucket < leakcheck_internal::LEAKCHECK_BUCKET_COUNT; ++bucket) {
            leakcheck_internal::allocation_record_t *record = leakcheck_internal::g_buckets[bucket];
            while (record != NULL) {
                int frame_index;
                int frame_limit;
                leakcheck_internal::lifetime_record_t *history = record->history;

                if (history == NULL) {
                    record = record->next;
                    continue;
                }

                frame_limit = history->frame_count;
                if (frame_limit > leakcheck_internal::g_report_frame_limit) {
                    frame_limit = leakcheck_internal::g_report_frame_limit;
                }

                leakcheck_internal::write_report_line(
                    fd,
                    "\n[#%llu] ptr=%p size=%zu api=%s tid=%lu module=%s symbol=%s\n",
                    history->sequence,
                    history->ptr,
                    history->size,
                    history->api_name == NULL ? "unknown" : history->api_name,
                    history->alloc_thread_id,
                    leakcheck_internal::display_module_name(history),
                    leakcheck_internal::display_symbol_name(history)
                );

                for (frame_index = 0; frame_index < frame_limit; ++frame_index) {
                    leakcheck_internal::report_frame(fd, history->frames[frame_index]);
                }

                record = record->next;
            }
        }
    }

    leakcheck_internal::write_report_line(fd, "======================================\n");
    pthread_mutex_unlock(&leakcheck_internal::g_lock);

    if (should_close) {
        close(fd);
    }
    leakcheck_internal::reset_output_error();

    if (leakcheck_internal::g_abort_on_leak && leaked_allocations > 0) {
        abort();
    }

    leakcheck_internal::g_hook_guard -= 1;
}
