#include "leakcheck_internal.h"

namespace leakcheck_internal {

__thread int g_output_error = 0;

namespace {

// Reporting keeps the first I/O failure sticky so callers do not mistake a
// partially written report for a successful one.
void set_output_error(int error_code) {
    if (g_output_error == 0) {
        g_output_error = error_code == 0 ? EIO : error_code;
    }
}

}  // namespace

void reset_output_error(void) {
    g_output_error = 0;
}

int current_output_error(void) {
    return g_output_error;
}

void write_raw_bytes(int fd, const char *data, size_t length) {
    if (g_output_error != 0) {
        return;
    }

    while (length > 0) {
        ssize_t written = write(fd, data, length);
        if (written < 0) {
            // EINTR is transient; anything else marks the whole report write as failed.
            if (errno == EINTR) {
                continue;
            }
            set_output_error(errno);
            return;
        }
        if (written == 0) {
            set_output_error(EIO);
            return;
        }
        data += written;
        length -= (size_t)written;
    }
}

void write_raw_text(int fd, const char *text) {
    if (text == NULL) {
        return;
    }
    write_raw_bytes(fd, text, strlen(text));
}

void write_report_line(int fd, const char *format, ...) {
    char buffer[1024];
    va_list args;
    int length;

    va_start(args, format);
    length = vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    if (length <= 0) {
        return;
    }

    if ((size_t)length >= sizeof(buffer)) {
        length = (int)(sizeof(buffer) - 1U);
    }

    write_raw_bytes(fd, buffer, (size_t)length);
}

void report_frame(int fd, void *frame) {
    Dl_info info;

    // Symbolization is best-effort: if symbol names are missing we still emit
    // module-relative offsets so the report stays actionable.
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

int open_report_fd(void) {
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

int open_path_fd(const char *path) {
    if (path == NULL || *path == '\0') {
        errno = EINVAL;
        return -1;
    }

    return open(path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
}

void leakcheck_atexit(void) {
    // Emit the optional HTML artifact first so the textual report can refer to
    // a file that is already complete on disk.
    if (g_visual_report_path[0] != '\0') {
        (void)::leakcheck_write_visual_report(g_visual_report_path);
    }

    if (g_auto_report) {
        ::leakcheck_report();
    }
}

}  // namespace leakcheck_internal
