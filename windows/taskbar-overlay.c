#include <windows.h>
#include <shellapi.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include "diagnostics.h"
#include "resource.h"
#include "taskbar-overlay.h"

#define TB_LINE_CAP 160
#define TB_PANEL_WIDTH 150
#define TB_PANEL_HEIGHT 32
#define TB_FONT_PIXELS 12
#define TB_HIT_CLASS L"MemoryMonitorTaskbarHitWindow"

typedef struct {
    wchar_t lines[2][TB_LINE_CAP];
    HFONT font;
    int font_pixels, digit_width, digit_height, ink_top;
    int width, height, content_x, first_y, row_step;
    uint64_t key;
} tb_layout;

static struct {
    HINSTANCE instance;
    HWND window, hit_window, taskbar;
    mm_taskbar_command_fn command;
    void *command_context;
    mm_taskbar_row rows[2];
    tb_layout layout;
    HICON icons[2][2]; /* [row][normal or high] */
    HBRUSH background;
    diagnostic_state diagnostic;
    COLORREF background_color, text_color;
    bool wanted, class_registered, light_theme;
    UINT dpi;
} tb;

static int scale_for_dpi(int value,UINT dpi) {
    return MulDiv(value,(int)dpi,96);
}

static bool system_uses_light_theme(void) {
    DWORD light=0,size=sizeof light;
    RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme",RRF_RT_REG_DWORD,NULL,&light,&size);
    return light!=0;
}

static void destroy_icons(void) {
    for (int row=0;row<2;++row) for (int high=0;high<2;++high) {
        if (tb.icons[row][high]) DestroyIcon(tb.icons[row][high]);
        tb.icons[row][high]=NULL;
    }
}

static bool load_icons(void) {
    int size=scale_for_dpi(32,tb.dpi);
    if (size<1) size=1;
    const int resources[2][2]={
        {tb.light_theme?IDR_WINDOWS_ICON:IDR_WINDOWS_DARK_ICON,IDR_WINDOWS_HIGH_ICON},
        {tb.light_theme?IDR_UBUNTU_ICON:IDR_UBUNTU_DARK_ICON,IDR_UBUNTU_HIGH_ICON}
    };
    HICON fresh[2][2]={{0}};
    for (int row=0;row<2;++row) for (int high=0;high<2;++high)
        fresh[row][high]=(HICON)LoadImageW(tb.instance,MAKEINTRESOURCEW(resources[row][high]),
                                          IMAGE_ICON,size,size,LR_DEFAULTCOLOR);
    for (int row=0;row<2;++row) for (int high=0;high<2;++high) {
        if (!fresh[row][high]) {
            for (int r=0;r<2;++r) for (int h=0;h<2;++h)
                if (fresh[r][h]) DestroyIcon(fresh[r][h]);
            return false;
        }
    }
    destroy_icons();
    memcpy(tb.icons,fresh,sizeof fresh);
    return true;
}

static bool update_theme(void) {
    bool light=system_uses_light_theme();
    if (tb.background && light==tb.light_theme) return true;
    COLORREF background=light?RGB(255,255,255):RGB(0,0,0);
    HBRUSH brush=CreateSolidBrush(background);
    if (!brush) return false;
    bool old_light=tb.light_theme;
    UINT old_dpi=tb.dpi;
    tb.light_theme=light;
    if (!tb.dpi) tb.dpi=96;
    if (!load_icons()) {
        tb.light_theme=old_light;
        tb.dpi=old_dpi;
        DeleteObject(brush);
        return false;
    }
    if (tb.background) DeleteObject(tb.background);
    tb.background=brush;
    tb.background_color=background;
    tb.text_color=light?RGB(24,24,24):RGB(255,255,255);
    if (tb.window) {
        SetLayeredWindowAttributes(tb.window,tb.background_color,0,LWA_COLORKEY);
        InvalidateRect(tb.window,NULL,FALSE);
    }
    return true;
}

static int numeric_field_chars(int field) {
    int width=4;
    for (int row=0;row<2;++row) {
        const wchar_t *value=field==0?tb.rows[row].used:field==1?tb.rows[row].total:tb.rows[row].percent;
        int length=(int)wcslen(value);
        if (length>width) width=length;
    }
    return width;
}

