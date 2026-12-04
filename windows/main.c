#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <objbase.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "metrics.h"
#include "diagnostics.h"
#include "resource.h"
#include "version.h"
#include "taskbar-host.h"

#define PATH_CAP 1024
#define ARRAY_COUNT(a) (sizeof(a)/sizeof((a)[0]))
enum discovery { DISC_UNKNOWN, DISC_RUNNING, DISC_STOPPED, DISC_ABSENT, DISC_WSL1, DISC_NO_SELECTION };
enum { FIELD_COUNT=3, VALUE_CAP=24 };
typedef struct {
    wchar_t values[FIELD_COUNT][VALUE_CAP]; /* Used, total, percent; each has one decimal. */
    bool valid;  /* Retain last numeric widths when drawing placeholders. */
    bool high;
} panel_row;
typedef struct {
    int row_height, icon_size, digit_width, point_width, field_width[FIELD_COUNT], suffix_width[FIELD_COUNT];
    int padding, edge_gap, icon_gap, percent_gap, text_x, first_y, row_step, client_width, client_height;
} panel_layout;
static const wchar_t suffixes[]=L"/G%";
typedef struct { HDC dc; HBITMAP bitmap; HGDIOBJ original; uint32_t *pixels; int width,height; } surface;
typedef struct {
    CRITICAL_SECTION lock;
    HWND window;
    bool prefer_taskbar;
    HANDLE stop, threads[3], mutex;
    mm_memory windows;
    bool windows_ok;
    uint64_t windows_at, file_started;
    mm_tracker tracker;
    surface frame;
    struct {
        surface atlas; /* Normal and high-usage glyphs on the current background. */
        RECT suffix[FIELD_COUNT];
        int left[10], right_dash, digit_top, digit_height, color_step;
    } ink;
    bool lease_failed;
    LONG generation;
    bool duplicate;
    bool dark_theme, dragging, drag_refresh_pending;
    int ui_scale, wheel_delta;
    POINT drag_start;
    RECT drag_window_start;
    wchar_t data_dir[PATH_CAP], snapshot[PATH_CAP], lease[PATH_CAP], lease_tmp[PATH_CAP];
    wchar_t config[PATH_CAP], distro[256];
    char lease_token[65];
    unsigned threshold[2];
    HBRUSH background_brush;
    COLORREF text_color;
    HFONT font;
    int font_pixels;
    UINT dpi;
    panel_row rows[2];
    bool has_title;
} app_state;
static app_state app;

