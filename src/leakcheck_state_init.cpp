#include "leakcheck_internal.h"

namespace leakcheck_internal {

namespace {

int parse_bool_env(const char *name, int default_value) {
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

size_t parse_size_env(const char *name, size_t default_value) {
    const char *value = getenv(name);
    char *endptr = NULL;
    unsigned long long parsed;

    if (value == NULL || *value == '\0') {
        return default_value;
    }

    errno = 0;
    parsed = strtoull(value, &endptr, 10);
    if (errno != 0 || endptr == value || (endptr != NULL && *endptr != '\0')) {
        return default_value;
    }

    if (parsed > (unsigned long long)SIZE_MAX) {
        return default_value;
    }

    return (size_t)parsed;
}

void initialize_real_functions(void) {
    const char *path_env;
    const char *frame_env;
    const char *visual_env;
    size_t completed_history_limit;
    char *endptr = NULL;
    long parsed_frames;
    Dl_info self_info;

    // Resolve the real libc entry points under the recursion guard before any
    // intercepted allocation path has a chance to run tracking logic.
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

    if (dladdr((void *)&::leakcheck_report, &self_info) != 0 && self_info.dli_fname != NULL) {
        copy_string(g_self_module_path, sizeof(g_self_module_path), self_info.dli_fname);
    }

    // Environment variables let preload users tune reporting behavior without
    // changing their application code.
    g_auto_report = parse_bool_env("LEAKCHECK_AUTO_REPORT", 1);
    g_abort_on_leak = parse_bool_env("LEAKCHECK_ABORT_ON_LEAK", 0);
    completed_history_limit = parse_size_env("LEAKCHECK_MAX_COMPLETED_HISTORY",
                                             LEAKCHECK_DEFAULT_COMPLETED_HISTORY_LIMIT);
    g_completed_history_limit = completed_history_limit;

    path_env = getenv("LEAKCHECK_REPORT_PATH");
    if (path_env != NULL && *path_env != '\0') {
        copy_string(g_report_path, sizeof(g_report_path), path_env);
    }

    visual_env = getenv("LEAKCHECK_VISUAL_REPORT_PATH");
    if (visual_env != NULL && *visual_env != '\0') {
        copy_string(g_visual_report_path, sizeof(g_visual_report_path), visual_env);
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

}  // namespace

void ensure_initialized(void) {
    // pthread_once keeps initialization serialized even when the first few
    // allocations happen concurrently on different threads.
    (void)pthread_once(&g_init_once, initialize_real_functions);
}

}  // namespace leakcheck_internal
