#include "leakcheck_internal.h"

void *malloc(size_t size) {
    return leakcheck_internal::allocate_with_api(size, "malloc");
}

void free(void *ptr) {
    leakcheck_internal::ensure_initialized();
    if (ptr == NULL) {
        return;
    }

    if (leakcheck_internal::is_bootstrap_ptr(ptr)) {
        return;
    }

    if (leakcheck_internal::g_hook_guard > 0) {
        if (leakcheck_internal::g_real.free_ptr != NULL) {
            leakcheck_internal::g_real.free_ptr(ptr);
        }
        return;
    }

    leakcheck_internal::g_hook_guard += 1;
    leakcheck_internal::track_free(ptr);
    if (leakcheck_internal::g_real.free_ptr != NULL) {
        leakcheck_internal::g_real.free_ptr(ptr);
    }
    leakcheck_internal::g_hook_guard -= 1;
}

void *calloc(size_t nmemb, size_t size) {
    void *ptr;
    size_t requested = 0;

    leakcheck_internal::ensure_initialized();
    if (leakcheck_internal::g_hook_guard > 0) {
        if (!leakcheck_internal::safe_mul_size(nmemb, size, &requested)) {
            return NULL;
        }
        if (leakcheck_internal::g_real.calloc_ptr != NULL) {
            return leakcheck_internal::g_real.calloc_ptr(nmemb, size);
        }
        ptr = leakcheck_internal::bootstrap_malloc(requested);
        if (ptr != NULL) {
            memset(ptr, 0, requested);
        }
        return ptr;
    }

    leakcheck_internal::g_hook_guard += 1;
    if (!leakcheck_internal::safe_mul_size(nmemb, size, &requested)) {
        leakcheck_internal::g_hook_guard -= 1;
        errno = ENOMEM;
        return NULL;
    }
    if (leakcheck_internal::g_real.calloc_ptr != NULL) {
        ptr = leakcheck_internal::g_real.calloc_ptr(nmemb, size);
    } else {
        ptr = leakcheck_internal::bootstrap_malloc(requested);
        if (ptr != NULL) {
            memset(ptr, 0, requested);
        }
    }

    leakcheck_internal::track_allocation(ptr, requested, "calloc");
    leakcheck_internal::g_hook_guard -= 1;
    return ptr;
}

void *realloc(void *ptr, size_t size) {
    void *new_ptr;

    leakcheck_internal::ensure_initialized();

    if (leakcheck_internal::g_hook_guard > 0) {
        if (leakcheck_internal::is_bootstrap_ptr(ptr)) {
            return leakcheck_internal::bootstrap_realloc(ptr, size);
        }
        return leakcheck_internal::g_real.realloc_ptr != NULL
                   ? leakcheck_internal::g_real.realloc_ptr(ptr, size)
                   : leakcheck_internal::bootstrap_realloc(ptr, size);
    }

    if (ptr == NULL) {
        return malloc(size);
    }

    if (size == 0) {
        free(ptr);
        return NULL;
    }

    leakcheck_internal::g_hook_guard += 1;
    if (leakcheck_internal::is_bootstrap_ptr(ptr)) {
        new_ptr = leakcheck_internal::bootstrap_realloc(ptr, size);
    } else if (leakcheck_internal::g_real.realloc_ptr != NULL) {
        new_ptr = leakcheck_internal::g_real.realloc_ptr(ptr, size);
    } else {
        new_ptr = leakcheck_internal::bootstrap_realloc(ptr, size);
    }

    if (new_ptr != NULL) {
        leakcheck_internal::track_reallocation(ptr, new_ptr, size, "realloc");
    }
    leakcheck_internal::g_hook_guard -= 1;
    return new_ptr;
}

