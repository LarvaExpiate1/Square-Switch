#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>

#define TITLE L"SquareSwitch"
#define PREFS L"Software\\SquareSwitch"
#define MAX_PATHS 32
#define MAX_MODES (MAX_PATHS * 3)
typedef DISPLAYCONFIG_PATH_INFO Path;
typedef DISPLAYCONFIG_SOURCE_MODE Source;
typedef DISPLAYCONFIG_RATIONAL Rate;

typedef struct {
    UINT32 count, modes, main;
    Path paths[MAX_PATHS];
    DISPLAYCONFIG_MODE_INFO table[MAX_MODES];
} Layout;

static Layout before, proposed, actual;
static DEVMODEW original;
static DISPLAYCONFIG_SOURCE_DEVICE_NAME gdi;
static WCHAR text[1024];

static int message(const WCHAR *description) {
    MessageBoxW(NULL,description,TITLE,MB_OK|MB_ICONWARNING|MB_SETFOREGROUND|MB_TOPMOST);
    return 1;
}

static Source *source(Layout *cfg,UINT32 i) {
    return &cfg->table[cfg->paths[i].sourceInfo.modeInfoIdx].sourceMode;
}

static BOOL snapshot(Layout *cfg) {
    cfg->count=MAX_PATHS;
    cfg->modes=MAX_MODES;
    if(QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&cfg->count,cfg->paths,
                          &cfg->modes,cfg->table,NULL)!=ERROR_SUCCESS) return FALSE;
    cfg->main=MAX_PATHS;
    for(UINT32 i=0;i<cfg->count;i++) {
        UINT32 idx=cfg->paths[i].sourceInfo.modeInfoIdx;
        if(idx>=cfg->modes || cfg->table[idx].infoType!=DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE)
            return FALSE;
        Source *s=source(cfg,i);
        if(!s->position.x && !s->position.y) {
            if(cfg->main!=MAX_PATHS) return FALSE; // cloned primary
            cfg->main=i;
        }
    }
    return cfg->main!=MAX_PATHS;
}

static BOOL sameTarget(const Path *a,const Path *b) {
    return a->targetInfo.id==b->targetInfo.id &&
           a->targetInfo.adapterId.LowPart==b->targetInfo.adapterId.LowPart &&
           a->targetInfo.adapterId.HighPart==b->targetInfo.adapterId.HighPart;
}

static BOOL sameRate(Rate a,Rate b) {
    if(!a.Denominator || !b.Denominator)
        return a.Denominator==b.Denominator && a.Numerator==b.Numerator;
    return (ULONGLONG)a.Numerator*b.Denominator==(ULONGLONG)b.Numerator*a.Denominator;
}

// Match by output, not enumeration order. Windows may move the right edge of
// the desktop, but no other monitor should change mode or refresh rate.
static BOOL matches(UINT32 width) {
    if(!snapshot(&actual) || actual.count!=before.count) return FALSE;
    for(UINT32 i=0;i<before.count;i++) {
        Path *old=&before.paths[i];
        UINT32 j=0;
        while(j<actual.count && !sameTarget(old,&actual.paths[j])) j++;
        if(j==actual.count || ((i==before.main)!=(j==actual.main))) return FALSE;
        Path *now=&actual.paths[j];
        Source *a=source(&before,i), *b=source(&actual,j);
        if(b->width!=(i==before.main?width:a->width) || b->height!=a->height ||
           b->pixelFormat!=a->pixelFormat || old->targetInfo.rotation!=now->targetInfo.rotation ||
           !sameRate(old->targetInfo.refreshRate,now->targetInfo.refreshRate)) return FALSE;
    }
    return TRUE;
}

static BOOL checkMode(UINT32 width) {
    for(int i=0;i<5;i++) {
        if(matches(width)) return TRUE;
        Sleep(120);
    }
    return FALSE;
}

static LONG submit(Layout *cfg,UINT32 action) {
    return SetDisplayConfig(cfg->count,cfg->paths,cfg->modes,cfg->table,
                            SDC_USE_SUPPLIED_DISPLAY_CONFIG|action);
}

static BOOL restore(void) {
    UINT32 width=source(&before,before.main)->width;
    if(submit(&before,SDC_APPLY)==ERROR_SUCCESS && checkMode(width)) return TRUE;
    ChangeDisplaySettingsExW(gdi.viewGdiDeviceName,&original,NULL,0,NULL);
    if(checkMode(width)) return TRUE;
    SetDisplayConfig(0,NULL,0,NULL,SDC_APPLY|SDC_USE_DATABASE_CURRENT);
    if(checkMode(width)) return TRUE;
    message(L"Не удалось подтвердить возврат прежнего режима. Открой параметры экрана Windows и выбери 1920 × 1080.");
    return FALSE;
}

