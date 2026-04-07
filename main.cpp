#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <string.h>

#include "leakcheck.h"

static char *build_message(const std::string &name) {
    const std::size_t length = name.size() + 32U;
    char *message = new char[length];
    std::snprintf(message, length, "hello from %s", name.c_str());
    return message;
}

int main(void) {
    char *message = nullptr;
    int *numbers = nullptr;
    char *scratch = nullptr;

    std::setvbuf(stdout, nullptr, _IONBF, 0);
    leakcheck_reset();

    try {
        message = build_message("LeakCheck");
        numbers = new int[16]();
    } catch (const std::bad_alloc &) {
        std::fprintf(stderr, "allocation failed\n");
        delete[] numbers;
        delete[] message;
        return 1;
    }

    scratch = ::strdup("temporary buffer");

    if (scratch == nullptr) {
        std::fprintf(stderr, "allocation failed\n");
        delete[] numbers;
        delete[] message;
        return 1;
    }

    delete[] numbers;
    ::free(scratch);

    // Intentionally keep one C++ allocation alive so the demo produces a visible leak report.
    // Intentionally keep one C++ allocation alive so the demo always prints a visible leak report.
    std::printf("demo keeps one allocation on purpose: %s\n", message);
    std::printf("active allocations before exit: %zu\n", leakcheck_active_allocations());
    std::printf("active bytes before exit: %zu\n", leakcheck_active_bytes());

    return 0;
}