static uint64_t layout_key(void) {
    uint64_t key=(uint64_t)tb.dpi<<32;
    for (int field=0;field<3;++field) key=(key*1099511628211ULL)^(uint64_t)numeric_field_chars(field);
    for (int row=0;row<2;++row) key=(key*1099511628211ULL)^(uint64_t)tb.rows[row].valid;
    return key;
}

static void format_lines(tb_layout *layout) {
    int used=numeric_field_chars(0),total=numeric_field_chars(1),percent=numeric_field_chars(2);
    for (int row=0;row<2;++row) {
        const mm_taskbar_row *reading=&tb.rows[row];
        if (reading->valid)
            swprintf(layout->lines[row],TB_LINE_CAP,L"%*ls/%*lsG %*ls%%",
                     used,reading->used,total,reading->total,percent,reading->percent);
        else
            swprintf(layout->lines[row],TB_LINE_CAP,L"%*ls/%*ls %*ls",
                     used,L"-",total+1,L"-",percent+1,L"-");
    }
}

static bool select_font(tb_layout *layout) {
    HDC dc=CreateCompatibleDC(NULL);
    if (!dc) return false;
    int target_width=scale_for_dpi(TB_PANEL_WIDTH,tb.dpi);
    int desired=scale_for_dpi(TB_FONT_PIXELS,tb.dpi);
    if (desired<1) desired=1;
    HFONT chosen=NULL;
    int chosen_width=0,chosen_height=0,chosen_ink_top=0,chosen_line_width=0;
    for (int pixels=desired;pixels>=1;--pixels) {
        HFONT font=CreateFontW(-pixels,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,
                               FIXED_PITCH|FF_MODERN,L"Consolas");
        if (!font) break;
        HGDIOBJ old=SelectObject(dc,font);
        int digit_width=0;
        GetCharWidth32W(dc,L'0',L'0',&digit_width);
        int digit_height=pixels*2/3;
        int ink_top=0;
        GLYPHMETRICS glyph={0};
        MAT2 matrix={{0,1},{0,0},{0,0},{0,1}};
        if (GetGlyphOutlineW(dc,L'0',GGO_METRICS,&glyph,0,NULL,&matrix)!=GDI_ERROR) {
            if (glyph.gmBlackBoxY) digit_height=(int)glyph.gmBlackBoxY;
            TEXTMETRICW metrics={0};
            if (GetTextMetricsW(dc,&metrics) && glyph.gmptGlyphOrigin.y<=metrics.tmAscent)
                ink_top=metrics.tmAscent-glyph.gmptGlyphOrigin.y;
        }
        int line_width=0;
        for (int row=0;row<2;++row) {
            SIZE size={0};
            if (GetTextExtentPoint32W(dc,layout->lines[row],(int)wcslen(layout->lines[row]),&size) && size.cx>line_width)
                line_width=size.cx;
        }
        if (digit_width<1) digit_width=pixels/2;
        if (digit_width<1) digit_width=1;
        if (digit_height<1) digit_height=1;
        int needed=digit_width*2+digit_height+line_width;
        SelectObject(dc,old);
        if (needed<=target_width || pixels==1) {
            chosen=font;
            chosen_width=digit_width;
            chosen_height=digit_height;
            chosen_ink_top=ink_top;
            chosen_line_width=line_width;
            break;
        }
        DeleteObject(font);
    }
    DeleteDC(dc);
    if (!chosen) return false;
    if (layout->font) DeleteObject(layout->font);
    layout->font=chosen;
    layout->digit_width=chosen_width;
    layout->digit_height=chosen_height;
    layout->ink_top=chosen_ink_top;
    layout->width=target_width;
    int content_width=chosen_height+chosen_width+chosen_line_width;
    layout->content_x=layout->width-chosen_width-content_width;
    if (layout->content_x<chosen_width) layout->content_x=chosen_width;
    return true;
}