static bool join_path(wchar_t *out, const wchar_t *dir, const wchar_t *name) {
    return swprintf(out,PATH_CAP,L"%ls\\%ls",dir,name) > 0;
}
static DWORD WINAPI windows_worker(void *unused) {
    (void)unused;
    diagnostic_state diagnostic={0};
    do {
        LONG generation=InterlockedCompareExchange(&app.generation,0,0);
        MEMORYSTATUSEX m={0}; m.dwLength=sizeof m;
        BOOL ok=GlobalMemoryStatusEx(&m);
        DWORD error=ok?ERROR_SUCCESS:GetLastError();
        mm_memory sample={m.ullTotalPhys,m.ullAvailPhys};
        bool valid=ok && mm_memory_valid(sample);
        diagnose(&diagnostic,"Windows",!ok?"GlobalMemoryStatusEx failed":!valid?"invalid physical memory counters":NULL,
                 error,"total=%llu available=%llu",sample.total,sample.available);
        EnterCriticalSection(&app.lock);
        if (generation==InterlockedCompareExchange(&app.generation,0,0)) {
            app.windows_ok=valid;
            if (valid) { app.windows=sample; app.windows_at=GetTickCount64(); }
        }
        LeaveCriticalSection(&app.lock);
    } while (WaitForSingleObject(app.stop,MM_PERIOD_MS)==WAIT_TIMEOUT);
    return 0;
}
static DWORD write_lease(uint64_t sequence) {
    char text[128];
    int length=snprintf(text,sizeof text,"%s %llu\n",app.lease_token,sequence);
    HANDLE file=CreateFileW(app.lease_tmp,GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                            NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    if (file==INVALID_HANDLE_VALUE) return GetLastError();
    DWORD written=0;
    DWORD error=WriteFile(file,text,(DWORD)length,&written,NULL)?ERROR_SUCCESS:GetLastError();
    CloseHandle(file);
    if (!error && written!=(DWORD)length) error=ERROR_WRITE_FAULT;
    if (!error && !MoveFileExW(app.lease_tmp,app.lease,MOVEFILE_REPLACE_EXISTING)) error=GetLastError();
    if (error) DeleteFileW(app.lease_tmp);
    return error;
}
static void read_snapshot(mm_tracker *tracker,diagnostic_state *diagnostic) {
    const char *reason=NULL;
    DWORD error=0,bytes=0;
    LARGE_INTEGER size={0};
    mm_snapshot sample={0};
    HANDLE file=CreateFileW(app.snapshot,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                            NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if (file==INVALID_HANDLE_VALUE) {
        error=GetLastError();
        reason="cannot open wsl.snapshot";
        tracker->status=MM_READ_ERROR;
    } else {
        char text[MM_MAX_SNAPSHOT+1];
        if (!GetFileSizeEx(file,&size)) {
            error=GetLastError(); reason="GetFileSizeEx failed"; tracker->status=MM_READ_ERROR;
        } else if (size.QuadPart<=0 || size.QuadPart>MM_MAX_SNAPSHOT) {
            reason="snapshot size out of range"; tracker->status=MM_INVALID;
        } else if (!ReadFile(file,text,sizeof text,&bytes,NULL)) {
            error=GetLastError(); reason="ReadFile failed"; tracker->status=MM_READ_ERROR;
        } else if ((reason=mm_snapshot_error(text,bytes,&sample))!=NULL) {
            tracker->status=MM_INVALID;
        } else {
            mm_observe(tracker,&sample,GetTickCount64());
            switch (tracker->status) {
            case MM_INVALID: reason="sequence regressed or content changed without advancing"; break;
            case MM_UNSUPPORTED: reason="WSL version unsupported"; break;
            case MM_WAITING: reason="waiting for next sequence"; break;
            case MM_STALE: reason="stale sequence"; break;
            case MM_READ_ERROR: reason="waiting for next sequence after read failure"; break;
            default: break;
            }
        }
        CloseHandle(file);
    }
    diagnose(diagnostic,"WSL snapshot",reason,error,
             "file=wsl.snapshot size=%lld bytes_read=%lu sequence=%llu last_sequence=%llu age_ms=%llu",
             size.QuadPart,bytes,sample.sequence,tracker->sample.sequence,
             tracker->baseline?GetTickCount64()-tracker->observed_at:0);
}
static DWORD WINAPI file_worker(void *unused) {
    (void)unused;
    mm_tracker tracker; mm_reset(&tracker);
    LONG generation=InterlockedCompareExchange(&app.generation,0,0);
    diagnostic_state lease_diag={0},snapshot_diag={0};
    uint64_t lease_number=0, next_lease=0;
    do {
        LONG current = InterlockedCompareExchange(&app.generation,0,0);
        if (current != generation) { mm_reset(&tracker); generation=current; }
        uint64_t now=GetTickCount64();
        EnterCriticalSection(&app.lock); app.file_started=now; LeaveCriticalSection(&app.lock);
        if (now >= next_lease) {
            DWORD error=write_lease(++lease_number);
            diagnose(&lease_diag,"WSL lease",error?"failed to publish viewer.lease":NULL,error,
                     "sequence=%llu",lease_number);
            EnterCriticalSection(&app.lock); app.lease_failed=error!=0; LeaveCriticalSection(&app.lock);
            next_lease=now+5000;
        }
        read_snapshot(&tracker,&snapshot_diag);
        EnterCriticalSection(&app.lock);
        if (generation == InterlockedCompareExchange(&app.generation,0,0)) app.tracker=tracker;
        app.file_started=0;
        LeaveCriticalSection(&app.lock);
    } while (WaitForSingleObject(app.stop,MM_PERIOD_MS) == WAIT_TIMEOUT);
    DeleteFileW(app.lease);
    DeleteFileW(app.lease_tmp);
    return 0;
}

/* Run only WSL enumeration. No command ever enters or starts a distribution. */
static int list_wsl(bool running, wchar_t *out, size_t capacity, DWORD *error, DWORD *exit_code) {
    wchar_t exe[MAX_PATH], command[MAX_PATH+100];
    UINT length=GetSystemDirectoryW(exe,MAX_PATH);
    if (!length || length+9 >= MAX_PATH) { *error=length?ERROR_INSUFFICIENT_BUFFER:GetLastError(); return -1; }
    wcscat(exe,L"\\wsl.exe");
    if (GetFileAttributesW(exe)==INVALID_FILE_ATTRIBUTES) {
        *error=GetLastError();
        return *error==ERROR_FILE_NOT_FOUND || *error==ERROR_PATH_NOT_FOUND?-2:-1;
    }
    swprintf(command,ARRAY_COUNT(command),L"\"%ls\" --list %ls --quiet",exe,running?L"--running":L"");
    SECURITY_ATTRIBUTES sa={sizeof sa,NULL,TRUE};
    HANDLE read_pipe=NULL,write_pipe=NULL,job=NULL,input=NULL;
    PROCESS_INFORMATION process={0};
    int result=-1;
    if (!CreatePipe(&read_pipe,&write_pipe,&sa,0)) goto done;
    if (!SetHandleInformation(read_pipe,HANDLE_FLAG_INHERIT,0)) goto done;
    input=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,0,NULL);
    if (input==INVALID_HANDLE_VALUE) { input=NULL; goto done; }
    job=CreateJobObjectW(NULL,NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits={0};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limits,sizeof limits)) goto done;
    STARTUPINFOW startup={0}; startup.cb=sizeof startup;
    startup.dwFlags=STARTF_USESTDHANDLES|STARTF_USESHOWWINDOW;
    startup.wShowWindow=SW_HIDE; startup.hStdOutput=write_pipe; startup.hStdError=write_pipe; startup.hStdInput=input;
    if (!CreateProcessW(exe,command,NULL,NULL,TRUE,CREATE_NO_WINDOW|CREATE_SUSPENDED,NULL,NULL,&startup,&process)) goto done;
    if (!AssignProcessToJobObject(job,process.hProcess)) {
        *error=GetLastError(); TerminateProcess(process.hProcess,1); goto done;
    }
    if (ResumeThread(process.hThread)==(DWORD)-1) goto done;
    CloseHandle(write_pipe); write_pipe=NULL;
    unsigned char bytes[16384]; DWORD used=0;
    uint64_t deadline=GetTickCount64()+2000;
    for (;;) {
        DWORD available=0,received=0;
        if (!PeekNamedPipe(read_pipe,NULL,0,NULL,&available,NULL)) {
            if (GetLastError()!=ERROR_BROKEN_PIPE) goto done;
            available=0;
        }
        if (available) {
            if (available > sizeof bytes-used) { *error=ERROR_BUFFER_OVERFLOW; goto done; }
            if (!ReadFile(read_pipe,bytes+used,available,&received,NULL)) goto done;
            used+=received;
        }
        if (WaitForSingleObject(process.hProcess,0)==WAIT_OBJECT_0) {
            if (available) continue;
            break;
        }
        if (GetTickCount64()>=deadline) { *error=ERROR_TIMEOUT; goto done; }
        if (WaitForSingleObject(app.stop,20)==WAIT_OBJECT_0) { *error=ERROR_CANCELLED; goto done; }
    }
    if (!GetExitCodeProcess(process.hProcess,exit_code)) goto done;
    if (*exit_code) { *error=ERROR_PROCESS_ABORTED; goto done; }
    if (!used) { out[0]=0; result=0; goto done; }
    if ((used>=2 && bytes[0]==0xff && bytes[1]==0xfe) ||
        (used>=2 && used%2==0 && bytes[used-1]==0 && (bytes[used-2]=='\n'||bytes[used-2]=='\r'))) {
        size_t offset=(bytes[0]==0xff&&bytes[1]==0xfe)?2:0;
        size_t count=(used-offset)/2;
        if ((used-offset)%2 || count>=capacity) { *error=ERROR_INVALID_DATA; goto done; }
        for (size_t i=0;i<count;++i) out[i]=(wchar_t)(bytes[offset+i*2] | (bytes[offset+i*2+1]<<8));
        out[count]=0;
    } else {
        int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char*)bytes,(int)used,out,(int)capacity-1);
        if (!count) goto done;
        out[count]=0;
    }
    result=0;
