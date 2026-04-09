#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <string.h>
#include <unistd.h>

#include "leakcheck.h"

static char *build_message(const std::string &name) {
    const std::size_t length = name.size() + 32U;
    char *message = new char[length];
    std::snprintf(message, length, "hello from %s", name.c_str());
    return message;
}

static void pause_for_timeline(void) {
    ::usleep(15000);
}

int main(void) {
    char *message = nullptr;
    int *numbers = nullptr;
    char *scratch = nullptr;
    const char *visual_path = std::getenv("LEAKCHECK_DEMO_VISUAL_PATH");

    std::setvbuf(stdout, nullptr, _IONBF, 0);
    leakcheck_reset();

    if (visual_path == nullptr || *visual_path == '\0') {
        visual_path = "leakcheck-demo.html";
    }

    try {
        message = build_message("LeakCheck");
        pause_for_timeline();
        numbers = new int[16]();
    } catch (const std::bad_alloc &) {
        std::fprintf(stderr, "allocation failed\n");
        delete[] numbers;
        delete[] message;
        return 1;
    }

    pause_for_timeline();
    scratch = ::strdup("temporary buffer");

    if (scratch == nullptr) {
        std::fprintf(stderr, "allocation failed\n");
        delete[] numbers;
        delete[] message;
        return 1;
    }

    delete[] numbers;
    pause_for_timeline();
    ::free(scratch);
    pause_for_timeline();

    // Intentionally keep one C++ allocation alive so the demo always produces a visible leak report.
    std::printf("demo keeps one allocation on purpose: %s\n", message);
    std::printf("active allocations before exit: %zu\n", leakcheck_active_allocations());
    std::printf("active bytes before exit: %zu\n", leakcheck_active_bytes());
    if (leakcheck_write_visual_report(visual_path) == 0) {
        std::printf("visual report written to %s\n", visual_path);
    } else {
        std::fprintf(stderr, "failed to write visual report: %s\n", visual_path);
    }

    return 0;
}
