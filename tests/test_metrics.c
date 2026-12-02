#include "metrics.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static const char valid[]="format=1\nsession=test-session\nsequence=1\nsampled_at=100\ntotal_bytes=8589934592\navailable_bytes=6442450944\nwsl_version=2\n";
static void snapshot_bad(const char *s) { mm_snapshot out; assert(mm_snapshot_error(s,strlen(s),&out)); }
int main(void) {
    mm_memory m={UINT64_MAX,0};
    assert(mm_memory_valid(m) && mm_percent(m)==100.0);
    m.available=m.total; assert(mm_percent(m)==0.0);
    m.total=0; assert(!mm_memory_valid(m));
    m=(mm_memory){32ULL<<30,8ULL<<30}; assert(mm_percent(m)==75.0);
    assert(!mm_high_usage((mm_memory){10000,1004},90)); /* 89.96%, displayed as 90.0% */
    assert(mm_high_usage((mm_memory){10000,1000},90));
    assert(mm_high_usage((mm_memory){10000,999},90));
    assert(!mm_high_usage((mm_memory){1001,101},90));
    assert(mm_high_usage((mm_memory){UINT64_MAX,0},100));
    assert(!mm_high_usage((mm_memory){UINT64_MAX,1},100));
    assert(!mm_high_usage((mm_memory){0,0},1));
    uint64_t n;
    assert(mm_parse_u64("18446744073709551615",&n) && n==UINT64_MAX);
    assert(!mm_parse_u64("18446744073709551616",&n));
    assert(!mm_parse_u64("-1",&n)); assert(!mm_parse_u64("1x",&n)); assert(!mm_parse_u64("",&n));
    const char *good="MemAvailable: \t6291456 kB\nUnused: 42 kB\nMemTotal: 8388608 kB\n";
    assert(mm_parse_meminfo(good,strlen(good),&m)); assert(m.total==(8ULL<<30) && mm_percent(m)==25.0);
    const char *bad[]={
        "MemTotal: 1 kB\n", "MemTotal: 0 kB\nMemAvailable: 0 kB\n",
        "MemTotal: 1 kB\nMemAvailable: 2 kB\n", "MemTotal: 2 MB\nMemAvailable: 1 kB\n",
        "MemTotal: 2 kB\nMemAvailable: 1 kB\nMemAvailable: 1 kB\n",
        "MemTotal: 18014398509481984 kB\nMemAvailable: 0 kB\n",
        "MemTotal: 2 kB\nMemAvailable: 1 kB", "MemTotal: -2 kB\nMemAvailable: 1 kB\n"
    };
    for(size_t i=0;i<sizeof bad/sizeof *bad;++i) assert(!mm_parse_meminfo(bad[i],strlen(bad[i]),&m));
    good="MemTotal: 18014398509481983 kB\nMemAvailable: 0 kB\n";
    assert(mm_parse_meminfo(good,strlen(good),&m)); assert(m.total==UINT64_MAX-1023);
    mm_snapshot s;
    assert(!mm_snapshot_error(valid,strlen(valid),&s)); assert(mm_percent(s.memory)==25.0);
    snapshot_bad("format=1\n");
    char buffer[4096]; snprintf(buffer,sizeof buffer,"%ssequence=2\n",valid); snapshot_bad(buffer);
    snprintf(buffer,sizeof buffer,"%sunknown=2\n",valid); snapshot_bad(buffer);
    memcpy(buffer,valid,sizeof valid); buffer[10]=0; assert(mm_snapshot_error(buffer,strlen(valid),&s));
    assert(mm_snapshot_error(valid,strlen(valid)-1,&s));
    assert(mm_snapshot_error(valid,MM_MAX_SNAPSHOT+1,&s));
    const char *invalid_snapshot[] = {
        "format=2\nsession=x\nsequence=1\nsampled_at=1\ntotal_bytes=1\navailable_bytes=0\nwsl_version=2\n",
        "format=1\nsession=x\nsequence=0\nsampled_at=1\ntotal_bytes=1\navailable_bytes=0\nwsl_version=2\n",
        "format=1\nsession=x\nsequence=1\nsampled_at=1\ntotal_bytes=0\navailable_bytes=0\nwsl_version=2\n",
        "format=1\nsession=x\nsequence=1\nsampled_at=1\ntotal_bytes=1\navailable_bytes=2\nwsl_version=2\n",
        "format=1\nsession=bad session\nsequence=1\nsampled_at=1\ntotal_bytes=1\navailable_bytes=0\nwsl_version=2\n"
    };
    for(size_t i=0;i<sizeof invalid_snapshot/sizeof *invalid_snapshot;++i) snapshot_bad(invalid_snapshot[i]);
    assert(!mm_snapshot_error(valid,strlen(valid),&s));
    mm_tracker t; mm_reset(&t);
    mm_observe(&t,&s,1000); assert(t.status==MM_WAITING && !t.live);
    mm_observe(&t,&s,3999); assert(t.status==MM_WAITING && t.observed_at==1000);
    ++s.sequence; mm_observe(&t,&s,7000); assert(t.status==MM_OK && t.live);
    mm_observe(&t,&s,9999); assert(t.status==MM_OK && t.observed_at==7000);
    mm_observe(&t,&s,10000); assert(t.status==MM_STALE);
    ++s.sequence; mm_observe(&t,&s,23000); assert(t.status==MM_OK);
    --s.sequence; mm_observe(&t,&s,24000); assert(t.status==MM_INVALID);
    s.sequence+=2; mm_observe(&t,&s,25000); assert(t.status==MM_OK);
    ++s.memory.available; mm_observe(&t,&s,26000); assert(t.status==MM_INVALID);
    strcpy(s.session,"restarted"); s.sequence=1;
    mm_observe(&t,&s,27000); assert(t.status==MM_WAITING && !t.live);
    mm_reset(&t); mm_observe(&t,&s,30000); assert(t.status==MM_WAITING);
    s.wsl_version=1; mm_observe(&t,&s,31000); assert(t.status==MM_UNSUPPORTED);
    puts("metrics: calculation, parser bounds and freshness tests passed");
    return 0;
}
