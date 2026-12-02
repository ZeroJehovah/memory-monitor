#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <objbase.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "metrics.h"
#include "resource.h"
#include "version.h"

#define WM_SAMPLE (WM_APP + 1)
#define ID_EXIT 100
#define ID_ABOUT 101
#define ID_THEME_DARK 102
#define ID_SIZE_SMALL 103
#define ID_SIZE_NORMAL 104
#define ID_SIZE_LARGE 105
#define PATH_CAP 1024
#define ARRAY_COUNT(a) (sizeof(a)/sizeof((a)[0]))
enum discovery { DISC_UNKNOWN, DISC_RUNNING, DISC_STOPPED, DISC_ABSENT, DISC_WSL1, DISC_NO_SELECTION };
enum { FIELD_COUNT=3, VALUE_CAP=24 };
typedef struct {
    wchar_t values[FIELD_COUNT][VALUE_CAP]; /* Used, total, percent; each has one decimal. */
    wchar_t status[128];                    /* Nonempty for an unavailable sample. */
} panel_row;
typedef struct {
    int row_height, digit_width, point_width, field_width[FIELD_COUNT], suffix_width[FIELD_COUNT];
    int text_x, first_y, row_step, client_width, client_height;
} panel_layout;
static const wchar_t *const suffixes[FIELD_COUNT]={L" / ",L" G  ",L"%"};
typedef struct {
    CRITICAL_SECTION lock;
    HWND window;
    HANDLE stop, threads[3], mutex;
    mm_memory windows;
    bool windows_ok;
    uint64_t windows_at, file_started;
    mm_tracker tracker;
    enum discovery discovery;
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
    HINSTANCE instance;
    HICON icons[2];
    HBRUSH background_brush;
    COLORREF text_color;
    HFONT font;
    UINT dpi;
    panel_row rows[2];
    DWORD startup;
} app_state;
static app_state app;

