#include "diagnostics.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

enum { QUEUE_SIZE=64, LINE_SIZE=512 };
static struct {
    SRWLOCK lock;
    HANDLE ready, thread;
    wchar_t path[1024];
    char lines[QUEUE_SIZE][LINE_SIZE];
    unsigned head, count, dropped;
    bool stopping;
} log_queue;

static DWORD WINAPI writer(void *unused) {
    (void)unused;
    for (;;) {
        WaitForSingleObject(log_queue.ready,INFINITE);
        for (;;) {
            char line[LINE_SIZE];
            AcquireSRWLockExclusive(&log_queue.lock);
            bool stop=log_queue.stopping;
            if (!log_queue.count) {
                ReleaseSRWLockExclusive(&log_queue.lock);
                if (stop) return 0;
                break;
            }
            memcpy(line,log_queue.lines[log_queue.head],sizeof line);
            log_queue.head=(log_queue.head+1)%QUEUE_SIZE;
            --log_queue.count;
            unsigned dropped=log_queue.dropped;
            log_queue.dropped=0;
            ReleaseSRWLockExclusive(&log_queue.lock);

            HANDLE file=CreateFileW(log_queue.path,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                                    NULL,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
            if (file!=INVALID_HANDLE_VALUE) {
                DWORD written;
                WriteFile(file,line,(DWORD)strlen(line),&written,NULL);
                if (dropped) {
                    snprintf(line,sizeof line,"[logger] %u entries dropped while busy\r\n",dropped);
                    WriteFile(file,line,(DWORD)strlen(line),&written,NULL);
                }
                CloseHandle(file);
            } else OutputDebugStringA(line);
        }
    }
}
bool diagnostics_start(const wchar_t *directory) {
    if (swprintf(log_queue.path,1024,L"%ls\\viewer.log",directory)<=0) return false;
    log_queue.ready=CreateEventW(NULL,FALSE,FALSE,NULL);
    if (!log_queue.ready) return false;
    log_queue.thread=CreateThread(NULL,0,writer,NULL,0,NULL);
    if (!log_queue.thread) { CloseHandle(log_queue.ready); return false; }
    return true;
}
void diagnostics_stop(void) {
    AcquireSRWLockExclusive(&log_queue.lock);
    log_queue.stopping=true;
    ReleaseSRWLockExclusive(&log_queue.lock);
    SetEvent(log_queue.ready);
    if (WaitForSingleObject(log_queue.thread,2000)!=WAIT_OBJECT_0) {
        CancelSynchronousIo(log_queue.thread);
        if (WaitForSingleObject(log_queue.thread,1000)!=WAIT_OBJECT_0) ExitProcess(2);
    }
    CloseHandle(log_queue.thread);
    CloseHandle(log_queue.ready);
}
void diagnose(diagnostic_state *state,const char *source,const char *reason,DWORD error,const char *details,...) {
    if (error==state->error && (reason==state->reason || (reason && state->reason && !strcmp(reason,state->reason)))) return;
    state->reason=reason;
    state->error=error;
    char context[240];
    va_list args;
    va_start(args,details);
    vsnprintf(context,sizeof context,details,args);
    va_end(args);
    SYSTEMTIME t; GetLocalTime(&t);
    AcquireSRWLockExclusive(&log_queue.lock);
    if (log_queue.count<QUEUE_SIZE) {
        unsigned tail=(log_queue.head+log_queue.count++)%QUEUE_SIZE;
        snprintf(log_queue.lines[tail],LINE_SIZE,"%04u-%02u-%02u %02u:%02u:%02u.%03u [%s] %s; win32=%lu %s\r\n",
                 t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,t.wMilliseconds,
                 source,reason?reason:"recovered",error,context);
    } else ++log_queue.dropped;
    ReleaseSRWLockExclusive(&log_queue.lock);
    SetEvent(log_queue.ready);
}