static bool prepare_layout(int panel_height) {
    format_lines(&tb.layout);
    uint64_t key=layout_key();
    if (!tb.layout.font || key!=tb.layout.key) {
        if (!select_font(&tb.layout)) return false;
        tb.layout.key=key;
    }
    tb.layout.height=panel_height;
    int row_gap=tb.layout.digit_height;
    int content_height=tb.layout.digit_height*2+row_gap;
    tb.layout.first_y=(panel_height-content_height)/2;
    if (tb.layout.first_y<0) tb.layout.first_y=0;
    tb.layout.row_step=tb.layout.digit_height+row_gap;
    return true;
}

static void draw_rows(HDC dc) {
    RECT bounds={0,0,tb.layout.width,tb.layout.height};
    FillRect(dc,&bounds,tb.background);
    SetBkMode(dc,TRANSPARENT);
    HGDIOBJ old_font=SelectObject(dc,tb.layout.font);
    for (int row=0;row<2;++row) {
        int y=tb.layout.first_y+row*tb.layout.row_step;
        SetTextColor(dc,tb.rows[row].high?RGB(219,64,64):tb.text_color);
        DrawIconEx(dc,tb.layout.content_x,y,tb.icons[row][tb.rows[row].high],tb.layout.digit_height,
                   tb.layout.digit_height,0,NULL,DI_NORMAL);
        TextOutW(dc,tb.layout.content_x+tb.layout.digit_height+tb.layout.digit_width,
                 y-tb.layout.ink_top,tb.layout.lines[row],(int)wcslen(tb.layout.lines[row]));
    }
    SelectObject(dc,old_font);
}

static void format_title(wchar_t *title,size_t count) {
    swprintf(title,count,L"Memory Monitor | Windows: %ls | WSL: %ls",tb.layout.lines[0],tb.layout.lines[1]);
}

static void show_menu(void) {
    HMENU menu=CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu,MF_STRING,MM_TASKBAR_FLOAT,L"切换到悬浮窗");
    AppendMenuW(menu,MF_STRING,MM_TASKBAR_HELP,L"使用说明");
    AppendMenuW(menu,MF_SEPARATOR,0,NULL);
    AppendMenuW(menu,MF_STRING,MM_TASKBAR_EXIT,L"退出");
    POINT point;
    GetCursorPos(&point);
    HWND owner=tb.hit_window?tb.hit_window:tb.window;
    SetForegroundWindow(owner);
    UINT chosen=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_WORKAREA,
                               point.x,point.y,0,owner,NULL);
    DestroyMenu(menu);
    PostMessageW(owner,WM_NULL,0,0);
    if (chosen && tb.command) tb.command((mm_taskbar_command)chosen,tb.command_context);
}

static LRESULT CALLBACK taskbar_window_proc(HWND window,UINT message,WPARAM w,LPARAM l) {
    switch (message) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_NCHITTEST: return HTCLIENT;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc=BeginPaint(window,&paint);
        draw_rows(dc);
        EndPaint(window,&paint);
        return 0;
    }
    case WM_RBUTTONUP: show_menu(); return 0;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        update_theme();
        InvalidateRect(window,NULL,FALSE);
        return 0;
    case WM_DESTROY:
        if (tb.window==window) tb.window=NULL;
        return 0;
    default: return DefWindowProcW(window,message,w,l);
    }
}

static LRESULT CALLBACK taskbar_hit_proc(HWND window,UINT message,WPARAM w,LPARAM l) {
    switch (message) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_NCHITTEST: return HTCLIENT;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc=BeginPaint(window,&paint);
        RECT bounds;
        GetClientRect(window,&bounds);
        FillRect(dc,&bounds,(HBRUSH)GetStockObject(BLACK_BRUSH));
        EndPaint(window,&paint);
        return 0;
    }
    case WM_RBUTTONUP: show_menu(); return 0;
    case WM_DESTROY:
        if (tb.hit_window==window) tb.hit_window=NULL;
        return 0;
    default: return DefWindowProcW(window,message,w,l);
    }
}