// Resize the desktop surface without changing the signal timings.
// Keep screens to the right adjacent when the primary width changes.
static LONG scaleMode(UINT32 width, DISPLAYCONFIG_SCALING scaling) {
    proposed=before;
    Source *s=source(&proposed,proposed.main);
    LONG old=(LONG)s->width;
    for(UINT32 i=0;i<proposed.modes;i++) {
        DISPLAYCONFIG_MODE_INFO *m=&proposed.table[i];
        if(m->infoType==DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE && m->sourceMode.position.x>=old)
            m->sourceMode.position.x+=(LONG)width-old;
    }
    s->width=width;
    proposed.paths[proposed.main].targetInfo.scaling=scaling;
    LONG status=submit(&proposed,SDC_VALIDATE);
    return status==ERROR_SUCCESS ? submit(&proposed,SDC_APPLY) : status;
}

static HRESULT CALLBACK countdown(HWND wnd,UINT event,WPARAM ms,LPARAM data,LONG_PTR param) {
    (void)data;(void)param;
    if(event==TDN_CREATED) {
        SetWindowPos(wnd,HWND_TOPMOST,0,0,0,0,SWP_NOSIZE|SWP_NOMOVE);
        SetForegroundWindow(wnd);
    }
    if(event==TDN_TIMER) {
        if(ms>=15000) SendMessageW(wnd,TDM_CLICK_BUTTON,IDCANCEL,0);
        else {
            WCHAR footer[100];
            wsprintfW(footer,L"Автовозврат к 1920 × 1080 через %u сек.",15-(UINT)(ms/1000));
            SendMessageW(wnd,TDM_UPDATE_ELEMENT_TEXT,TDE_FOOTER,(LPARAM)footer);
        }
    }
    return S_OK;
}

typedef struct {
    WCHAR monitor[128];
    Rate hz;
    UINT32 scaling,signalW,signalH;
} Profile;