done:
    if (result<0 && !*error) *error=GetLastError();
    if (job) CloseHandle(job);
    if (process.hProcess) { WaitForSingleObject(process.hProcess,1000); CloseHandle(process.hProcess); }
    if (process.hThread) CloseHandle(process.hThread);
    if (read_pipe) CloseHandle(read_pipe);
    if (write_pipe) CloseHandle(write_pipe);
    if (input) CloseHandle(input);
    return result;
}
static bool contains_name(const wchar_t *list, const wchar_t *name) {
    size_t wanted=wcslen(name);
    while (*list) {
        const wchar_t *end=wcschr(list,L'\n');
        if (!end) end=list+wcslen(list);
        const wchar_t *trim=end;
        while (trim>list && (trim[-1]==L'\r'||trim[-1]==L' '||trim[-1]==L'\t')) --trim;
        if ((size_t)(trim-list)==wanted && !_wcsnicmp(list,name,wanted)) return true;
        list=*end?end+1:end;
    }
    return false;
}
static unsigned distro_version(const wchar_t *name) {
    typedef HRESULT (WINAPI *get_config_fn)(PCWSTR,ULONG*,ULONG*,ULONG*,PSTR**,ULONG*);
    HMODULE dll=LoadLibraryExW(L"wslapi.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return 0;
    get_config_fn get_config=(get_config_fn)(void*)GetProcAddress(dll,"WslGetDistributionConfiguration");
    ULONG version=0,uid=0,flags=0,count=0; PSTR *environment=NULL;
    if (get_config) {
        HRESULT hr=get_config(name,&version,&uid,&flags,&environment,&count);
        if (FAILED(hr)) version=0;
        if (environment) { for (ULONG i=0;i<count;++i) CoTaskMemFree(environment[i]); CoTaskMemFree(environment); }
    }
    FreeLibrary(dll);
    return version;
}
static DWORD WINAPI discovery_worker(void *unused) {
    (void)unused;
    diagnostic_state diagnostic={0};
    do {
        EnterCriticalSection(&app.lock); bool healthy=app.tracker.status==MM_OK; LeaveCriticalSection(&app.lock);
        if (!healthy) {
            wchar_t names[8192];
            enum discovery state=DISC_UNKNOWN;
            DWORD error=0,exit_code=0;
            bool running_list=false;
            int listed=list_wsl(false,names,ARRAY_COUNT(names),&error,&exit_code);
            if (listed==-2 || (listed==0 && !*names)) state=DISC_ABSENT;
            else if (listed==0) {
                if (!*app.distro) state=DISC_NO_SELECTION;
                else if (!contains_name(names,app.distro)) state=DISC_ABSENT;
                else if (distro_version(app.distro)==1) state=DISC_WSL1;
                else {
                    running_list=true;
                    if (list_wsl(true,names,ARRAY_COUNT(names),&error,&exit_code)==0)
                        state=contains_name(names,app.distro)?DISC_RUNNING:DISC_STOPPED;
                }
            }
            const char *const states[]={"could not determine WSL state",NULL,"distribution stopped",
                                         "WSL or distribution not registered","WSL 1 unsupported","no distribution selected"};
            diagnose(&diagnostic,"WSL discovery",states[state],error,"wsl.exe --list%s --quiet exit_code=%lu",
                     running_list?" --running":"",exit_code);
        }
    } while (WaitForSingleObject(app.stop,30000)==WAIT_TIMEOUT);
    return 0;
}

static int normalize_ui_scale(int value) {
    if (value==80 || value==100 || value==120) return value;
    return 100;
}
static int scale(int value) {
    return MulDiv(MulDiv(value,(int)app.dpi,96),app.ui_scale,100);
}
static int dpi_scale(int value) {
    return MulDiv(value,(int)app.dpi,96);
}
static bool set_font_pixels(int pixels) {
    HFONT fresh=CreateFontW(-dpi_scale(pixels),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    if (!fresh) return false;
    if (app.font) DeleteObject(app.font);
    app.font=fresh;
    app.font_pixels=pixels;
    return true;
}
static void update_font(void) {
    int pixels=app.ui_scale==80?13:app.ui_scale==120?18:15;
    set_font_pixels(pixels);
}
static void resize_window_to_layout(HWND window);
static bool update_theme_colors(void) {
    COLORREF color=app.dark_theme?RGB(32,33,36):RGB(255,255,255);
    HBRUSH fresh=CreateSolidBrush(color);
    if (!fresh) return false;
    if (app.background_brush) DeleteObject(app.background_brush);
    app.background_brush=fresh;
    app.text_color=app.dark_theme?RGB(241,243,244):RGB(32,33,36);
    return true;
}
static void set_metrics(panel_row *row,mm_memory m,unsigned threshold) {
    row->valid=true;
    row->high=mm_high_usage(m,threshold);
    swprintf(row->values[0],VALUE_CAP,L"%.1f",(double)(m.total-m.available)/1073741824.0);
    swprintf(row->values[1],VALUE_CAP,L"%.1f",(double)m.total/1073741824.0);
    swprintf(row->values[2],VALUE_CAP,L"%.1f",mm_percent(m));
}
static void describe_row(const panel_row *row,wchar_t *text,size_t count) {
    if (!row->valid) swprintf(text,count,L"- / - -");
    else swprintf(text,count,L"%4ls / %4ls G  %4ls%%",row->values[0],row->values[1],row->values[2]);
}
static int text_width(HDC dc,const wchar_t *text) {
    SIZE size={0};
    return GetTextExtentPoint32W(dc,text,(int)wcslen(text),&size)?size.cx:0;
}
static int icon_slot_size(const panel_layout *layout) {
    return layout->icon_size;
}
static int proportional_icon_size(int text_height) {
    int icon=(text_height*11+4)/9;
    return icon>text_height?icon:text_height;
}
static int icon_stroke(int logical_size) {
    int stroke=(logical_size+4)/9;
    return stroke<1?1:stroke;
}
static int windows_coord(int origin,int size,int stroke,int coordinate_tenths) {
    int inset=stroke/2;
    int span=size>stroke?size-stroke:size;
    return origin+inset+MulDiv(span,coordinate_tenths-40,160);
}
static void draw_windows_mark_raster(HDC dc,int x,int y,int logical_size,int raster_scale,COLORREF color) {
    int size=logical_size*raster_scale;
    int stroke=icon_stroke(logical_size)*raster_scale;
    LOGBRUSH brush={BS_SOLID,color,0};
    HPEN pen=ExtCreatePen(PS_GEOMETRIC|PS_SOLID|PS_ENDCAP_ROUND|PS_JOIN_ROUND,
                          (DWORD)stroke,&brush,0,NULL);
    if (!pen) return;
    HGDIOBJ old=SelectObject(dc,pen);
    POINT frame[]={
        {windows_coord(x,size,stroke,178),windows_coord(y,size,stroke,200)},
        {windows_coord(x,size,stroke,58),windows_coord(y,size,stroke,185)},
        {windows_coord(x,size,stroke,40),windows_coord(y,size,stroke,166)},
        {windows_coord(x,size,stroke,40),windows_coord(y,size,stroke,74)},
        {windows_coord(x,size,stroke,58),windows_coord(y,size,stroke,55)},
        {windows_coord(x,size,stroke,178),windows_coord(y,size,stroke,40)},
        {windows_coord(x,size,stroke,200),windows_coord(y,size,stroke,59)},
        {windows_coord(x,size,stroke,200),windows_coord(y,size,stroke,180)},
        {windows_coord(x,size,stroke,178),windows_coord(y,size,stroke,200)}
    };
    POINT divider_x[]={
        {windows_coord(x,size,stroke,120),windows_coord(y,size,stroke,50)},
        {windows_coord(x,size,stroke,120),windows_coord(y,size,stroke,190)}
    };
    POINT divider_y[]={
        {windows_coord(x,size,stroke,40),windows_coord(y,size,stroke,120)},
        {windows_coord(x,size,stroke,200),windows_coord(y,size,stroke,120)}
    };
    Polyline(dc,frame,(int)ARRAY_COUNT(frame));
    Polyline(dc,divider_x,(int)ARRAY_COUNT(divider_x));
    Polyline(dc,divider_y,(int)ARRAY_COUNT(divider_y));
    SelectObject(dc,old);
    DeleteObject(pen);
}
static int terminal_coord_x(int origin,int size,int coordinate) {
    return origin+MulDiv(size>1?size-1:size,coordinate-5,14);
}
static int terminal_coord_y(int origin,int size,int coordinate) {
    return origin+MulDiv(size>1?size-1:size,coordinate-7,12);
}
static void draw_terminal_mark_raster(HDC dc,int x,int y,int logical_size,int raster_scale,COLORREF color) {
    int size=logical_size*raster_scale;
    int stroke=icon_stroke(logical_size)*raster_scale;
    LOGBRUSH brush={BS_SOLID,color,0};
    HPEN pen=ExtCreatePen(PS_GEOMETRIC|PS_SOLID|PS_ENDCAP_ROUND|PS_JOIN_ROUND,
                          (DWORD)stroke,&brush,0,NULL);
    if (!pen) return;
    HGDIOBJ old=SelectObject(dc,pen);
    POINT prompt[]={
        {terminal_coord_x(x,size,5),terminal_coord_y(y,size,7)},
        {terminal_coord_x(x,size,10),terminal_coord_y(y,size,12)},
        {terminal_coord_x(x,size,5),terminal_coord_y(y,size,17)}
    };
    POINT cursor[]={
        {terminal_coord_x(x,size,12),terminal_coord_y(y,size,19)},
        {terminal_coord_x(x,size,19),terminal_coord_y(y,size,19)}
    };
    Polyline(dc,prompt,(int)ARRAY_COUNT(prompt));
    Polyline(dc,cursor,(int)ARRAY_COUNT(cursor));
    SelectObject(dc,old);
    DeleteObject(pen);
}
/* GDI's Polyline is deliberately non-antialiased. Render each floating-window
   mark at 4x into an opaque background and let HALFTONE produce the same
   intermediate edge shades that its 9px XAML counterpart gets. */
static void draw_icon_mark_aa(HDC target,int x,int y,int size,COLORREF color,bool terminal) {
    const int raster_scale=4;
    if (size<=0) return;
    BITMAPINFO info={0};
    info.bmiHeader.biSize=sizeof(info.bmiHeader);
    info.bmiHeader.biWidth=size*raster_scale;
    info.bmiHeader.biHeight=-(size*raster_scale);
    info.bmiHeader.biPlanes=1;
    info.bmiHeader.biBitCount=32;
    HDC source=CreateCompatibleDC(target);
    HBITMAP bitmap=source?CreateDIBSection(target,&info,DIB_RGB_COLORS,NULL,NULL,0):NULL;
    if (!source || !bitmap) {
        if (bitmap) DeleteObject(bitmap);
        if (source) DeleteDC(source);
        if (terminal) draw_terminal_mark_raster(target,x,y,size,1,color);
        else draw_windows_mark_raster(target,x,y,size,1,color);
        return;
    }
    HGDIOBJ old=SelectObject(source,bitmap);
    RECT bounds={0,0,size*raster_scale,size*raster_scale};
    FillRect(source,&bounds,app.background_brush);
    if (terminal) draw_terminal_mark_raster(source,0,0,size,raster_scale,color);
    else draw_windows_mark_raster(source,0,0,size,raster_scale,color);
    GdiFlush();
    int old_mode=SetStretchBltMode(target,HALFTONE);
    SetBrushOrgEx(target,0,0,NULL);
    StretchBlt(target,x,y,size,size,source,0,0,size*raster_scale,size*raster_scale,SRCCOPY);
    SetStretchBltMode(target,old_mode);
    SelectObject(source,old);
    DeleteObject(bitmap);
    DeleteDC(source);
}
static void release_surface(surface *s) {
    if (s->original) SelectObject(s->dc,s->original);
    if (s->bitmap) DeleteObject(s->bitmap);
    if (s->dc) DeleteDC(s->dc);
    *s=(surface){0};
}
static bool size_surface(surface *s,HDC target,int width,int height) {
    if (s->width==width && s->height==height && s->dc) return true;
    if (width<=0 || height<=0) return false;
    BITMAPINFO info={0};
    info.bmiHeader.biSize=sizeof(info.bmiHeader);
    info.bmiHeader.biWidth=width;
    info.bmiHeader.biHeight=-height;
    info.bmiHeader.biPlanes=1;
    info.bmiHeader.biBitCount=32;
    surface next={0};
    next.dc=CreateCompatibleDC(target);
    if (next.dc) next.bitmap=CreateDIBSection(target,&info,DIB_RGB_COLORS,(void**)&next.pixels,NULL,0);
    if (next.bitmap) next.original=SelectObject(next.dc,next.bitmap);
    if (!next.original) { release_surface(&next); return false; }
    next.width=width; next.height=height;
    release_surface(s);
    *s=next;
    return true;
}
/* Measure visible glyph edges once for each font/theme, including ClearType pixels. */
static void measure_ink(void) {
    const wchar_t glyphs[]=L"0123456789/G%-";
    HDC dc=GetDC(app.window);
    int cell=scale(32),height=scale(40),pad=scale(4),width=cell*(ARRAY_COUNT(glyphs)-1);
    surface *atlas=&app.ink.atlas;
    if (dc && size_surface(atlas,dc,width,height*2)) {
        HGDIOBJ font=SelectObject(atlas->dc,app.font);
        RECT bounds={0,0,width,height*2};
        FillRect(atlas->dc,&bounds,app.background_brush);
        SetBkMode(atlas->dc,TRANSPARENT);
        for (int high=0;high<=1;++high) {
            SetTextColor(atlas->dc,high?RGB(219,64,64):app.text_color);
            for (int i=0;glyphs[i];++i)
                TextOutW(atlas->dc,i*cell+pad,high*height,&glyphs[i],1);
        }
        GdiFlush();
        uint32_t bg=atlas->pixels[0]&0xffffff;
        int digit_top=height,digit_bottom=0;
        for (int i=0;glyphs[i];++i) {
            RECT ink={(i+1)*cell,height,i*cell,0};
            for (int y=0;y<height;++y) for (int x=i*cell;x<(i+1)*cell;++x) {
                if ((atlas->pixels[y*width+x]&0xffffff)==bg) continue;
                if (x<ink.left) ink.left=x;
                if (x>=ink.right) ink.right=x+1;
                if (y<ink.top) ink.top=y;
                if (y>=ink.bottom) ink.bottom=y+1;
            }
            if (i<10) {
                app.ink.left[i]=ink.left-i*cell-pad;
                if (ink.top<digit_top) digit_top=ink.top;
                if (ink.bottom>digit_bottom) digit_bottom=ink.bottom;
            } else if (glyphs[i]==L'-') {
                app.ink.right_dash=ink.right-i*cell-pad;
            } else {
                app.ink.suffix[i-10]=ink;
            }
        }
        app.ink.digit_top=digit_top;
        app.ink.digit_height=digit_bottom-digit_top;
        app.ink.color_step=height;
        SelectObject(atlas->dc,font);
    } else {
        release_surface(atlas);
        app.ink.digit_top=scale(3);
        app.ink.digit_height=scale(11);
        app.ink.right_dash=scale(5);
    }
    if (dc) ReleaseDC(app.window,dc);
}
/* Both displays align each numeric column to the wider of the two rows.
   A missing sample retains the last value's width until fresh data arrives. */
static int numeric_field_chars(int field) {
    int width=4; /* Two integer digits, a decimal point and a fractional digit. */
    for (int row=0;row<2;++row) {
        int length=(int)wcslen(app.rows[row].values[field]);
        if (length>width) width=length;
    }
    return width;
}
static panel_layout measure_layout(HDC dc) {
    panel_layout layout={0};
    layout.row_height=app.ink.digit_height;
    layout.icon_size=proportional_icon_size(layout.row_height);
    int digit_widths[10];
    if (GetCharWidth32W(dc,L'0',L'9',digit_widths)) {
        for (int i=0;i<10;++i)
            if (digit_widths[i]>layout.digit_width) layout.digit_width=digit_widths[i];
    }
    if (!layout.digit_width) layout.digit_width=text_width(dc,L"0");
    layout.point_width=text_width(dc,L".");
    layout.padding=layout.digit_width;
    layout.edge_gap=layout.padding;
    layout.icon_gap=layout.digit_width;
    layout.percent_gap=text_width(dc,L" ");
    layout.first_y=layout.padding;
    layout.row_step=icon_slot_size(&layout)+dpi_scale(8);
    layout.client_height=2*layout.first_y+layout.row_step+icon_slot_size(&layout);
    layout.text_x=layout.edge_gap+icon_slot_size(&layout)+layout.icon_gap;
    int numeric_width=0;
    for (int field=0;field<FIELD_COUNT;++field) {
        int chars=numeric_field_chars(field);
        layout.field_width[field]=(chars-1)*layout.digit_width+layout.point_width;
        RECT ink=app.ink.suffix[field];
        wchar_t glyph[]={suffixes[field],0};
        layout.suffix_width[field]=app.ink.atlas.dc?ink.right-ink.left:text_width(dc,glyph);
        numeric_width+=layout.field_width[field]+layout.suffix_width[field];
    }
    numeric_width+=layout.percent_gap;
    layout.client_width=layout.text_x+numeric_width+layout.edge_gap;
    return layout;
}
static void draw_row_text(HDC dc,const panel_row *row,const panel_layout *layout,int y) {
    int x=layout->text_x;
    for (int field=0;field<FIELD_COUNT;++field) {
        int number_end=x+layout->field_width[field];
        int end=number_end+layout->suffix_width[field];
        if (row->valid) {
            const wchar_t *value=row->values[field];
            int length=(int)wcslen(value), advances[VALUE_CAP],width=0;
            for (int i=0;i<length;++i) {
                advances[i]=value[i]==L'.'?layout->point_width:layout->digit_width;
                width+=advances[i];
            }
            /* Align the leading ink in its digit slot, keeping all decimal anchors fixed. */
            int left=number_end-width, bearing=app.ink.left[value[0]-L'0'];
            TextOutW(dc,left-bearing,y,value,1);
            ExtTextOutW(dc,left+advances[0],y,0,NULL,value+1,length-1,advances+1);
        } else {
            int right=field==0?number_end:end;
            TextOutW(dc,right-app.ink.right_dash,y,L"-",1);
        }
        if (row->valid || field==0) {
            RECT ink=app.ink.suffix[field];
            int left=number_end;
            if (app.ink.atlas.dc) {
                StretchBlt(dc,left,y+app.ink.digit_top,ink.right-ink.left,app.ink.digit_height,
                           app.ink.atlas.dc,ink.left,ink.top+row->high*app.ink.color_step,
                           ink.right-ink.left,ink.bottom-ink.top,SRCCOPY);
            } else TextOutW(dc,left,y,&suffixes[field],1);
        }
        x=end+(field==1?layout->percent_gap:0);
    }
}
static void window_dimensions(int *width,int *height) {
    HWND window=app.window;
    HDC dc=GetDC(window);
    if (!dc) { *width=scale(180); *height=scale(54); return; }
    HGDIOBJ old_font=SelectObject(dc,app.font);
    panel_layout layout=measure_layout(dc);
    SelectObject(dc,old_font);
    ReleaseDC(window,dc);
    RECT rect={0,0,layout.client_width,layout.client_height};
    AdjustWindowRectExForDpi(&rect,WS_POPUP,FALSE,WS_EX_TOOLWINDOW,app.dpi);
    *width=rect.right-rect.left;
    *height=rect.bottom-rect.top;
}
/* Match the taskbar panel's 13px starting font and 135-DIP width fitting. */
static void fit_small_font_to_taskbar(void) {
    if (app.ui_scale!=80 || !app.window) return;
    const int base_pixels=13;
    const int max_width=dpi_scale(135);
    for (int pixels=base_pixels;pixels>=1;--pixels) {
        if (!set_font_pixels(pixels)) return;
        measure_ink();
        int width,height;
        window_dimensions(&width,&height);
        if (width<=max_width) return;
    }
}
static void paint_panel(HDC target,RECT rect) {
    int width=rect.right,height=rect.bottom;
    if (!size_surface(&app.frame,target,width,height)) return;
    HDC dc=app.frame.dc;
    HGDIOBJ old_font=SelectObject(dc,app.font);
    panel_layout layout=measure_layout(dc);
    FillRect(dc,&rect,app.background_brush);
    SetBkMode(dc,TRANSPARENT);
    for (int i=0;i<2;++i) {
        SetTextColor(dc,app.rows[i].high?RGB(219,64,64):app.text_color);
        int icon_y=layout.first_y+i*layout.row_step;
        int y=icon_y+(icon_slot_size(&layout)-layout.row_height)/2-app.ink.digit_top;
        draw_row_text(dc,&app.rows[i],&layout,y);
        COLORREF color=app.rows[i].high?RGB(219,64,64):app.text_color;
        draw_icon_mark_aa(dc,layout.edge_gap,icon_y,
                          icon_slot_size(&layout),color,i!=0);
    }
    BitBlt(target,0,0,width,height,dc,0,0,SRCCOPY);
    SelectObject(dc,old_font);
}
static void refresh_text(void) {
    static diagnostic_state win_age={0},file_delay={0},wsl_age={0};
    EnterCriticalSection(&app.lock);
    mm_memory win=app.windows; bool win_ok=app.windows_ok;
    uint64_t win_at=app.windows_at, file_started=app.file_started;
    mm_tracker t=app.tracker; bool lease_failed=app.lease_failed;
    LeaveCriticalSection(&app.lock);
    uint64_t now=GetTickCount64();
    bool overdue=file_started && now-file_started>=2000;
    if (overdue && app.threads[1]) CancelSynchronousIo(app.threads[1]);
    diagnose(&file_delay,"WSL I/O",overdue?"file worker timed out":NULL,0,"elapsed_ms=%llu",file_started?now-file_started:0);
    bool win_stale=win_ok && now-win_at>=MM_STALE_MS;
    diagnose(&win_age,"Windows freshness",win_stale?"sample expired":NULL,0,"age_ms=%llu",win_at?now-win_at:0);
    if (t.status==MM_OK || t.status==MM_WAITING) mm_expire(&t,now);
    if (t.status==MM_OK || t.status==MM_STALE)
        diagnose(&wsl_age,"WSL freshness",t.status==MM_STALE?"sample expired":NULL,0,
             "last_sequence=%llu age_ms=%llu",t.sample.sequence,t.baseline?now-t.observed_at:0);
    if (app.dragging) { app.drag_refresh_pending=true; return; }
    panel_row rows[2];
    memcpy(rows,app.rows,sizeof rows);
    for (int i=0;i<2;++i) { rows[i].valid=false; rows[i].high=false; }
    if (win_ok && !win_stale) set_metrics(&rows[0],win,app.threshold[0]);
    if (!overdue && !lease_failed && t.status==MM_OK) set_metrics(&rows[1],t.sample.memory,app.threshold[1]);
    if (!app.has_title || memcmp(rows,app.rows,sizeof rows)!=0) {
        bool layout_changed=false;
        for (int field=0;field<FIELD_COUNT;++field) {
            for (int i=0;i<2;++i) {
                if (wcslen(rows[i].values[field])!=wcslen(app.rows[i].values[field])) layout_changed=true;
            }
        }
        bool fit_font=layout_changed || !app.has_title;
        app.has_title=true;
        memcpy(app.rows,rows,sizeof rows);
        if (fit_font) fit_small_font_to_taskbar();
        wchar_t lines[2][256];
        for (int i=0;i<2;++i) describe_row(&rows[i],lines[i],ARRAY_COUNT(lines[i]));
        wchar_t title[640];
        swprintf(title,640,L"Memory Monitor %hs | Windows: %ls | WSL: %ls",MM_VERSION,lines[0],lines[1]);
        if (layout_changed) resize_window_to_layout(app.window);
        SetWindowTextW(app.window,title);
        InvalidateRect(app.window,NULL,FALSE);
    }
}
static void taskbar_command(mm_taskbar_command command,void *context) {
    (void)context;
    if (command==MM_TASKBAR_READY) {
        if (app.prefer_taskbar && app.window && IsWindowVisible(app.window))
            ShowWindow(app.window,SW_HIDE);
        return;
    }
    UINT id=command==MM_TASKBAR_FLOAT?ID_TASKBAR:command==MM_TASKBAR_ABOUT?ID_ABOUT:
           command==MM_TASKBAR_EXIT?ID_EXIT:0;
    if (id) PostMessageW(app.window,WM_COMMAND,id,0);
}
static bool sync_taskbar_mode(void) {
    if (!app.prefer_taskbar) {
        mm_taskbar_host_hide();
        if (!IsWindowVisible(app.window)) ShowWindow(app.window,SW_SHOWNOACTIVATE);
        return false;
    }
    mm_taskbar_row rows[2]={0};
    for (int i=0;i<2;++i) {
        memcpy(rows[i].used,app.rows[i].values[0],sizeof rows[i].used);
        memcpy(rows[i].total,app.rows[i].values[1],sizeof rows[i].total);
        memcpy(rows[i].percent,app.rows[i].values[2],sizeof rows[i].percent);
        rows[i].valid=app.rows[i].valid;
        rows[i].high=app.rows[i].high;
    }
    wchar_t symbols[PATH_CAP];
    if (!join_path(symbols,app.data_dir,L"symbols")) symbols[0]=0;
    mm_taskbar_host_start(taskbar_command,NULL,symbols);
    bool shown=mm_taskbar_host_update(rows);
    if (shown) {
        if (IsWindowVisible(app.window)) ShowWindow(app.window,SW_HIDE);
    } else if (!IsWindowVisible(app.window)) {
        ShowWindow(app.window,SW_SHOWNOACTIVATE);
    }
    return shown;
}
static void keep_visible(HWND window) {
    RECT r; GetWindowRect(window,&r);
    HMONITOR monitor=MonitorFromRect(&r,MONITOR_DEFAULTTONEAREST);
    MONITORINFO info={0}; info.cbSize=sizeof info;
    if (!GetMonitorInfoW(monitor,&info)) return;
    int width=r.right-r.left,height=r.bottom-r.top,x=r.left,y=r.top;
    if (x+width>info.rcWork.right) x=info.rcWork.right-width;
    if (y+height>info.rcWork.bottom) y=info.rcWork.bottom-height;
    if (x<info.rcWork.left) x=info.rcWork.left;
    if (y<info.rcWork.top) y=info.rcWork.top;
    SetWindowPos(window,HWND_TOPMOST,x,y,0,0,SWP_NOSIZE|SWP_NOACTIVATE);
}
static void save_position(HWND window) {
    RECT r; wchar_t text[32];
    if (!GetWindowRect(window,&r)) return;
    swprintf(text,32,L"%ld",r.left); WritePrivateProfileStringW(L"window",L"x",text,app.config);
    swprintf(text,32,L"%ld",r.top); WritePrivateProfileStringW(L"window",L"y",text,app.config);
}
static void apply_taskbar_mode(void) {
    sync_taskbar_mode();
    if (!app.prefer_taskbar) {
        keep_visible(app.window);
        save_position(app.window);
    }
}
static void save_ui_settings(void) {
    wchar_t text[16];
    swprintf(text,ARRAY_COUNT(text),L"%d",app.ui_scale);
    WritePrivateProfileStringW(L"window",L"ui_scale_percent",text,app.config);
    swprintf(text,ARRAY_COUNT(text),L"%d",app.dark_theme?1:0);
    WritePrivateProfileStringW(L"window",L"dark_theme",text,app.config);
}
static void resize_window_to_layout(HWND window) {
    RECT rect;
    int width,height;
    if (!GetWindowRect(window,&rect)) return;
    window_dimensions(&width,&height);
    if (rect.right-rect.left==width && rect.bottom-rect.top==height) return;
    SetWindowPos(window,HWND_TOPMOST,rect.left,rect.top,width,height,SWP_NOACTIVATE);
    keep_visible(window);
    save_position(window);
    InvalidateRect(window,NULL,FALSE);
}
static void apply_theme(HWND window,bool dark) {
    bool old_theme=app.dark_theme;
    HBRUSH fresh;
    if (old_theme==dark) return;
    fresh=CreateSolidBrush(dark?RGB(32,33,36):RGB(255,255,255));
    if (!fresh) return;
    app.dark_theme=dark;
    if (app.background_brush) DeleteObject(app.background_brush);
    app.background_brush=fresh;
    app.text_color=dark?RGB(241,243,244):RGB(32,33,36);
    measure_ink();
    resize_window_to_layout(window);
    save_ui_settings();
    InvalidateRect(window,NULL,FALSE);
}
static void apply_ui_scale(HWND window,int value) {
    value=normalize_ui_scale(value);
    if (app.ui_scale==value) return;
    app.ui_scale=value;
    update_font();
    measure_ink();
    fit_small_font_to_taskbar();
    resize_window_to_layout(window);
    save_ui_settings();
}
static int ui_scale_from_command(UINT command) {
    if (command==ID_SIZE_SMALL) return 80;
    if (command==ID_SIZE_NORMAL) return 100;
    if (command==ID_SIZE_LARGE) return 120;
    return 0;
}
static void append_size_menu(HMENU menu) {
    HMENU submenu=CreatePopupMenu();
    if (!submenu) return;
    struct { UINT id; int value; const wchar_t *label; } items[]={
        {ID_SIZE_SMALL,80,L"小（80%）"},
        {ID_SIZE_NORMAL,100,L"标准（100%）"},
        {ID_SIZE_LARGE,120,L"大（120%）"}
    };
    for (size_t i=0;i<ARRAY_COUNT(items);++i) {
        UINT flags=MF_STRING;
        if (app.ui_scale==items[i].value) flags|=MF_CHECKED;
        AppendMenuW(submenu,flags,items[i].id,items[i].label);
    }
    if (!AppendMenuW(menu,MF_POPUP,(UINT_PTR)submenu,L"窗口大小")) DestroyMenu(submenu);
}
static void handle_menu_command(HWND window,UINT command) {
    int scale_value;
    if (command==ID_EXIT) { PostMessageW(window,WM_CLOSE,0,0); return; }
    if (command==ID_TASKBAR) {
        app.prefer_taskbar=!app.prefer_taskbar;
        WritePrivateProfileStringW(L"window",L"taskbar",app.prefer_taskbar?L"1":L"0",app.config);
        apply_taskbar_mode();
        return;
    }
    if (command==ID_ABOUT) {
        ShellExecuteW(window,L"open",L"https://github.com/ZeroJehovah/memory-monitor",NULL,NULL,SW_SHOWNORMAL);
        return;
    }
    if (command==ID_THEME_DARK) { apply_theme(window,!app.dark_theme); return; }
    scale_value=ui_scale_from_command(command);
    if (scale_value) apply_ui_scale(window,scale_value);
}
static void adjust_ui_scale_from_wheel(HWND window,int delta) {
    static const int choices[]={80,100,120};
    int index=app.ui_scale==80?0:app.ui_scale==120?2:1;
    app.wheel_delta+=delta;
    while (app.wheel_delta>=WHEEL_DELTA) {
        if (index<2) ++index;
        app.wheel_delta-=WHEEL_DELTA;
    }
    while (app.wheel_delta<=-WHEEL_DELTA) {
        if (index>0) --index;
        app.wheel_delta+=WHEEL_DELTA;
    }
    apply_ui_scale(window,choices[index]);
}
static void finish_drag_move(HWND window) {
    if (!app.dragging) return;
    app.dragging=false;
    ReleaseCapture();
    keep_visible(window);
    save_position(window);
    if (app.drag_refresh_pending) {
        app.drag_refresh_pending=false;
        refresh_text();
    }
}
static void show_context_menu(HWND window,POINT point) {
    HMENU menu=CreatePopupMenu();
    UINT flags=MF_STRING;
    UINT chosen;
    if (!menu) return;
    if (app.dark_theme) flags|=MF_CHECKED;
    AppendMenuW(menu,MF_STRING|(app.prefer_taskbar?MF_CHECKED:0),ID_TASKBAR,L"在任务栏显示");
    if (IsWindowVisible(window)) {
        AppendMenuW(menu,flags,ID_THEME_DARK,L"暗色主题");
        append_size_menu(menu);
    }
    AppendMenuW(menu,MF_SEPARATOR,0,NULL);
    AppendMenuW(menu,MF_STRING,ID_ABOUT,L"关于");
    AppendMenuW(menu,MF_STRING,ID_EXIT,L"退出");
    SetForegroundWindow(window);
    chosen=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_WORKAREA,
                          point.x,point.y,0,window,NULL);
    DestroyMenu(menu);
    if (chosen) handle_menu_command(window,chosen);
}
static LRESULT CALLBACK window_proc(HWND window, UINT msg, WPARAM w, LPARAM l) {
    switch(msg) {
    case WM_CREATE: app.window=window; return 0;
    case WM_TIMER: refresh_text(); if (!app.dragging) sync_taskbar_mode(); return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc=BeginPaint(window,&ps);
        RECT rect; GetClientRect(window,&rect);
        paint_panel(dc,rect);
        EndPaint(window,&ps); return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
        if (GetCursorPos(&app.drag_start) && GetWindowRect(window,&app.drag_window_start)) {
            app.dragging=true; app.drag_refresh_pending=false;
            SetCapture(window);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (app.dragging) {
            POINT cursor;
            if (GetCursorPos(&cursor)) {
                int x=app.drag_window_start.left+cursor.x-app.drag_start.x;
                int y=app.drag_window_start.top+cursor.y-app.drag_start.y;
                SetWindowPos(window,NULL,x,y,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER);
            }
            return 0;
        }
        return DefWindowProcW(window,msg,w,l);
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
        finish_drag_move(window);
        return 0;
    case WM_NCRBUTTONUP: case WM_CONTEXTMENU: {
        POINT point;
        if (msg==WM_CONTEXTMENU && (int)(short)LOWORD(l)!=-1 && (int)(short)HIWORD(l)!=-1) {
            point.x=GET_X_LPARAM(l); point.y=GET_Y_LPARAM(l);
        } else GetCursorPos(&point);
        show_context_menu(window,point);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(w)==ID_TASKBAR || LOWORD(w)==ID_EXIT || LOWORD(w)==ID_ABOUT || LOWORD(w)==ID_THEME_DARK ||
            ui_scale_from_command(LOWORD(w))!=0) {
            handle_menu_command(window,LOWORD(w)); return 0;
        }
        return DefWindowProcW(window,msg,w,l);
    case WM_EXITSIZEMOVE: finish_drag_move(window); return 0;
    case WM_DISPLAYCHANGE:
        if (!app.prefer_taskbar) { keep_visible(window); save_position(window); }
        sync_taskbar_mode();
        return 0;
    case WM_DPICHANGED: {
        app.dpi=HIWORD(w); update_font(); measure_ink(); fit_small_font_to_taskbar(); RECT *r=(RECT*)l;
        int width,height; window_dimensions(&width,&height);
        SetWindowPos(window,HWND_TOPMOST,r->left,r->top,width,height,SWP_NOACTIVATE);
        keep_visible(window); save_position(window); InvalidateRect(window,NULL,FALSE);
        sync_taskbar_mode(); return 0;
    }
    case WM_MOUSEWHEEL:
        adjust_ui_scale_from_wheel(window,GET_WHEEL_DELTA_WPARAM(w)); return 0;
    case WM_POWERBROADCAST:
        if (w==PBT_APMRESUMEAUTOMATIC || w==PBT_APMRESUMESUSPEND || w==PBT_APMSUSPEND) {
            InterlockedIncrement(&app.generation);
            EnterCriticalSection(&app.lock); mm_reset(&app.tracker); app.windows_ok=false; LeaveCriticalSection(&app.lock);
            if (app.threads[1]) CancelSynchronousIo(app.threads[1]);
            refresh_text();
            sync_taskbar_mode();
        }
        return TRUE;
    case WM_CLOSE: save_position(window); DestroyWindow(window); return 0;
    case WM_DESTROY:
        mm_taskbar_host_shutdown();
        KillTimer(window,1); SetEvent(app.stop);
        for (int i=0;i<3;++i) if (app.threads[i]) CancelSynchronousIo(app.threads[i]);
        PostQuitMessage(0); return 0;
    default: return DefWindowProcW(window,msg,w,l);
    }
}
static unsigned read_threshold(const wchar_t *key) {
    wchar_t text[16];
    DWORD length=GetPrivateProfileStringW(L"thresholds",key,L"",text,ARRAY_COUNT(text),app.config);
    if (!length) WritePrivateProfileStringW(L"thresholds",key,L"90",app.config);
    if (!length || length>3) return 90;
    unsigned value=0;
    for (DWORD i=0;i<length;++i) {
        if (text[i]<L'0' || text[i]>L'9') return 90;
        value=value*10+(unsigned)(text[i]-L'0');
    }
    return value>=1 && value<=100 ? value : 90;
}
static bool configure(int count, wchar_t **args) {
    wchar_t exe[PATH_CAP];
    DWORD length=GetModuleFileNameW(NULL,exe,PATH_CAP);
    if (!length || length>=PATH_CAP) return false;
    wchar_t *slash=wcsrchr(exe,L'\\'); if (!slash) return false; *slash=0;
    if (!join_path(app.data_dir,exe,L"data")) return false;
    for (int i=1;i<count;++i) {
        if (!wcscmp(args[i],L"--data-dir") && i+1<count) {
            if (wcslen(args[++i])>=PATH_CAP-64) return false;
            wcscpy(app.data_dir,args[i]);
        } else if (!wcscmp(args[i],L"--distro") && i+1<count) {
            if (wcslen(args[++i])>=ARRAY_COUNT(app.distro)) return false;
            wcscpy(app.distro,args[i]);
        } else return false;
    }
    /* Local drive paths only: never access a UNC path that could start WSL. */
    if (wcslen(app.data_dir)<3 || app.data_dir[1]!=L':' || app.data_dir[2]!=L'\\') return false;
    wchar_t root[]={app.data_dir[0],L':',L'\\',0};
    UINT type=GetDriveTypeW(root);
    if (type!=DRIVE_FIXED && type!=DRIVE_REMOVABLE) return false;
    if (!CreateDirectoryW(app.data_dir,NULL) && GetLastError()!=ERROR_ALREADY_EXISTS) return false;
    if (!join_path(app.snapshot,app.data_dir,L"wsl.snapshot") || !join_path(app.lease,app.data_dir,L"viewer.lease") ||
        !join_path(app.lease_tmp,app.data_dir,L".viewer-lease.tmp") || !join_path(app.config,app.data_dir,L"window.ini")) return false;
    wchar_t normalized[PATH_CAP];
    DWORD full_length=GetFullPathNameW(app.data_dir,PATH_CAP,normalized,NULL);
    if (!full_length || full_length>=PATH_CAP) return false;
    CharLowerBuffW(normalized,(DWORD)wcslen(normalized));
    uint64_t hash=14695981039346656037ULL;
    for (const wchar_t *p=normalized;*p;++p) hash=(hash^(uint64_t)*p)*1099511628211ULL;
    wchar_t name[80]; swprintf(name,80,L"Local\\MemoryMonitor-%016llx",(unsigned long long)hash);
    app.mutex=CreateMutexW(NULL,TRUE,name);
    if (!app.mutex) return false;
    if (GetLastError()==ERROR_ALREADY_EXISTS) { app.duplicate=true; return false; }
    app.ui_scale=normalize_ui_scale(GetPrivateProfileIntW(L"window",L"ui_scale_percent",100,app.config));
    app.prefer_taskbar=GetPrivateProfileIntW(L"window",L"taskbar",0,app.config)!=0;
    app.dark_theme=GetPrivateProfileIntW(L"window",L"dark_theme",0,app.config)!=0;
    app.threshold[0]=read_threshold(L"windows_percent");
    app.threshold[1]=read_threshold(L"wsl_percent");
    if (!*app.distro) GetPrivateProfileStringW(L"collector",L"distribution",L"",app.distro,256,app.config);
    else WritePrivateProfileStringW(L"collector",L"distribution",app.distro,app.config);
    LARGE_INTEGER counter; QueryPerformanceCounter(&counter);
    snprintf(app.lease_token,sizeof app.lease_token,"%lu-%llu",GetCurrentProcessId(),(unsigned long long)counter.QuadPart);
    return true;
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE previous,LPWSTR command,int show) {
    (void)previous; (void)command; (void)show;
    int count=0; wchar_t **args=CommandLineToArgvW(GetCommandLineW(),&count);
    if (!args || !configure(count,args)) {
        if (args) LocalFree(args);
        if (app.duplicate) { CloseHandle(app.mutex); return 3; }
        MessageBoxW(NULL,L"无法启动：请检查本地目录权限、启动参数，或是否已有窗口正在使用此目录。",L"Memory Monitor",MB_ICONERROR);
        if (app.mutex) CloseHandle(app.mutex);
        return 1;
    }
    LocalFree(args);
    InitializeCriticalSection(&app.lock); mm_reset(&app.tracker);
    app.stop=CreateEventW(NULL,TRUE,FALSE,NULL);
    if (!app.stop) return 1;
    app.dpi=GetDpiForSystem(); update_font();
    if (!update_theme_colors()) {
        MessageBoxW(NULL,L"无法初始化悬浮窗主题。",L"Memory Monitor",MB_ICONERROR);
        return 1;
    }
    WNDCLASSW wc={0}; wc.lpfnWndProc=window_proc; wc.hInstance=instance;
    wc.hCursor=LoadCursorW(NULL,IDC_ARROW); wc.lpszClassName=L"MemoryMonitorWindow";
    if (!RegisterClassW(&wc)) return 1;
    measure_ink();
    RECT work; SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    int width,height; window_dimensions(&width,&height);
    int x=(int)GetPrivateProfileIntW(L"window",L"x",work.right-width-scale(20),app.config);
    int y=(int)GetPrivateProfileIntW(L"window",L"y",work.top+scale(30),app.config);
    HWND window=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,wc.lpszClassName,L"Memory Monitor",
                                WS_POPUP,x,y,width,height,NULL,NULL,instance,NULL);
    if (!window) return 1;
    app.dpi=GetDpiForWindow(window); update_font(); measure_ink(); fit_small_font_to_taskbar();
    RECT initial; GetWindowRect(window,&initial); window_dimensions(&width,&height);
    SetWindowPos(window,HWND_TOPMOST,initial.left,initial.top,width,height,SWP_NOACTIVATE);
    if (!diagnostics_start(app.data_dir)) return 1;
    keep_visible(window); save_position(window); refresh_text();
    ShowWindow(window,SW_SHOWNOACTIVATE); UpdateWindow(window); if (!SetTimer(window,1,MM_PERIOD_MS,NULL)) PostMessageW(window,WM_CLOSE,0,0);
    apply_taskbar_mode();
    app.threads[0]=CreateThread(NULL,0,windows_worker,NULL,0,NULL);
    app.threads[1]=CreateThread(NULL,0,file_worker,NULL,0,NULL);
    app.threads[2]=CreateThread(NULL,0,discovery_worker,NULL,0,NULL);
    if (!app.threads[0] || !app.threads[1] || !app.threads[2]) PostMessageW(window,WM_CLOSE,0,0);
    MSG message;
    while (GetMessageW(&message,NULL,0,0)>0) { TranslateMessage(&message); DispatchMessageW(&message); }
    bool clean=true;
    for (int i=0;i<3;++i) if (app.threads[i]) {
        if (WaitForSingleObject(app.threads[i],3000)!=WAIT_OBJECT_0) clean=false;
        CloseHandle(app.threads[i]);
    }
    /* A broken local filesystem cannot strand the UI. Process exit closes any remaining handles;
       the Linux collector also stops when its lease ceases to advance. Never kill a WSL instance. */
    if (!clean) ExitProcess(2);
    release_surface(&app.frame);
    release_surface(&app.ink.atlas);
    diagnostics_stop();
    CloseHandle(app.stop); ReleaseMutex(app.mutex); CloseHandle(app.mutex);
    if (app.font) DeleteObject(app.font);
    if (app.background_brush) DeleteObject(app.background_brush);
    DeleteCriticalSection(&app.lock);
    return 0;
}