static bool register_window_class(void) {
    if (tb.class_registered) return true;
    WNDCLASSW cls={0};
    cls.lpfnWndProc=taskbar_window_proc;
    cls.hInstance=tb.instance;
    cls.hCursor=LoadCursorW(NULL,IDC_ARROW);
    cls.lpszClassName=MM_TASKBAR_CLASS;
    if (!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    WNDCLASSW hit={0};
    hit.lpfnWndProc=taskbar_hit_proc;
    hit.hInstance=tb.instance;
    hit.hCursor=LoadCursorW(NULL,IDC_ARROW);
    hit.lpszClassName=TB_HIT_CLASS;
    if (!RegisterClassW(&hit) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    tb.class_registered=true;
    return true;
}

static void destroy_overlay(void) {
    if (tb.hit_window && IsWindow(tb.hit_window)) DestroyWindow(tb.hit_window);
    tb.hit_window=NULL;
    if (tb.window && IsWindow(tb.window)) DestroyWindow(tb.window);
    tb.window=NULL;
    tb.taskbar=NULL;
}

static bool fullscreen_suppresses_panel(void) {
    QUERY_USER_NOTIFICATION_STATE state;
    if (FAILED(SHQueryUserNotificationState(&state))) return false;
    return state==QUNS_BUSY || state==QUNS_RUNNING_D3D_FULL_SCREEN ||
           state==QUNS_PRESENTATION_MODE || state==QUNS_NOT_PRESENT;
}

static bool attach_overlay(void) {
    HWND taskbar=FindWindowW(L"Shell_TrayWnd",NULL);
    if (!taskbar) {
        diagnose(&tb.diagnostic,"Taskbar host","primary taskbar not found",GetLastError(),"class=Shell_TrayWnd");
        return false;
    }
    HWND notify=FindWindowExW(taskbar,NULL,L"TrayNotifyWnd",NULL);
    if (!notify) {
        diagnose(&tb.diagnostic,"Taskbar host","notification area not found",GetLastError(),"class=TrayNotifyWnd");
        return false;
    }
    RECT taskbar_rect,notify_rect;
    if (!GetWindowRect(taskbar,&taskbar_rect) || !GetWindowRect(notify,&notify_rect) ||
        taskbar_rect.right<=taskbar_rect.left || taskbar_rect.bottom<=taskbar_rect.top) {
        diagnose(&tb.diagnostic,"Taskbar host","cannot measure primary taskbar",GetLastError(),"taskbar or notification rectangle invalid");
        return false;
    }
    if (taskbar_rect.right-taskbar_rect.left < taskbar_rect.bottom-taskbar_rect.top) {
        diagnose(&tb.diagnostic,"Taskbar host","unsupported taskbar orientation",ERROR_NOT_SUPPORTED,"fixed native panel requires a horizontal primary taskbar");
        return false;
    }
    UINT dpi=GetDpiForWindow(taskbar);
    if (!dpi) dpi=96;
    if (dpi!=tb.dpi) {
        UINT old_dpi=tb.dpi;
        tb.dpi=dpi;
        if (!load_icons()) {
            tb.dpi=old_dpi;
            return false;
        }
    }
    if (!update_theme()) return false;
    int height=scale_for_dpi(TB_PANEL_HEIGHT,dpi);
    int taskbar_height=taskbar_rect.bottom-taskbar_rect.top;
    if (height>taskbar_height-2) height=taskbar_height-2;
    if (!prepare_layout(height)) return false;

    if (tb.window && (!IsWindow(tb.window) || !IsWindow(tb.hit_window) ||
        tb.taskbar!=taskbar || !IsWindow(tb.taskbar))) destroy_overlay();
    int x=notify_rect.left-tb.layout.width;
    int y=taskbar_rect.top+(taskbar_height-height)/2;
    if (x<taskbar_rect.left) {
        diagnose(&tb.diagnostic,"Taskbar host","notification area leaves no room",ERROR_NOT_ENOUGH_MEMORY,"x=%d width=%d",x,tb.layout.width);
        return false;
    }
    if (!tb.window) {
        if (!register_window_class()) return false;
        tb.window=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_LAYERED|WS_EX_TOPMOST,
                                  MM_TASKBAR_CLASS,L"Memory Monitor",WS_POPUP,
                                  x,y,tb.layout.width,height,NULL,NULL,tb.instance,NULL);
        if (!tb.window) {
            diagnose(&tb.diagnostic,"Taskbar host","cannot create taskbar panel",GetLastError(),"parent=Shell_TrayWnd");
            return false;
        }
        SetWindowLongPtrW(tb.window,GWLP_HWNDPARENT,(LONG_PTR)taskbar);
        tb.hit_window=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_LAYERED|WS_EX_TOPMOST,
                                      TB_HIT_CLASS,L"Memory Monitor taskbar input",WS_POPUP,
                                      x,y,tb.layout.width,height,NULL,NULL,tb.instance,NULL);
        if (!tb.hit_window) {
            DWORD error=GetLastError();
            DestroyWindow(tb.window);
            tb.window=NULL;
            diagnose(&tb.diagnostic,"Taskbar host","cannot create taskbar hit target",error,"parent=Shell_TrayWnd");
            return false;
        }
        SetWindowLongPtrW(tb.hit_window,GWLP_HWNDPARENT,(LONG_PTR)taskbar);
        if (!SetLayeredWindowAttributes(tb.hit_window,0,1,LWA_ALPHA)) {
            DWORD error=GetLastError();
            destroy_overlay();
            diagnose(&tb.diagnostic,"Taskbar host","cannot configure taskbar hit target",error,"LWA_ALPHA");
            return false;
        }
        tb.taskbar=taskbar;
    }
    bool show=!fullscreen_suppresses_panel();
    UINT position_flags=SWP_NOACTIVATE|(show?SWP_SHOWWINDOW:0);
    if (!SetWindowPos(tb.window,HWND_TOPMOST,x,y,tb.layout.width,height,position_flags) ||
        !SetWindowPos(tb.hit_window,HWND_TOPMOST,x,y,tb.layout.width,height,position_flags)) {
        diagnose(&tb.diagnostic,"Taskbar host","cannot position taskbar panel",GetLastError(),"x=%d y=%d width=%d height=%d",
                 x,y,tb.layout.width,height);
        destroy_overlay();
        return false;
    }
    if (!show) {
        ShowWindow(tb.hit_window,SW_HIDE);
        ShowWindow(tb.window,SW_HIDE);
    }
    SetLayeredWindowAttributes(tb.hit_window,0,1,LWA_ALPHA);
    if (!SetLayeredWindowAttributes(tb.window,tb.background_color,0,LWA_COLORKEY)) {
        diagnose(&tb.diagnostic,"Taskbar host","cannot apply taskbar transparency",GetLastError(),"LWA_COLORKEY");
        destroy_overlay();
        return false;
    }
    wchar_t title[640];
    format_title(title,sizeof title/sizeof title[0]);
    SetWindowTextW(tb.window,title);
    SetWindowTextW(tb.hit_window,title);
    InvalidateRect(tb.window,NULL,FALSE);
    UpdateWindow(tb.window);
    diagnose(&tb.diagnostic,"Taskbar host",NULL,0,"window=top-level owner=Shell_TrayWnd width=%d height=%d dpi=%u",
             tb.layout.width,height,dpi);
    return show ? IsWindowVisible(tb.window)!=FALSE : true;
}

void mm_taskbar_overlay_start(mm_taskbar_command_fn command,void *context) {
    tb.command=command;
    tb.command_context=context;
    tb.wanted=true;
}

bool mm_taskbar_overlay_update(const mm_taskbar_row rows[2]) {
    if (!tb.wanted || !rows) return false;
    memcpy(tb.rows,rows,sizeof tb.rows);
    if (!tb.instance) tb.instance=GetModuleHandleW(NULL);
    return attach_overlay();
}

void mm_taskbar_overlay_hide(void) {
    tb.wanted=false;
    destroy_overlay();
    diagnose(&tb.diagnostic,"Taskbar host",NULL,0,"hidden");
}

void mm_taskbar_overlay_shutdown(void) {
    mm_taskbar_overlay_hide();
    if (tb.layout.font) DeleteObject(tb.layout.font);
    tb.layout.font=NULL;
    if (tb.background) DeleteObject(tb.background);
    tb.background=NULL;
    destroy_icons();
    tb.command=NULL;
    tb.command_context=NULL;
}