static bool join_path(wchar_t *out, const wchar_t *dir, const wchar_t *name) {
    return swprintf(out,PATH_CAP,L"%ls\\%ls",dir,name) > 0;
}
static void publish(void) { PostMessageW(app.window,WM_SAMPLE,0,0); }
static DWORD WINAPI windows_worker(void *unused) {
    (void)unused;
    do {
        MEMORYSTATUSEX m = {0}; m.dwLength = sizeof m;
        BOOL valid = GlobalMemoryStatusEx(&m);
        mm_memory sample = {m.ullTotalPhys,m.ullAvailPhys};
        EnterCriticalSection(&app.lock);
        app.windows_ok = valid && mm_memory_valid(sample);
        if (app.windows_ok) { app.windows=sample; app.windows_at=GetTickCount64(); }
        LeaveCriticalSection(&app.lock);
        publish();
    } while (WaitForSingleObject(app.stop,1000) == WAIT_TIMEOUT);
    return 0;
}
static bool write_lease(uint64_t sequence) {
    char text[128];
    int length = snprintf(text,sizeof text,"%s %llu\n",app.lease_token,(unsigned long long)sequence);
    HANDLE file = CreateFileW(app.lease_tmp,GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                              NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written=0;
    BOOL ok = WriteFile(file,text,(DWORD)length,&written,NULL);
    CloseHandle(file);
    if (!ok || written != (DWORD)length) { DeleteFileW(app.lease_tmp); return false; }
    if (!MoveFileExW(app.lease_tmp,app.lease,MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(app.lease_tmp); return false; }
    return true;
}
static DWORD WINAPI file_worker(void *unused) {
    (void)unused;
    mm_tracker tracker; mm_reset(&tracker);
    LONG generation=InterlockedCompareExchange(&app.generation,0,0);
    uint64_t lease_number=0, next_lease=0;
    do {
        LONG current = InterlockedCompareExchange(&app.generation,0,0);
        if (current != generation) { mm_reset(&tracker); generation=current; }
        uint64_t now=GetTickCount64();
        EnterCriticalSection(&app.lock); app.file_started=now; LeaveCriticalSection(&app.lock);
        if (now >= next_lease) {
            bool ok=write_lease(++lease_number);
            EnterCriticalSection(&app.lock); app.lease_failed=!ok; LeaveCriticalSection(&app.lock);
            next_lease=now+5000;
        }
        HANDLE file=CreateFileW(app.snapshot,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                                NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
        if (file == INVALID_HANDLE_VALUE) {
            DWORD error=GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
                if (tracker.baseline) tracker.status=MM_STALE;
            } else tracker.status=MM_READ_ERROR;
        } else {
            char text[MM_MAX_SNAPSHOT+1]; DWORD bytes=0; LARGE_INTEGER size;
            if (!GetFileSizeEx(file,&size) || size.QuadPart > MM_MAX_SNAPSHOT || size.QuadPart <= 0) {
                tracker.status=MM_INVALID;
            } else if (!ReadFile(file,text,sizeof text,&bytes,NULL)) {
                tracker.status=MM_READ_ERROR;
            } else {
                mm_snapshot sample;
                if (mm_parse_snapshot(text,bytes,&sample)) mm_observe(&tracker,&sample,GetTickCount64());
                else tracker.status=MM_INVALID;
            }
            CloseHandle(file);
        }
        if (tracker.status == MM_OK || tracker.status == MM_WAITING) mm_expire(&tracker,GetTickCount64());
        EnterCriticalSection(&app.lock);
        if (generation == InterlockedCompareExchange(&app.generation,0,0)) app.tracker=tracker;
        app.file_started=0;
        LeaveCriticalSection(&app.lock);
        publish();
    } while (WaitForSingleObject(app.stop,1000) == WAIT_TIMEOUT);
    DeleteFileW(app.lease);
    DeleteFileW(app.lease_tmp);
    return 0;
}

/* Run only WSL enumeration. No command ever enters or starts a distribution. */
static int list_wsl(bool running, wchar_t *out, size_t capacity) {
    wchar_t exe[MAX_PATH], command[MAX_PATH+100];
    UINT length=GetSystemDirectoryW(exe,MAX_PATH);
    if (!length || length+9 >= MAX_PATH) return -1;
    wcscat(exe,L"\\wsl.exe");
    if (GetFileAttributesW(exe)==INVALID_FILE_ATTRIBUTES) return -2;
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
        TerminateProcess(process.hProcess,1); goto done;
    }
    ResumeThread(process.hThread);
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
            if (available > sizeof bytes-used) goto done;
            if (!ReadFile(read_pipe,bytes+used,available,&received,NULL)) goto done;
            used+=received;
        }
        if (WaitForSingleObject(process.hProcess,0)==WAIT_OBJECT_0) {
            if (available) continue;
            break;
        }
        if (GetTickCount64()>=deadline || WaitForSingleObject(app.stop,20)==WAIT_OBJECT_0) goto done;
    }
    DWORD code;
    if (!GetExitCodeProcess(process.hProcess,&code) || code) goto done;
    if (!used) { out[0]=0; result=0; goto done; }
    if ((used>=2 && bytes[0]==0xff && bytes[1]==0xfe) ||
        (used>=2 && used%2==0 && bytes[used-1]==0 && (bytes[used-2]=='\n'||bytes[used-2]=='\r'))) {
        size_t offset=(bytes[0]==0xff&&bytes[1]==0xfe)?2:0;
        size_t count=(used-offset)/2;
        if ((used-offset)%2 || count>=capacity) goto done;
        for (size_t i=0;i<count;++i) out[i]=(wchar_t)(bytes[offset+i*2] | (bytes[offset+i*2+1]<<8));
        out[count]=0;
    } else {
        int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char*)bytes,(int)used,out,(int)capacity-1);
        if (!count) goto done;
        out[count]=0;
    }
    result=0;