void *reallocarray(void *ptr, size_t nmemb, size_t size) {
    void *new_ptr;
    size_t total_size;

    leakcheck_internal::ensure_initialized();

    if (!leakcheck_internal::safe_mul_size(nmemb, size, &total_size)) {
        errno = ENOMEM;
        return NULL;
    }

    if (leakcheck_internal::g_hook_guard > 0) {
        if (leakcheck_internal::g_real.reallocarray_ptr != NULL) {
            return leakcheck_internal::g_real.reallocarray_ptr(ptr, nmemb, size);
        }
        return realloc(ptr, total_size);
    }

    if (ptr == NULL) {
        return leakcheck_internal::allocate_with_api(total_size, "reallocarray");
    }

    if (total_size == 0) {
        free(ptr);
        return NULL;
    }

    leakcheck_internal::g_hook_guard += 1;
    if (leakcheck_internal::is_bootstrap_ptr(ptr)) {
        new_ptr = leakcheck_internal::bootstrap_realloc(ptr, total_size);
    } else if (leakcheck_internal::g_real.reallocarray_ptr != NULL) {
        new_ptr = leakcheck_internal::g_real.reallocarray_ptr(ptr, nmemb, size);
    } else if (leakcheck_internal::g_real.realloc_ptr != NULL) {
        new_ptr = leakcheck_internal::g_real.realloc_ptr(ptr, total_size);
    } else {
        new_ptr = leakcheck_internal::bootstrap_realloc(ptr, total_size);
    }

    if (new_ptr != NULL) {
        leakcheck_internal::track_reallocation(ptr, new_ptr, total_size, "reallocarray");
    }
    leakcheck_internal::g_hook_guard -= 1;
    return new_ptr;
}

int posix_memalign(void **memptr, size_t alignment, size_t size) {
    int result;

    leakcheck_internal::ensure_initialized();
    if (leakcheck_internal::g_hook_guard > 0) {
        if (leakcheck_internal::g_real.posix_memalign_ptr != NULL) {
            return leakcheck_internal::g_real.posix_memalign_ptr(memptr, alignment, size);
        }
        *memptr = NULL;
        return ENOSYS;
    }

    leakcheck_internal::g_hook_guard += 1;
    if (leakcheck_internal::g_real.posix_memalign_ptr != NULL) {
        result = leakcheck_internal::g_real.posix_memalign_ptr(memptr, alignment, size);
    } else {
        *memptr = NULL;
        result = ENOSYS;
    }

    if (result == 0) {
        leakcheck_internal::track_allocation(*memptr, size, "posix_memalign");
    }
    leakcheck_internal::g_hook_guard -= 1;
    return result;
}

void *aligned_alloc(size_t alignment, size_t size) {
    void *ptr;

    leakcheck_internal::ensure_initialized();
    if (leakcheck_internal::g_hook_guard > 0) {
        return leakcheck_internal::g_real.aligned_alloc_ptr != NULL
                   ? leakcheck_internal::g_real.aligned_alloc_ptr(alignment, size)
                   : NULL;
    }

    leakcheck_internal::g_hook_guard += 1;
    ptr = leakcheck_internal::g_real.aligned_alloc_ptr != NULL
              ? leakcheck_internal::g_real.aligned_alloc_ptr(alignment, size)
              : NULL;
    leakcheck_internal::track_allocation(ptr, size, "aligned_alloc");
    leakcheck_internal::g_hook_guard -= 1;
    return ptr;
}

void *memalign(size_t alignment, size_t size) {
    void *ptr;

    leakcheck_internal::ensure_initialized();
    if (leakcheck_internal::g_hook_guard > 0) {
        return leakcheck_internal::g_real.memalign_ptr != NULL
                   ? leakcheck_internal::g_real.memalign_ptr(alignment, size)
                   : NULL;
    }

    leakcheck_internal::g_hook_guard += 1;
    ptr = leakcheck_internal::g_real.memalign_ptr != NULL
              ? leakcheck_internal::g_real.memalign_ptr(alignment, size)
              : NULL;
    leakcheck_internal::track_allocation(ptr, size, "memalign");
    leakcheck_internal::g_hook_guard -= 1;
    return ptr;
}

void *valloc(size_t size) {
    void *ptr;

    leakcheck_internal::ensure_initialized();
    if (leakcheck_internal::g_hook_guard > 0) {
        return leakcheck_internal::g_real.valloc_ptr != NULL ? leakcheck_internal::g_real.valloc_ptr(size) : NULL;
    }

    leakcheck_internal::g_hook_guard += 1;
    ptr = leakcheck_internal::g_real.valloc_ptr != NULL ? leakcheck_internal::g_real.valloc_ptr(size) : NULL;
    leakcheck_internal::track_allocation(ptr, size, "valloc");
    leakcheck_internal::g_hook_guard -= 1;
    return ptr;
}

