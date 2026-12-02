#include "metrics.h"
#include <string.h>

bool mm_memory_valid(mm_memory m) { return m.total > 0 && m.available <= m.total; }
double mm_percent(mm_memory m) {
    return mm_memory_valid(m) ? 100.0 * (double)(m.total - m.available) / (double)m.total : 0.0;
}
bool mm_high_usage(mm_memory m, unsigned threshold) {
    if (!mm_memory_valid(m) || threshold < 1 || threshold > 100) return false;
    /* available <= floor(total * (100 - threshold) / 100), without uint64 overflow. */
    unsigned remaining = 100 - threshold;
    return m.available <= (m.total / 100) * remaining + (m.total % 100) * remaining / 100;
}
bool mm_parse_u64(const char *s, uint64_t *out) {
    uint64_t n = 0;
    if (!s || !*s) return false;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9') return false;
        unsigned digit = (unsigned)(*s - '0');
        if (n > (UINT64_MAX - digit) / 10) return false;
        n = n * 10 + digit;
    }
    *out = n;
    return true;
}
static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') ++s;
    size_t n = strlen(s);
    while (n && (s[n-1] == ' ' || s[n-1] == '\t' || s[n-1] == '\r')) s[--n] = 0;
    return s;
}
/* Bounded line reader; embedded NUL and incomplete last lines are rejected. */
static bool next_line(const char *text, size_t length, size_t *pos, char *line, size_t capacity) {
    size_t begin = *pos;
    while (*pos < length && text[*pos] != '\n' && text[*pos]) ++*pos;
    size_t n = *pos - begin;
    if (*pos == length || text[*pos] == 0 || n >= capacity) return false;
    memcpy(line, text + begin, n);
    line[n] = 0;
    ++*pos;
    return true;
}
bool mm_parse_meminfo(const char *text, size_t length, mm_memory *out) {
    size_t pos = 0;
    unsigned seen = 0;
    mm_memory value = {0};
    if (!text || !length || length > 65536) return false;
    while (pos < length) {
        char line[256];
        if (!next_line(text, length, &pos, line, sizeof line)) return false;
        char *key = trim(line), *colon = strchr(key, ':');
        if (!colon) continue;
        *colon = 0;
        unsigned bit = !strcmp(key,"MemTotal") ? 1u : !strcmp(key,"MemAvailable") ? 2u : 0u;
        if (!bit) continue;
        if (seen & bit) return false;
        char *number = trim(colon + 1), *end = number;
        while (*end >= '0' && *end <= '9') ++end;
        if (*end != ' ' && *end != '\t') return false;
        *end++ = 0;
        uint64_t k;
        if (strcmp(trim(end), "kB") || !mm_parse_u64(number, &k) || k > UINT64_MAX/1024) return false;
        if (bit == 1) value.total = k * 1024;
        else value.available = k * 1024;
        seen |= bit;
    }
    if (seen != 3 || !mm_memory_valid(value)) return false;
    *out = value;
    return true;
}
const char *mm_snapshot_error(const char *text, size_t length, mm_snapshot *out) {
    mm_snapshot sample = {0};
    size_t pos = 0;
    unsigned seen = 0;
    if (!text || !length || length > MM_MAX_SNAPSHOT) return "invalid snapshot length";
    if (length==sizeof("error=meminfo\n")-1 && !memcmp(text,"error=meminfo\n",length))
        return "collector could not sample /proc/meminfo (see collector.log)";
    while (pos < length) {
        char line[256];
        if (!next_line(text,length,&pos,line,sizeof line)) return "truncated, overlong or binary snapshot line";
        char *key = trim(line), *equals = strchr(key,'=');
        if (!equals) return "missing field delimiter";
        *equals = 0;
        char *value = trim(equals + 1);
        key = trim(key);
        unsigned bit;
        uint64_t n = 0;
        if (!strcmp(key,"format")) bit = 1;
        else if (!strcmp(key,"session")) bit = 2;
        else if (!strcmp(key,"sequence")) bit = 4;
        else if (!strcmp(key,"sampled_at")) bit = 8;
        else if (!strcmp(key,"total_bytes")) bit = 16;
        else if (!strcmp(key,"available_bytes")) bit = 32;
        else if (!strcmp(key,"wsl_version")) bit = 64;
        else return "unknown snapshot field";
        if (seen & bit) return "duplicate snapshot field";
        seen |= bit;
        if (bit == 2) {
            size_t len = strlen(value);
            if (!len || len >= sizeof sample.session) return "invalid session length";
            for (size_t i=0;i<len;++i)
                if (!((value[i]>='a'&&value[i]<='z') || (value[i]>='A'&&value[i]<='Z') ||
                      (value[i]>='0'&&value[i]<='9') || value[i]=='-')) return "invalid session character";
            memcpy(sample.session,value,len+1);
        } else {
            if (!mm_parse_u64(value,&n)) return "invalid unsigned integer";
            if (bit == 1 && n != 1) return "unsupported snapshot format";
            if (bit == 4) sample.sequence = n;
            if (bit == 8) sample.sampled_at = n;
            if (bit == 16) sample.memory.total = n;
            if (bit == 32) sample.memory.available = n;
            if (bit == 64) {
                if (n != 1 && n != 2) return "unsupported version field";
                sample.wsl_version = (unsigned)n;
            }
        }
    }
    if (seen != 127) return "missing required snapshot fields";
    if (!sample.sequence || !sample.sampled_at) return "zero sequence or timestamp";
    if (!mm_memory_valid(sample.memory)) return "invalid memory counters";
    *out = sample;
    return NULL;
}
void mm_reset(mm_tracker *t) { memset(t,0,sizeof *t); t->status = MM_WAITING; }
void mm_expire(mm_tracker *t, uint64_t now) {
    if (t->baseline && now - t->observed_at >= MM_STALE_MS) t->status = MM_STALE;
}
void mm_observe(mm_tracker *t, const mm_snapshot *sample, uint64_t now) {
    if (sample->wsl_version != 2) { t->status = MM_UNSUPPORTED; return; }
    if (!t->baseline || strcmp(sample->session,t->sample.session)) {
        t->sample = *sample;
        t->observed_at = now;
        t->baseline = true;
        t->live = false;
        t->status = MM_WAITING;
    } else if (sample->sequence > t->sample.sequence) {
        t->sample = *sample;
        t->observed_at = now;
        t->live = true;
        t->status = MM_OK;
    } else if (sample->sequence < t->sample.sequence) {
        t->status = MM_INVALID;
    } else {
        if (sample->memory.total != t->sample.memory.total || sample->memory.available != t->sample.memory.available ||
            sample->sampled_at != t->sample.sampled_at) { t->status=MM_INVALID; return; }
        mm_expire(t,now);
    }
}
