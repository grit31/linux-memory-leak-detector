#include "leakcheck_internal.h"

namespace leakcheck_internal {

namespace {

double ns_to_ms(unsigned long long value) {
    return (double)value / 1000000.0;
}

void write_html_escaped(int fd, const char *text) {
    const char *cursor = text == NULL ? "" : text;

    while (*cursor != '\0') {
        switch (*cursor) {
            case '&':
                write_raw_text(fd, "&amp;");
                break;
            case '<':
                write_raw_text(fd, "&lt;");
                break;
            case '>':
                write_raw_text(fd, "&gt;");
                break;
            case '"':
                write_raw_text(fd, "&quot;");
                break;
            case '\'':
                write_raw_text(fd, "&#39;");
                break;
            default:
                write_raw_bytes(fd, cursor, 1U);
                break;
        }
        ++cursor;
    }
}

void write_html_escaped_limited(int fd, const char *text, size_t limit) {
    const char *cursor = text == NULL ? "" : text;
    size_t count = 0;

    while (*cursor != '\0' && count < limit) {
        switch (*cursor) {
            case '&':
                write_raw_text(fd, "&amp;");
                break;
            case '<':
                write_raw_text(fd, "&lt;");
                break;
            case '>':
                write_raw_text(fd, "&gt;");
                break;
            case '"':
                write_raw_text(fd, "&quot;");
                break;
            case '\'':
                write_raw_text(fd, "&#39;");
                break;
            default:
                write_raw_bytes(fd, cursor, 1U);
                break;
        }
        ++cursor;
        ++count;
    }

    if (*cursor != '\0') {
        write_raw_text(fd, "...");
    }
}

int module_seen_earlier_in_snapshot(const visual_snapshot_t *snapshot, size_t target_index) {
    const char *module_name;
    size_t index;

    if (snapshot == NULL || target_index >= snapshot->record_count) {
        return 0;
    }

    // Snapshot helpers only look at copied records, so HTML generation can run
    // without holding the global tracker lock.
    module_name = display_module_name(&snapshot->records[target_index]);
    for (index = 0; index < target_index; ++index) {
        if (lifetime_is_live(&snapshot->records[index]) &&
            strcmp(display_module_name(&snapshot->records[index]), module_name) == 0) {
            return 1;
        }
    }

    return 0;
}

void summarize_live_module_in_snapshot(const visual_snapshot_t *snapshot,
                                       const char *module_name,
                                       size_t *count_out,
                                       size_t *bytes_out,
                                       unsigned long long *oldest_timestamp_out) {
    size_t index;
    size_t count = 0;
    size_t bytes = 0;
    unsigned long long oldest = 0;

    if (snapshot == NULL) {
        if (count_out != NULL) {
            *count_out = 0;
        }
        if (bytes_out != NULL) {
            *bytes_out = 0;
        }
        if (oldest_timestamp_out != NULL) {
            *oldest_timestamp_out = 0;
        }
        return;
    }

    for (index = 0; index < snapshot->record_count; ++index) {
        const lifetime_record_t *record = &snapshot->records[index];

        if (!lifetime_is_live(record) || strcmp(display_module_name(record), module_name) != 0) {
            continue;
        }

        count += 1U;
        bytes += record->size;
        if (oldest == 0 || record->allocation_timestamp_ns < oldest) {
            oldest = record->allocation_timestamp_ns;
        }
    }

    if (count_out != NULL) {
        *count_out = count;
    }
    if (bytes_out != NULL) {
        *bytes_out = bytes;
    }
    if (oldest_timestamp_out != NULL) {
        *oldest_timestamp_out = oldest;
    }
}

size_t collect_top_live_allocations_in_snapshot(const visual_snapshot_t *snapshot,
                                                const lifetime_record_t **records_out,
                                                size_t capacity) {
    size_t snapshot_index;
    size_t count = 0;

    if (snapshot == NULL || capacity == 0) {
        return 0;
    }

    for (snapshot_index = 0; snapshot_index < snapshot->record_count; ++snapshot_index) {
        const lifetime_record_t *record = &snapshot->records[snapshot_index];
        size_t insert_at = 0;
        size_t index;

        if (!lifetime_is_live(record)) {
            continue;
        }

        while (insert_at < count && records_out[insert_at]->size >= record->size) {
            insert_at += 1U;
        }

        if (insert_at >= capacity) {
            continue;
        }

        if (count < capacity) {
            count += 1U;
        }

        for (index = count; index > insert_at + 1U; --index) {
            records_out[index - 1U] = records_out[index - 2U];
        }
        records_out[insert_at] = record;
    }

    return count;
}

void write_html_header(int fd) {
    write_raw_text(fd,
                   "<!DOCTYPE html>\n"
                   "<html lang=\"en\">\n"
                   "<head>\n"
                   "<meta charset=\"utf-8\">\n"
                   "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
                   "<title>LeakCheck Visual Report</title>\n"
                   "<style>\n"
                   ":root{--bg:#f4efe4;--ink:#16324f;--panel:rgba(255,255,255,0.82);--line:#d7c9b4;"
                   "--accent:#f4a261;--accent-strong:#e76f51;--safe:#2a9d8f;--muted:#6c7a89;--shadow:0 18px 50px rgba(22,50,79,.12);}\n"
                   "*{box-sizing:border-box}body{margin:0;font-family:\"Trebuchet MS\",\"Gill Sans\",sans-serif;"
                   "color:var(--ink);background:radial-gradient(circle at top left,#fff6df 0,#f4efe4 40%,#e7efe9 100%);}\n"
                   ".page{max-width:1240px;margin:0 auto;padding:36px 22px 60px;}\n"
                   "header{padding:28px 30px;border-radius:28px;background:linear-gradient(135deg,rgba(255,255,255,.92),rgba(245,231,210,.9));"
                   "box-shadow:var(--shadow);position:relative;overflow:hidden;}\n"
                   "header:after{content:\"\";position:absolute;right:-80px;top:-70px;width:220px;height:220px;border-radius:50%;"
                   "background:radial-gradient(circle,rgba(244,162,97,.32),rgba(244,162,97,0));}\n"
                   ".eyebrow{margin:0 0 8px;font-size:13px;letter-spacing:.18em;text-transform:uppercase;color:var(--accent-strong);}\n"
                   "h1{margin:0 0 8px;font-size:38px;line-height:1.1;}header p:last-child{margin:0;max-width:760px;color:var(--muted);}\n"
                   ".cards{display:grid;grid-template-columns:repeat(auto-fit,minmax(180px,1fr));gap:16px;margin:22px 0;}\n"
                   ".card,.panel{background:var(--panel);backdrop-filter:blur(8px);border:1px solid rgba(255,255,255,.7);box-shadow:var(--shadow);}\n"
                   ".card{padding:18px 20px;border-radius:22px;} .card strong{display:block;font-size:30px;margin-top:6px;}\n"
                   ".card span{color:var(--muted);font-size:12px;letter-spacing:.08em;text-transform:uppercase;}\n"
                   ".panel{padding:22px 24px;border-radius:26px;margin-top:20px;overflow:hidden;}\n"
                   ".panel h2{margin:0 0 6px;font-size:24px;}.panel p{margin:0 0 14px;color:var(--muted);}\n"
                   "table{width:100%;border-collapse:collapse;font-size:14px;}th,td{padding:11px 12px;border-bottom:1px solid rgba(22,50,79,.08);text-align:left;vertical-align:top;}\n"
                   "th{font-size:12px;letter-spacing:.08em;text-transform:uppercase;color:var(--muted);}td.num{text-align:right;font-variant-numeric:tabular-nums;}\n"
                   ".pill{display:inline-block;padding:4px 10px;border-radius:999px;font-size:12px;font-weight:700;letter-spacing:.04em;}\n"
                   ".pill.live{background:rgba(231,111,81,.14);color:var(--accent-strong);} .pill.done{background:rgba(42,157,143,.16);color:var(--safe);}\n"
                   "svg{width:100%;height:auto;border-radius:20px;background:linear-gradient(180deg,rgba(255,255,255,.62),rgba(244,239,228,.94));border:1px solid rgba(22,50,79,.06);}\n"
                   ".caption{font-size:13px;color:var(--muted);margin-top:10px;}\n"
                   "@media (max-width:760px){.page{padding:20px 14px 44px;}header{padding:22px 20px;}h1{font-size:30px;}th:nth-child(5),td:nth-child(5),th:nth-child(6),td:nth-child(6){display:none;}}\n"
                   "</style>\n"
                   "</head>\n"
                   "<body>\n"
                   "<div class=\"page\">\n"
                   "<header>\n"
                   "<p class=\"eyebrow\">LeakCheck Visual Report</p>\n"
                   "<h1>Memory Lifetime Atlas</h1>\n"
                   "<p>The report combines an allocation timeline, live-leak module attribution, and an ownership graph so you can move from raw leak logs to a visual root-cause view.</p>\n"
                   "</header>\n");
}

void write_html_summary_cards(int fd, const visual_snapshot_t *snapshot) {
    write_raw_text(fd, "<section class=\"cards\">\n");
    write_report_line(fd,
                      "<div class=\"card\"><span>Live allocations</span><strong>%zu</strong></div>\n",
                      snapshot == NULL ? 0U : snapshot->active_allocations);
    write_report_line(fd,
                      "<div class=\"card\"><span>Live bytes</span><strong>%zu</strong></div>\n",
                      snapshot == NULL ? 0U : snapshot->active_bytes);
    write_report_line(fd,
                      "<div class=\"card\"><span>Total allocations</span><strong>%llu</strong></div>\n",
                      snapshot == NULL ? 0ULL : snapshot->total_allocations);
    write_report_line(fd,
                      "<div class=\"card\"><span>Total frees</span><strong>%llu</strong></div>\n",
                      snapshot == NULL ? 0ULL : snapshot->total_frees);
    write_report_line(fd,
                      "<div class=\"card\"><span>Retained lifetimes</span><strong>%zu</strong></div>\n",
                      snapshot == NULL ? 0U : snapshot->record_count);
    if (snapshot != NULL && snapshot->dropped_history_records > 0) {
        write_report_line(fd,
                          "<div class=\"card\"><span>Dropped history</span><strong>%llu</strong></div>\n",
                          snapshot->dropped_history_records);
    }
    write_raw_text(fd, "</section>\n");
}

void write_html_timeline(int fd, const visual_snapshot_t *snapshot, unsigned long long now_ns) {
    size_t row_index = 0;
    unsigned long long min_ns = 0;
    unsigned long long max_ns = 0;
    const int svg_width = 1120;
    const int label_width = 310;
    const int right_padding = 36;
    const int row_height = 34;
    const int top_padding = 52;
    const int bottom_padding = 32;
    int svg_height;
    size_t index;

    // Normalize every bar against the snapshot's min/max monotonic timestamps
    // so the chart emphasizes relative lifetime within one process run.
    for (index = 0; snapshot != NULL && index < snapshot->record_count; ++index) {
        const lifetime_record_t *record = &snapshot->records[index];
        unsigned long long end_ns = lifetime_is_live(record) ? now_ns : record->free_timestamp_ns;

        if (index == 0 || record->allocation_timestamp_ns < min_ns) {
            min_ns = record->allocation_timestamp_ns;
        }
        if (index == 0 || end_ns > max_ns) {
            max_ns = end_ns;
        }
    }

    write_raw_text(fd,
                   "<section class=\"panel\">\n"
                   "<h2>Allocation timeline</h2>\n"
                   "<p>Each bar represents one tracked lifetime. Green bars were freed successfully, while warm bars are still alive at report time.</p>\n");

    if (snapshot == NULL || snapshot->record_count == 0) {
        write_raw_text(fd, "<p>No tracked lifetimes were recorded.</p>\n</section>\n");
        return;
    }

    svg_height = top_padding + (int)(snapshot->record_count * (size_t)row_height) + bottom_padding;
    write_report_line(fd,
                      "<svg viewBox=\"0 0 %d %d\" role=\"img\" aria-label=\"allocation timeline\">\n",
                      svg_width,
                      svg_height);
    write_report_line(fd,
                      "<text x=\"%d\" y=\"30\" font-size=\"12\" fill=\"#6c7a89\">0 ms</text>\n",
                      label_width);
    write_report_line(fd,
                      "<text x=\"%d\" y=\"30\" font-size=\"12\" fill=\"#6c7a89\">%.3f ms</text>\n",
                      svg_width - 90,
                      ns_to_ms(max_ns > min_ns ? max_ns - min_ns : 0));
    write_report_line(fd,
                      "<line x1=\"%d\" y1=\"36\" x2=\"%d\" y2=\"36\" stroke=\"#c9baa5\" stroke-width=\"2\" />\n",
                      label_width,
                      svg_width - right_padding);

    for (index = 0; index < snapshot->record_count; ++index) {
        const lifetime_record_t *record = &snapshot->records[index];
        unsigned long long end_ns = lifetime_is_live(record) ? now_ns : record->free_timestamp_ns;
        unsigned long long span_ns = max_ns > min_ns ? (max_ns - min_ns) : 1U;
        unsigned long long start_offset = record->allocation_timestamp_ns - min_ns;
        unsigned long long end_offset = end_ns - min_ns;
        int bar_y;
        int bar_start;
        int bar_end;
        int bar_width;

        row_index += 1U;
        bar_y = top_padding + (int)((row_index - 1U) * (size_t)row_height);
        bar_start = label_width + (int)((start_offset * (unsigned long long)(svg_width - label_width - right_padding)) / span_ns);
        bar_end = label_width + (int)((end_offset * (unsigned long long)(svg_width - label_width - right_padding)) / span_ns);
        if (bar_end <= bar_start + 8) {
            bar_end = bar_start + 8;
        }
        if (bar_end > svg_width - right_padding) {
            bar_end = svg_width - right_padding;
        }
        bar_width = bar_end - bar_start;

        write_report_line(fd,
                          "<line x1=\"0\" y1=\"%d\" x2=\"%d\" y2=\"%d\" stroke=\"rgba(22,50,79,.06)\" stroke-width=\"1\" />\n",
                          bar_y + 24,
                          svg_width,
                          bar_y + 24);
        write_report_line(fd,
                          "<text x=\"16\" y=\"%d\" font-size=\"12\" fill=\"#16324f\">#%llu</text>\n",
                          bar_y + 16,
                          record->sequence);
        write_report_line(fd,
                          "<text x=\"64\" y=\"%d\" font-size=\"12\" fill=\"#6c7a89\">%s</text>\n",
                          bar_y + 16,
                          lifetime_is_live(record) ? "live" : "freed");
        write_report_line(fd,
                          "<text x=\"112\" y=\"%d\" font-size=\"12\" fill=\"#16324f\">%zu B</text>\n",
                          bar_y + 16,
                          record->size);
        write_report_line(fd, "<text x=\"178\" y=\"%d\" font-size=\"12\" fill=\"#16324f\">", bar_y + 16);
        write_html_escaped_limited(fd, path_basename(display_module_name(record)), 22);
        write_raw_text(fd, "</text>\n");
        write_report_line(fd,
                          "<rect x=\"%d\" y=\"%d\" width=\"%d\" height=\"18\" rx=\"9\" fill=\"%s\" opacity=\"0.92\" />\n",
                          bar_start,
                          bar_y + 7,
                          bar_width,
                          lifetime_is_live(record) ? "#e76f51" : "#2a9d8f");
        write_report_line(fd,
                          "<text x=\"%d\" y=\"%d\" font-size=\"11\" fill=\"#fffaf2\">",
                          bar_start + 10,
                          bar_y + 20);
        write_html_escaped_limited(fd, display_symbol_name(record), 32);
        write_raw_text(fd, "</text>\n");
    }

    write_raw_text(fd, "</svg>\n");
    write_raw_text(fd, "<p class=\"caption\">The horizontal scale uses monotonic time inside the process, so it is ideal for relative lifetime comparisons during one run.</p>\n");
    if (snapshot->dropped_history_records > 0) {
        write_report_line(fd,
                          "<p class=\"caption\">To keep the detector bounded, %llu completed lifetime(s) were dropped after they were freed. Live allocations are always retained.</p>\n",
                          snapshot->dropped_history_records);
    }
    write_raw_text(fd, "</section>\n");
}

void write_html_module_table(int fd, const visual_snapshot_t *snapshot, unsigned long long now_ns) {
    int has_rows = 0;
    size_t index;

    write_raw_text(fd,
                   "<section class=\"panel\">\n"
                   "<h2>Module attribution</h2>\n"
                   "<p>Live leaks are grouped by the module captured from the allocation stack, which helps answer which binary or shared object is retaining memory.</p>\n"
                   "<table>\n"
                   "<thead><tr><th>Module</th><th>Leaks</th><th>Bytes</th><th>Oldest live age</th><th>Example symbol</th></tr></thead>\n"
                   "<tbody>\n");

    for (index = 0; snapshot != NULL && index < snapshot->record_count; ++index) {
        const lifetime_record_t *record = &snapshot->records[index];
        size_t leak_count;
        size_t leak_bytes;
        unsigned long long oldest_ns;

        if (!lifetime_is_live(record) || module_seen_earlier_in_snapshot(snapshot, index)) {
            continue;
        }

        summarize_live_module_in_snapshot(snapshot,
                                          display_module_name(record),
                                          &leak_count,
                                          &leak_bytes,
                                          &oldest_ns);
        has_rows = 1;
        write_raw_text(fd, "<tr><td>");
        write_html_escaped(fd, display_module_name(record));
        write_raw_text(fd, "</td>");
        write_report_line(fd, "<td class=\"num\">%zu</td>", leak_count);
        write_report_line(fd, "<td class=\"num\">%zu</td>", leak_bytes);
        write_report_line(fd,
                          "<td class=\"num\">%.3f ms</td>",
                          oldest_ns == 0 ? 0.0 : ns_to_ms(now_ns - oldest_ns));
        write_raw_text(fd, "<td>");
        write_html_escaped(fd, display_symbol_name(record));
        write_raw_text(fd, "</td></tr>\n");
    }

    if (!has_rows) {
        write_raw_text(fd,
                       "<tr><td colspan=\"5\">No live leaks remain, so module attribution is clean for this run.</td></tr>\n");
    }

    write_raw_text(fd, "</tbody>\n</table>\n</section>\n");
}

void write_html_ownership_graph(int fd, const visual_snapshot_t *snapshot) {
    const lifetime_record_t *top_leaks[LEAKCHECK_TOP_LEAKS] = {0};
    const char *modules[LEAKCHECK_TOP_LEAKS] = {0};
    size_t module_counts[LEAKCHECK_TOP_LEAKS] = {0};
    size_t module_bytes[LEAKCHECK_TOP_LEAKS] = {0};
    size_t leak_count;
    size_t module_count = 0;
    size_t index;
    int svg_height;

    leak_count = collect_top_live_allocations_in_snapshot(snapshot, top_leaks, LEAKCHECK_TOP_LEAKS);

    write_raw_text(fd,
                   "<section class=\"panel\">\n"
                   "<h2>Leak ownership graph</h2>\n"
                   "<p>The graph highlights the heaviest live leaks and connects them to their owning modules, giving you a fast visual path from symptom to origin.</p>\n");

    if (leak_count == 0) {
        write_raw_text(fd, "<p>No live leaks remain, so there is nothing to draw in the ownership graph.</p>\n</section>\n");
        return;
    }

    for (index = 0; index < leak_count; ++index) {
        const char *module_name = display_module_name(top_leaks[index]);
        size_t slot;

        for (slot = 0; slot < module_count; ++slot) {
            if (strcmp(modules[slot], module_name) == 0) {
                break;
            }
        }

        if (slot == module_count && module_count < LEAKCHECK_TOP_LEAKS) {
            modules[module_count] = module_name;
            summarize_live_module_in_snapshot(snapshot,
                                              module_name,
                                              &module_counts[module_count],
                                              &module_bytes[module_count],
                                              NULL);
            module_count += 1U;
        }
    }

    svg_height = 120 + (int)((leak_count > module_count ? leak_count : module_count) * 86U);
    write_report_line(fd,
                      "<svg viewBox=\"0 0 920 %d\" role=\"img\" aria-label=\"leak ownership graph\">\n",
                      svg_height);
    write_raw_text(fd,
                   "<text x=\"60\" y=\"36\" font-size=\"13\" fill=\"#6c7a89\">Modules</text>\n"
                   "<text x=\"490\" y=\"36\" font-size=\"13\" fill=\"#6c7a89\">Largest live allocations</text>\n");

    for (index = 0; index < module_count; ++index) {
        int y = 60 + (int)(index * 86U);

        write_report_line(fd,
                          "<rect x=\"36\" y=\"%d\" width=\"260\" height=\"56\" rx=\"20\" fill=\"#16324f\" opacity=\"0.92\" />\n",
                          y);
        write_report_line(fd, "<text x=\"56\" y=\"%d\" font-size=\"14\" fill=\"#fff6df\">", y + 22);
        write_html_escaped_limited(fd, path_basename(modules[index]), 26);
        write_raw_text(fd, "</text>\n");
        write_report_line(fd,
                          "<text x=\"56\" y=\"%d\" font-size=\"12\" fill=\"#d7e3f2\">%zu live leak(s), %zu B</text>\n",
                          y + 42,
                          module_counts[index],
                          module_bytes[index]);
    }

    for (index = 0; index < leak_count; ++index) {
        const char *module_name = display_module_name(top_leaks[index]);
        size_t slot = 0;
        int source_y;
        int target_y = 60 + (int)(index * 86U);

        while (slot < module_count && strcmp(modules[slot], module_name) != 0) {
            slot += 1U;
        }

        source_y = 88 + (int)(slot * 86U);
        write_report_line(fd,
                          "<path d=\"M296 %d C360 %d, 392 %d, 458 %d\" fill=\"none\" stroke=\"#f4a261\" stroke-width=\"3\" opacity=\"0.85\" />\n",
                          source_y,
                          source_y,
                          target_y + 28,
                          target_y + 28);
        write_report_line(fd,
                          "<rect x=\"458\" y=\"%d\" width=\"380\" height=\"56\" rx=\"20\" fill=\"#fffaf2\" stroke=\"#f4a261\" stroke-width=\"2\" />\n",
                          target_y);
        write_report_line(fd,
                          "<text x=\"480\" y=\"%d\" font-size=\"14\" fill=\"#16324f\">#%llu  %zu B  %s</text>\n",
                          target_y + 22,
                          top_leaks[index]->sequence,
                          top_leaks[index]->size,
                          top_leaks[index]->api_name == NULL ? "unknown" : top_leaks[index]->api_name);
        write_report_line(fd, "<text x=\"480\" y=\"%d\" font-size=\"12\" fill=\"#6c7a89\">", target_y + 42);
        write_html_escaped_limited(fd, display_symbol_name(top_leaks[index]), 40);
        write_raw_text(fd, "</text>\n");
    }

    write_raw_text(fd, "</svg>\n</section>\n");
}

void write_html_live_allocations(int fd,
                                 const visual_snapshot_t *snapshot,
                                 unsigned long long now_ns) {
    int has_rows = 0;
    size_t index;

    write_raw_text(fd,
                   "<section class=\"panel\">\n"
                   "<h2>Live allocation details</h2>\n"
                   "<p>This table keeps the raw facts close at hand while the visual sections above help you spot patterns.</p>\n"
                   "<table>\n"
                   "<thead><tr><th>ID</th><th>Status</th><th>Bytes</th><th>API</th><th>Module</th><th>Symbol</th><th>Age</th></tr></thead>\n"
                   "<tbody>\n");

    for (index = 0; snapshot != NULL && index < snapshot->record_count; ++index) {
        const lifetime_record_t *record = &snapshot->records[index];
        if (!lifetime_is_live(record)) {
            continue;
        }

        has_rows = 1;
        write_report_line(fd, "<tr><td>#%llu</td>", record->sequence);
        write_raw_text(fd, "<td><span class=\"pill live\">LIVE</span></td>");
        write_report_line(fd, "<td class=\"num\">%zu</td>", record->size);
        write_raw_text(fd, "<td>");
        write_html_escaped(fd, record->api_name == NULL ? "unknown" : record->api_name);
        write_raw_text(fd, "</td><td>");
        write_html_escaped(fd, display_module_name(record));
        write_raw_text(fd, "</td><td>");
        write_html_escaped(fd, display_symbol_name(record));
        write_raw_text(fd, "</td>");
        write_report_line(fd,
                          "<td class=\"num\">%.3f ms</td></tr>\n",
                          ns_to_ms(now_ns - record->allocation_timestamp_ns));
    }

    if (!has_rows) {
        write_raw_text(fd,
                       "<tr><td colspan=\"7\">No live allocations remain.</td></tr>\n");
    }

    write_raw_text(fd, "</tbody>\n</table>\n</section>\n");
}

void write_html_footer(int fd) {
    write_raw_text(fd, "</div>\n</body>\n</html>\n");
}

}  // namespace

void initialize_visual_snapshot(visual_snapshot_t *snapshot) {
    if (snapshot == NULL) {
        return;
    }

    memset(snapshot, 0, sizeof(*snapshot));
}

void release_visual_snapshot(visual_snapshot_t *snapshot) {
    if (snapshot == NULL) {
        return;
    }

    if (snapshot->records != NULL && snapshot->mapped_bytes > 0) {
        (void)munmap(snapshot->records, snapshot->mapped_bytes);
    }

    initialize_visual_snapshot(snapshot);
}

int capture_visual_snapshot(visual_snapshot_t *snapshot) {
    lifetime_record_t *record;
    size_t index = 0;
    size_t mapped_bytes = 0;

    if (snapshot == NULL) {
        errno = EINVAL;
        return -1;
    }

    initialize_visual_snapshot(snapshot);

    pthread_mutex_lock(&g_lock);
    for (record = g_history_head; record != NULL; record = record->next) {
        snapshot->record_count += 1U;
    }

    snapshot->active_allocations = g_active_allocations;
    snapshot->active_bytes = g_active_bytes;
    snapshot->total_allocations = g_total_allocations;
    snapshot->total_frees = g_total_frees;
    snapshot->total_requested_bytes = g_total_requested_bytes;
    snapshot->total_freed_bytes = g_total_freed_bytes;
    snapshot->dropped_history_records = g_dropped_history_records;

    if (snapshot->record_count > 0) {
        // Copy the tracked lifetimes into a detached mmap buffer so the HTML
        // renderer can run without blocking live allocations on g_lock.
        if (!safe_mul_size(snapshot->record_count, sizeof(lifetime_record_t), &mapped_bytes)) {
            pthread_mutex_unlock(&g_lock);
            errno = ENOMEM;
            return -1;
        }

        snapshot->records = (lifetime_record_t *)mmap(NULL,
                                                      mapped_bytes,
                                                      PROT_READ | PROT_WRITE,
                                                      MAP_PRIVATE | MAP_ANONYMOUS,
                                                      -1,
                                                      0);
        if (snapshot->records == MAP_FAILED) {
            snapshot->records = NULL;
            pthread_mutex_unlock(&g_lock);
            return -1;
        }

        snapshot->mapped_bytes = mapped_bytes;
        for (record = g_history_head; record != NULL; record = record->next) {
            snapshot->records[index] = *record;
            snapshot->records[index].next = NULL;
            snapshot->records[index].prev = NULL;
            snapshot->records[index].completed_next = NULL;
            snapshot->records[index].completed_prev = NULL;
            index += 1U;
        }
    }

    pthread_mutex_unlock(&g_lock);
    return 0;
}

void write_visual_report_snapshot(int fd, const visual_snapshot_t *snapshot) {
    unsigned long long now_ns = current_time_ns();

    // Render from the immutable snapshot so each section sees one consistent
    // view of the process even if allocations continue in parallel.
    write_html_header(fd);
    write_html_summary_cards(fd, snapshot);
    write_html_timeline(fd, snapshot, now_ns);
    write_html_module_table(fd, snapshot, now_ns);
    write_html_ownership_graph(fd, snapshot);
    write_html_live_allocations(fd, snapshot, now_ns);
    write_html_footer(fd);
}

}  // namespace leakcheck_internal