static BOOL keepSquare(BOOL forceAsk) {
    Profile p={0},saved={0};
    Path *path=&actual.paths[actual.main];
    DISPLAYCONFIG_TARGET_DEVICE_NAME name={0};
    name.header.type=DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
    name.header.size=sizeof(name);
    name.header.adapterId=path->targetInfo.adapterId;
    name.header.id=path->targetInfo.id;
    BOOL known=DisplayConfigGetDeviceInfo(&name.header)==ERROR_SUCCESS && name.monitorDevicePath[0];
    if(known) lstrcpynW(p.monitor,name.monitorDevicePath,128);
    p.hz=path->targetInfo.refreshRate;
    p.scaling=path->targetInfo.scaling;
    UINT32 idx=path->targetInfo.modeInfoIdx;
    if(idx<actual.modes) {
        DISPLAYCONFIG_2DREGION size=actual.table[idx].targetMode.targetVideoSignalInfo.activeSize;
        p.signalW=size.cx; p.signalH=size.cy;
    }
    DWORD bytes=sizeof(saved);
    if(known && !forceAsk &&
       RegGetValueW(HKEY_CURRENT_USER,PREFS,L"Confirmed",RRF_RT_REG_BINARY,NULL,&saved,&bytes)==ERROR_SUCCESS &&
       bytes==sizeof(saved) && !memcmp(&saved,&p,bytes)) return TRUE;

    const TASKDIALOG_BUTTON buttons[]={{IDOK,L"Оставить"},{IDCANCEL,L"Вернуть 1920 × 1080"}};
    TASKDIALOGCONFIG dialog={0};
    dialog.cbSize=sizeof(dialog);
    dialog.hInstance=GetModuleHandleW(NULL);
    dialog.dwFlags=TDF_ALLOW_DIALOG_CANCELLATION|TDF_CALLBACK_TIMER;
    dialog.pszWindowTitle=TITLE;
    dialog.pszMainIcon=MAKEINTRESOURCEW(101);
    dialog.pszMainInstruction=L"Оставить 1080 × 1080?";
    wsprintfW(text,L"Основной монитор  •  %u Гц\nПовторный запуск вернёт 1920 × 1080.",(UINT)original.dmDisplayFrequency);
    dialog.pszContent=text;
    dialog.pszFooter=L"Автовозврат к 1920 × 1080 через 15 сек.";
    dialog.cButtons=2;
    dialog.pButtons=buttons;
    dialog.nDefaultButton=IDOK;
    dialog.pfCallback=countdown;
    int answer=IDCANCEL;
    if(FAILED(TaskDialogIndirect(&dialog,&answer,NULL,NULL)) || answer!=IDOK) return FALSE;
    if(known) RegSetKeyValueW(HKEY_CURRENT_USER,PREFS,L"Confirmed",REG_BINARY,&p,sizeof(p));
    return TRUE;
}
static int run(void) {
    BOOL forceAsk=(GetAsyncKeyState(VK_SHIFT)&0x8000)!=0;
    if(!snapshot(&before))
        return message(L"Не удалось определить отдельный основной экран. Если экраны дублируются, выбери «Расширить» через Win + P.");
    Source *screen=source(&before,before.main);
    if((screen->width!=1920 && screen->width!=1080) || screen->height!=1080) {
        wsprintfW(text,L"Сейчас установлено %u × %u. Для переключения сначала выбери 1920 × 1080 или 1080 × 1080 в параметрах экрана.",
                  screen->width,screen->height);
        return message(text);
    }
    UINT32 want=screen->width==1920 ? 1080 : 1920;
    Path *primary=&before.paths[before.main];
    gdi.header.type=DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    gdi.header.size=sizeof(gdi);
    gdi.header.adapterId=primary->sourceInfo.adapterId;
    gdi.header.id=primary->sourceInfo.id;
    original.dmSize=sizeof(original);
    if(DisplayConfigGetDeviceInfo(&gdi.header)!=ERROR_SUCCESS ||
       !EnumDisplaySettingsExW(gdi.viewGdiDeviceName,ENUM_CURRENT_SETTINGS,&original,0) ||
       original.dmPelsWidth!=screen->width || original.dmPelsHeight!=1080 ||
       original.dmDisplayFrequency<=1 || !primary->targetInfo.refreshRate.Denominator ||
       !primary->targetInfo.refreshRate.Numerator)
        return message(L"Не удалось проверить режим основного монитора. Проверь настройки экрана Windows и повтори запуск.");

    DEVMODEW next=original;
    next.dmFields=DM_PELSWIDTH|DM_PELSHEIGHT|DM_DISPLAYFREQUENCY|DM_BITSPERPEL;
    next.dmPelsWidth=want;
    LONG gdiCode=ChangeDisplaySettingsExW(gdi.viewGdiDeviceName,&next,NULL,CDS_TEST,NULL);
    if(gdiCode==DISP_CHANGE_SUCCESSFUL)
        gdiCode=ChangeDisplaySettingsExW(gdi.viewGdiDeviceName,&next,NULL,0,NULL);

    BOOL ok=FALSE;
    if(gdiCode==DISP_CHANGE_SUCCESSFUL) {
        ok=checkMode(want);
        if(!ok && !restore()) return 1;
    }
    LONG scaleCode=0;
    for(int attempt=0;!ok && attempt<2;attempt++) {
        scaleCode=scaleMode(want,attempt==0?DISPLAYCONFIG_SCALING_PREFERRED:
                            (want==1080?DISPLAYCONFIG_SCALING_STRETCHED:DISPLAYCONFIG_SCALING_IDENTITY));
        if(scaleCode==ERROR_SUCCESS) {
            ok=checkMode(want);
            if(!ok && !restore()) return 1;
        }
    }
    if(!ok) {
        wsprintfW(text,L"Не удалось включить %u × 1080 при %u Гц с сохранением частоты.\n\n%s\n\nКоды Windows  •  GDI %ld, CCD %ld",
                  want,(UINT)original.dmDisplayFrequency,
                  want==1080?L"Проверь доступность 1080 × 1080 в панели управления NVIDIA и масштабирование на ГП.":
                             L"Выбери 1920 × 1080 в параметрах экрана Windows.",gdiCode,scaleCode);
        return message(text);
    }
    if(want==1080 && !keepSquare(forceAsk)) return restore()?0:1;
    return 0;
}

int WINAPI WinMain(HINSTANCE instance,HINSTANCE previous,LPSTR args,int show) {
    (void)instance; (void)previous; (void)args; (void)show;
    HANDLE guard=CreateMutexW(NULL,FALSE,L"Local\\SquareSwitch.1080.v1");
    if(!guard || GetLastError()==ERROR_ALREADY_EXISTS) ExitProcess(0);
    ExitProcess(run());
}
