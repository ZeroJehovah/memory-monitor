#ifndef MEMORY_MONITOR_METRICS_H
#define MEMORY_MONITOR_METRICS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MM_MAX_SNAPSHOT 2048
#define MM_PERIOD_MS 1000
#define MM_STALE_MS (3 * MM_PERIOD_MS)
typedef struct {
    uint64_t total, available;
} mm_memory;
typedef struct {
    mm_memory memory;
    uint64_t sequence, sampled_at;
    char session[65];
    unsigned wsl_version;
} mm_snapshot;
typedef enum {
    MM_WAITING, MM_OK, MM_STALE, MM_INVALID, MM_READ_ERROR, MM_UNSUPPORTED
} mm_status;
typedef struct {
    mm_snapshot sample;
    uint64_t observed_at;
    bool baseline, live;
    mm_status status;
} mm_tracker;
bool mm_memory_valid(mm_memory m);
double mm_percent(mm_memory m);
bool mm_high_usage(mm_memory m, unsigned threshold);
bool mm_parse_u64(const char *s, uint64_t *out);
bool mm_parse_meminfo(const char *text, size_t length, mm_memory *out);
const char *mm_snapshot_error(const char *text, size_t length, mm_snapshot *out);
void mm_observe(mm_tracker *t, const mm_snapshot *sample, uint64_t now);
void mm_expire(mm_tracker *t, uint64_t now);
void mm_reset(mm_tracker *t);
#endif