void *pvalloc(size_t size) {
    void *ptr;

    leakcheck_internal::ensure_initialized();
    if (leakcheck_internal::g_hook_guard > 0) {
        return leakcheck_internal::g_real.pvalloc_ptr != NULL ? leakcheck_internal::g_real.pvalloc_ptr(size) : NULL;
    }

    leakcheck_internal::g_hook_guard += 1;
    ptr = leakcheck_internal::g_real.pvalloc_ptr != NULL ? leakcheck_internal::g_real.pvalloc_ptr(size) : NULL;
    leakcheck_internal::track_allocation(ptr, size, "pvalloc");
    leakcheck_internal::g_hook_guard -= 1;
    return ptr;
}

char *strdup(const char *source) {
    char *ptr;
    size_t size;

    leakcheck_internal::ensure_initialized();
    if (leakcheck_internal::g_hook_guard > 0) {
        return leakcheck_internal::g_real.strdup_ptr != NULL ? leakcheck_internal::g_real.strdup_ptr(source) : NULL;
    }

    leakcheck_internal::g_hook_guard += 1;
    ptr = leakcheck_internal::g_real.strdup_ptr != NULL ? leakcheck_internal::g_real.strdup_ptr(source) : NULL;
    size = strlen(source) + 1U;
    leakcheck_internal::track_allocation(ptr, size, "strdup");
    leakcheck_internal::g_hook_guard -= 1;
    return ptr;
}

char *strndup(const char *source, size_t max_length) {
    char *ptr;
    size_t source_length;

    leakcheck_internal::ensure_initialized();
    if (leakcheck_internal::g_hook_guard > 0) {
        return leakcheck_internal::g_real.strndup_ptr != NULL
                   ? leakcheck_internal::g_real.strndup_ptr(source, max_length)
                   : NULL;
    }

    leakcheck_internal::g_hook_guard += 1;
    ptr = leakcheck_internal::g_real.strndup_ptr != NULL
              ? leakcheck_internal::g_real.strndup_ptr(source, max_length)
              : NULL;
    source_length = strnlen(source, max_length) + 1U;
    leakcheck_internal::track_allocation(ptr, source_length, "strndup");
    leakcheck_internal::g_hook_guard -= 1;
    return ptr;
}

void *operator new(size_t size) {
    void *ptr = leakcheck_internal::allocate_with_api(size == 0 ? 1 : size, "operator new");
    if (ptr == NULL) {
        throw std::bad_alloc();
    }
    return ptr;
}

void *operator new[](size_t size) {
    void *ptr = leakcheck_internal::allocate_with_api(size == 0 ? 1 : size, "operator new[]");
    if (ptr == NULL) {
        throw std::bad_alloc();
    }
    return ptr;
}

void *operator new(size_t size, const std::nothrow_t &) noexcept {
    return leakcheck_internal::allocate_with_api(size == 0 ? 1 : size, "operator new nothrow");
}

void *operator new[](size_t size, const std::nothrow_t &) noexcept {
    return leakcheck_internal::allocate_with_api(size == 0 ? 1 : size, "operator new[] nothrow");
}

void *operator new(size_t size, std::align_val_t alignment) {
    void *ptr = leakcheck_internal::allocate_aligned_with_api(size == 0 ? 1 : size,
                                                              (size_t)alignment,
                                                              "operator new aligned");
    if (ptr == NULL) {
        throw std::bad_alloc();
    }
    return ptr;
}

void *operator new[](size_t size, std::align_val_t alignment) {
    void *ptr = leakcheck_internal::allocate_aligned_with_api(size == 0 ? 1 : size,
                                                              (size_t)alignment,
                                                              "operator new[] aligned");
    if (ptr == NULL) {
        throw std::bad_alloc();
    }
    return ptr;
}

void *operator new(size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    return leakcheck_internal::allocate_aligned_with_api(size == 0 ? 1 : size,
                                                         (size_t)alignment,
                                                         "operator new aligned nothrow");
}

void *operator new[](size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    return leakcheck_internal::allocate_aligned_with_api(size == 0 ? 1 : size,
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
    leakcheck_internal::ensure_initialized();
}