done:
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
    do {
        EnterCriticalSection(&app.lock); bool healthy=app.tracker.status==MM_OK; LeaveCriticalSection(&app.lock);
        if (!healthy) {
            wchar_t names[8192];
            enum discovery state=DISC_UNKNOWN;
            int listed=list_wsl(false,names,ARRAY_COUNT(names));
            if (listed==-2 || (listed==0 && !*names)) state=DISC_ABSENT;
            else if (listed==0) {
                if (!*app.distro) state=DISC_NO_SELECTION;
                else if (!contains_name(names,app.distro)) state=DISC_ABSENT;
                else if (distro_version(app.distro)==1) state=DISC_WSL1;
                else if (list_wsl(true,names,ARRAY_COUNT(names))==0)
                    state=contains_name(names,app.distro)?DISC_RUNNING:DISC_STOPPED;
            }
            EnterCriticalSection(&app.lock); app.discovery=state; LeaveCriticalSection(&app.lock);
            publish();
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
static void update_font(void) {
    HFONT fresh=CreateFontW(-scale(15),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    if (fresh) { if (app.font) DeleteObject(app.font); app.font=fresh; }
}
static void resize_window_to_layout(HWND window);
static bool update_icons(void) {
    int windows_resource=app.dark_theme?IDR_WINDOWS_DARK_ICON:IDR_WINDOWS_ICON;
    int ubuntu_resource=app.dark_theme?IDR_UBUNTU_DARK_ICON:IDR_UBUNTU_ICON;
    HICON fresh[2]={
        (HICON)LoadImageW(app.instance,MAKEINTRESOURCEW(windows_resource),IMAGE_ICON,
                          scale(15),scale(15),LR_DEFAULTCOLOR),
        (HICON)LoadImageW(app.instance,MAKEINTRESOURCEW(ubuntu_resource),IMAGE_ICON,
                          scale(15),scale(15),LR_DEFAULTCOLOR)
    };
    if (!fresh[0] || !fresh[1]) {
        if (fresh[0]) DestroyIcon(fresh[0]);
        if (fresh[1]) DestroyIcon(fresh[1]);
        return false;
    }
    for (size_t i=0;i<ARRAY_COUNT(app.icons);++i) {
        if (app.icons[i]) DestroyIcon(app.icons[i]);
        app.icons[i]=fresh[i];
    }
    return true;
}
static bool update_theme_colors(void) {
    COLORREF color=app.dark_theme?RGB(32,33,36):RGB(255,255,255);
    HBRUSH fresh=CreateSolidBrush(color);
    if (!fresh) return false;
    if (app.background_brush) DeleteObject(app.background_brush);
    app.background_brush=fresh;
    app.text_color=app.dark_theme?RGB(241,243,244):RGB(32,33,36);
    return true;
}
static void set_metrics(panel_row *row,mm_memory m) {
    swprintf(row->values[0],VALUE_CAP,L"%.1f",(double)(m.total-m.available)/1073741824.0);
    swprintf(row->values[1],VALUE_CAP,L"%.1f",(double)m.total/1073741824.0);
    swprintf(row->values[2],VALUE_CAP,L"%.1f",mm_percent(m));
}
static void describe_row(const panel_row *row,wchar_t *text,size_t count) {
    if (row->status[0]) swprintf(text,count,L"%ls",row->status);
    else swprintf(text,count,L"%4ls / %4ls G  %4ls%%",row->values[0],row->values[1],row->values[2]);
}
static int text_width(HDC dc,const wchar_t *text) {
    SIZE size={0};
    return GetTextExtentPoint32W(dc,text,(int)wcslen(text),&size)?size.cx:0;
}
static panel_layout measure_layout(HDC dc) {
    panel_layout layout={0};
    TEXTMETRICW metrics={0}; GetTextMetricsW(dc,&metrics);
    layout.row_height=metrics.tmHeight;
    layout.first_y=scale(6);
    layout.row_step=layout.row_height+scale(3);
    layout.client_height=2*layout.first_y+layout.row_step+layout.row_height;
    layout.text_x=scale(6)+scale(13)+scale(5);
    int digit_widths[10];
    if (GetCharWidth32W(dc,L'0',L'9',digit_widths)) {
        for (int i=0;i<10;++i)
            if (digit_widths[i]>layout.digit_width) layout.digit_width=digit_widths[i];
    }
    if (!layout.digit_width) layout.digit_width=text_width(dc,L"0");
    layout.point_width=text_width(dc,L".");
    int content_width=0, numeric_width=0;
    bool show_numbers=false;
    for (int field=0;field<FIELD_COUNT;++field) {
        int chars=4; /* Two integer digits, decimal point and one fractional digit. */
        for (int i=0;i<2;++i) {
            if (app.rows[i].status[0]) continue;
            show_numbers=true;
            int length=(int)wcslen(app.rows[i].values[field]);
            if (length>chars) chars=length;
        }
        layout.field_width[field]=(chars-1)*layout.digit_width+layout.point_width;
        layout.suffix_width[field]=text_width(dc,suffixes[field]);
        numeric_width+=layout.field_width[field]+layout.suffix_width[field];
    }
    if (show_numbers) content_width=numeric_width;
    for (int i=0;i<2;++i) {
        int status_width=text_width(dc,app.rows[i].status);
        if (status_width>content_width) content_width=status_width;
    }
    layout.client_width=layout.text_x+content_width+scale(2);
    return layout;
}
static void draw_row_text(HDC dc,const panel_row *row,const panel_layout *layout,int y) {
    int x=layout->text_x;
    if (row->status[0]) {
        RECT rect={x,y,layout->client_width,y+layout->row_height};
        DrawTextW(dc,row->status,-1,&rect,DT_LEFT|DT_SINGLELINE|DT_NOPREFIX);
        return;
    }
    for (int field=0;field<FIELD_COUNT;++field) {
        const wchar_t *value=row->values[field];
        int length=(int)wcslen(value), advances[VALUE_CAP];
        int width=0;
        for (int i=0;i<length;++i) {
            advances[i]=value[i]==L'.'?layout->point_width:layout->digit_width;
            width+=advances[i];
        }
        x+=layout->field_width[field];
        ExtTextOutW(dc,x-width,y,0,NULL,value,length,advances);
        TextOutW(dc,x,y,suffixes[field],(int)wcslen(suffixes[field]));
        x+=layout->suffix_width[field];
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
    AdjustWindowRectExForDpi(&rect,WS_POPUP|WS_BORDER,FALSE,WS_EX_TOOLWINDOW,app.dpi);
    *width=rect.right-rect.left;
    *height=rect.bottom-rect.top;
}
static void paint_panel(HDC target,RECT rect) {
    int width=rect.right,height=rect.bottom;
    if (width<=0 || height<=0) return;
    BITMAPINFO info={0};
    info.bmiHeader.biSize=sizeof(info.bmiHeader);
    info.bmiHeader.biWidth=width;
    info.bmiHeader.biHeight=-height;
    info.bmiHeader.biPlanes=1;
    info.bmiHeader.biBitCount=32;
    uint32_t *pixels=NULL;
    HDC buffer=CreateCompatibleDC(target);
    HBITMAP bitmap=buffer?CreateDIBSection(target,&info,DIB_RGB_COLORS,(void**)&pixels,NULL,0):NULL;
    HGDIOBJ old_bitmap=bitmap?SelectObject(buffer,bitmap):NULL;
    HDC dc=old_bitmap?buffer:target;
    HGDIOBJ old_font=SelectObject(dc,app.font);
    panel_layout layout=measure_layout(dc);
    FillRect(dc,&rect,app.background_brush);
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,app.text_color);
    for (int i=0;i<2;++i)
        draw_row_text(dc,&app.rows[i],&layout,layout.first_y+i*layout.row_step);

    /* Read the same pixels we will present, after GDI has finished drawing both rows. */
    if (old_bitmap) GdiFlush();
    uint32_t background=old_bitmap?(pixels[0]&0xffffff):0;
    for (int i=0;i<2;++i) {
        int y0=layout.first_y+i*layout.row_step, y1=y0+layout.row_height;
        int top=y1, bottom=y0-1;
        if (old_bitmap) {
            for (int y=y0;y<y1 && y<height;++y) {
                for (int x=layout.text_x;x<width;++x) {
                    if ((pixels[y*width+x]&0xffffff)!=background) {
                        if (y<top) top=y;
                        bottom=y;
                        break;
                    }
                }
            }
        }
        int size=bottom-top+1;
        if (size<=0) { size=scale(13); top=y0+(layout.row_height-size)/2; }
        DrawIconEx(dc,scale(6),top,app.icons[i],size,size,0,NULL,DI_NORMAL);
    }
    if (old_bitmap) BitBlt(target,0,0,width,height,buffer,0,0,SRCCOPY);
    SelectObject(dc,old_font);
    if (old_bitmap) SelectObject(buffer,old_bitmap);
    if (bitmap) DeleteObject(bitmap);
    if (buffer) DeleteDC(buffer);
}
static void refresh_text(void) {
    if (app.dragging) { app.drag_refresh_pending=true; return; }
    panel_row rows[2]={0};
    EnterCriticalSection(&app.lock);
    mm_memory win=app.windows; bool win_ok=app.windows_ok;
    uint64_t win_at=app.windows_at, file_started=app.file_started;
    mm_tracker t=app.tracker; enum discovery d=app.discovery; bool lease_failed=app.lease_failed;
    LeaveCriticalSection(&app.lock);
    uint64_t now=GetTickCount64();
    if (t.status==MM_OK || t.status==MM_WAITING) mm_expire(&t,now);
    if (file_started && now-file_started>2000) {
        if (app.threads[1]) CancelSynchronousIo(app.threads[1]);
        t.status=MM_READ_ERROR;
    }
    bool win_fresh=win_ok && now-win_at<3000;
    if (win_fresh) set_metrics(&rows[0],win);
    else wcscpy(rows[0].status,L"— 采样失败或数据过期");
    if (lease_failed) wcscpy(rows[1].status,L"— 采集文件写入失败");
    else if (t.status==MM_OK) set_metrics(&rows[1],t.sample.memory);
    else if (t.status==MM_INVALID) wcscpy(rows[1].status,L"— 快照格式错误");
    else if (t.status==MM_READ_ERROR) wcscpy(rows[1].status,L"— 文件读取失败或超时");
    else if (t.status==MM_UNSUPPORTED || d==DISC_WSL1) wcscpy(rows[1].status,L"— WSL 1 不支持");
    else if (d==DISC_ABSENT) wcscpy(rows[1].status,L"— 未安装或未注册");
    else if (d==DISC_STOPPED) wcscpy(rows[1].status,L"— 发行版未运行");
    else if (t.status==MM_STALE) {
        uint64_t seconds=(now-t.observed_at)/1000;
        if (seconds>99999) seconds=99999;
        swprintf(rows[1].status,ARRAY_COUNT(rows[1].status),L"— 数据过期（%llu秒）",(unsigned long long)seconds);
    } else wcscpy(rows[1].status,L"— 等待采集脚本更新");
    if (memcmp(rows,app.rows,sizeof rows)!=0) {
        memcpy(app.rows,rows,sizeof rows);
        wchar_t lines[2][256];
        for (int i=0;i<2;++i) describe_row(&rows[i],lines[i],ARRAY_COUNT(lines[i]));
        wchar_t title[640];
        swprintf(title,640,L"Memory Monitor %hs | Windows: %ls | WSL: %ls",MM_VERSION,lines[0],lines[1]);
        SetWindowTextW(app.window,title);
        resize_window_to_layout(app.window);
        InvalidateRect(app.window,NULL,FALSE);
    }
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
    app.dark_theme=dark;
    fresh=CreateSolidBrush(dark?RGB(32,33,36):RGB(255,255,255));
    if (!fresh || !update_icons()) {
        if (fresh) DeleteObject(fresh);
        app.dark_theme=old_theme;
        return;
    }
    if (app.background_brush) DeleteObject(app.background_brush);
    app.background_brush=fresh;
    app.text_color=dark?RGB(241,243,244):RGB(32,33,36);
    save_ui_settings();
    InvalidateRect(window,NULL,FALSE);
}
static void apply_ui_scale(HWND window,int value) {
    int old_scale=app.ui_scale;
    value=normalize_ui_scale(value);
    if (old_scale==value) return;
    app.ui_scale=value;
    update_font();
    if (!update_icons()) {
        app.ui_scale=old_scale;
        update_font();
        update_icons();
        return;
    }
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
    if (command==ID_ABOUT) {
        MessageBoxW(window,
            L"显示：已用 / 总量 G · 百分比\n左键拖动；右键可切换亮暗主题和窗口大小，滚轮也可调节大小。\n\nWSL 脚本每 5 秒发布快照，15 秒未更新即过期。\n关闭窗口后采集脚本自动退出。\n再次启动采集请从已运行的 WSL 执行 scripts/start.sh。\n\n预览版：未注册服务或开机启动。",
            L"内存监控悬浮窗",MB_OK);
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
    AppendMenuW(menu,flags,ID_THEME_DARK,L"暗色主题");
    append_size_menu(menu);
    AppendMenuW(menu,MF_SEPARATOR,0,NULL);
    AppendMenuW(menu,MF_STRING,ID_ABOUT,L"使用说明");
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
    case WM_SAMPLE: case WM_TIMER: refresh_text(); return 0;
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
        if (LOWORD(w)==ID_EXIT || LOWORD(w)==ID_ABOUT || LOWORD(w)==ID_THEME_DARK ||
            ui_scale_from_command(LOWORD(w))!=0) {
            handle_menu_command(window,LOWORD(w)); return 0;
        }
        return DefWindowProcW(window,msg,w,l);
    case WM_EXITSIZEMOVE: finish_drag_move(window); return 0;
    case WM_DISPLAYCHANGE: keep_visible(window); return 0;
    case WM_DPICHANGED: {
        app.dpi=HIWORD(w); update_font(); update_icons(); RECT *r=(RECT*)l;
        int width,height; window_dimensions(&width,&height);
        SetWindowPos(window,HWND_TOPMOST,r->left,r->top,width,height,SWP_NOACTIVATE);
        keep_visible(window); save_position(window); InvalidateRect(window,NULL,FALSE); return 0;
    }
    case WM_MOUSEWHEEL:
        adjust_ui_scale_from_wheel(window,GET_WHEEL_DELTA_WPARAM(w)); return 0;
    case WM_POWERBROADCAST:
        if (w==PBT_APMRESUMEAUTOMATIC || w==PBT_APMRESUMESUSPEND || w==PBT_APMSUSPEND) {
            InterlockedIncrement(&app.generation);
            EnterCriticalSection(&app.lock); mm_reset(&app.tracker); app.windows_ok=false; app.discovery=DISC_UNKNOWN; LeaveCriticalSection(&app.lock);
            if (app.threads[1]) CancelSynchronousIo(app.threads[1]);
            refresh_text();
        }
        return TRUE;
    case WM_CLOSE: save_position(window); DestroyWindow(window); return 0;
    case WM_DESTROY:
        KillTimer(window,1); SetEvent(app.stop);
        for (int i=0;i<3;++i) if (app.threads[i]) CancelSynchronousIo(app.threads[i]);
        PostQuitMessage(0); return 0;
    default: return DefWindowProcW(window,msg,w,l);
    }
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
    app.dark_theme=GetPrivateProfileIntW(L"window",L"dark_theme",0,app.config)!=0;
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
    app.instance=instance; app.dpi=GetDpiForSystem(); update_font();
    if (!update_theme_colors() || !update_icons()) {
        MessageBoxW(NULL,L"无法加载悬浮窗主题资源。",L"Memory Monitor",MB_ICONERROR);
        return 1;
    }
    WNDCLASSW wc={0}; wc.lpfnWndProc=window_proc; wc.hInstance=instance;
    wc.hCursor=LoadCursorW(NULL,IDC_ARROW); wc.lpszClassName=L"MemoryMonitorWindow";
    if (!RegisterClassW(&wc)) return 1;
    RECT work; SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    wcscpy(app.rows[0].status,L"— 等待采样");
    wcscpy(app.rows[1].status,L"— 等待采集脚本更新");
    int width,height; window_dimensions(&width,&height);
    int x=(int)GetPrivateProfileIntW(L"window",L"x",work.right-width-scale(20),app.config);
    int y=(int)GetPrivateProfileIntW(L"window",L"y",work.top+scale(30),app.config);
    HWND window=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,wc.lpszClassName,L"Memory Monitor",
                                WS_POPUP|WS_BORDER,x,y,width,height,NULL,NULL,instance,NULL);
    if (!window) return 1;
    app.dpi=GetDpiForWindow(window); update_font(); update_icons();
    RECT initial; GetWindowRect(window,&initial); window_dimensions(&width,&height);
    SetWindowPos(window,HWND_TOPMOST,initial.left,initial.top,width,height,SWP_NOACTIVATE);
    keep_visible(window); refresh_text();
    ShowWindow(window,SW_SHOWNOACTIVATE); UpdateWindow(window); SetTimer(window,1,1000,NULL);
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
    CloseHandle(app.stop); ReleaseMutex(app.mutex); CloseHandle(app.mutex);
    if (app.font) DeleteObject(app.font);
    for (size_t i=0;i<ARRAY_COUNT(app.icons);++i) if (app.icons[i]) DestroyIcon(app.icons[i]);
    if (app.background_brush) DeleteObject(app.background_brush);
    DeleteCriticalSection(&app.lock);
    return 0;
}
