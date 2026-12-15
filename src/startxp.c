#define _WIN32_WINNT 0x0501
#define WINVER 0x0501
#define _WIN32_IE 0x0600
#ifndef UNICODE
#define UNICODE
#endif
#define _UNICODE
#define COBJMACROS
#include <windows.h>
#include <lm.h>
#include <oleauto.h>
#include "resource.h"
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <vssym32.h>
#include <windowsx.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <wchar.h>

static BOOL russian, seedDefaultPins;
enum { SIDEBAR_WIDTH = 172 };

static const WCHAR *tr(const WCHAR *english, const WCHAR *translated)
{
    return russian ? translated : english;
}

enum { SEARCH = 100, VIEW, OPTIONS, PINS_TOGGLE, FOLDER_BACK, FOLDER_CLOSE, TOGGLE = WM_APP + 1, CHECK_FOREGROUND, OPEN_MENU, DISMISS_MENU, SCROLL_MENU, ORDER_MENU };
enum { XP_ACCOUNT_HEIGHT = 64, ACCOUNT_FRAME_SIZE = 62, ACCOUNT_PICTURE_SIZE = 48 };
enum { SEARCH_BAR_HEIGHT = 46, FOOTER_HEIGHT = 44, CLASSIC_EDGE = 2, PROGRAM_BOTTOM = 1 };
enum { SYSTEM_FIRST = 300, SESSION_LOGOFF = 320, SESSION_SHUTDOWN };
typedef struct {
    const WCHAR *label, *russianLabel;
    int csidl;
    const WCHAR *method;
} SystemLink;

static const SystemLink systemLinks[] = {
    {L"My Computer", L"Мой компьютер", CSIDL_DRIVES, NULL},
    {L"My Documents", L"Мои документы", CSIDL_PERSONAL, NULL},
    {L"Control Panel", L"Панель управления", CSIDL_CONTROLS, NULL},
    {L"Printers and Faxes", L"Принтеры и факсы", CSIDL_PRINTERS, NULL},
    {L"Network Connections", L"Сетевые подключения", CSIDL_CONNECTIONS, NULL},
    {L"Search Files", L"Поиск файлов", 0, L"FindFiles"},
    {L"Run...", L"Выполнить…", 0, L"FileRun"},
    {L"Add or Remove Programs", L"Установленное ПО", 0, NULL}
};
enum { ALL_SYSTEM_LINKS = (1u << ARRAYSIZE(systemLinks)) - 1 };
static unsigned enabledSystemLinks = ALL_SYSTEM_LINKS;
static BOOL refreshPictureOnOpen;
static void refresh_account(BOOL refreshPicture);

#define REPLAY_MARK ((ULONG_PTR)0x53545850)

typedef struct {
    WCHAR path[MAX_PATH];
    WCHAR relative[MAX_PATH];
    WCHAR name[MAX_PATH];
    int icon, smallIcon;
    BOOL pinned, folder, topLevel, uninstaller;
    FILETIME lastWrite, created;
    BOOL recentOwn, recent;
    int preview[4], previewCount;
} Item;

static Item *items, *cachedItems;
static size_t cachedCount;
static HIMAGELIST cachedLarge, cachedSmall;
static int loosePreview[4], loosePreviewCount;
static size_t count, capacity;
static HWND window, search, content, view, pinsToggle, options;
static HWND systemButtons[ARRAYSIZE(systemLinks)], logoffButton, shutdownButton;
enum { COMPUTER_LINK = 0, CONTROL_PANEL_LINK = 2, SEARCH_LINK = 5, RUN_LINK = 6, APPWIZ_LINK = 7 };
static HICON systemIcons[ARRAYSIZE(systemLinks)], settingsIcon;
static HBITMAP lunaAvatarFrame;
static SIZE sessionSizes[SPLS_PRESSED + 1];
static HBITMAP classicSessionImages[2];
static HDC classicSessionDC;
static int footerHeight = FOOTER_HEIGHT;
static int sessionWidth = 38, sessionHeight = 26;
static COLORREF placesText, groupColor, groupFrameColor;
static HWND hoveredAction;
static BOOL showSystemLinks = TRUE, settingsOpen, folderPage, hideUninstallers;
static WCHAR accountName[257], accountDisplayName[257];
static HBITMAP accountPicture;
static HWND folderCard, folderList, folderBack, folderClose;
static WCHAR folderCaption[MAX_PATH];
static int folderIcon = -1;
static BOOL folderEmpty;
enum { FOLDER_SLIDE_TIMER = 2, FOLDER_SLIDE_MS = 165, PAGE_LIST_TOP = 77, CARD_TITLE_PAD = 3, CARD_CONTENT_PAD = 4,
       CARD_INSET = 12, CARD_MARGIN = 14, CARD_MAX_WIDTH = 490 };
static DWORD folderSlideStarted;
static int folderSlideWidth, folderSlideFrom, folderSlideTo;
static BOOL folderSlideCloses;
static HBITMAP folderSlidePrevious;
static int folderSlidePreviousX;
static HHOOK keyboard, mouse;
static HANDLE inputThread, inputReady;
static DWORD inputThreadId;
static HWINEVENTHOOK foregroundHook, shellOrderHook;
static HWND passiveForeground;
static BOOL openingMenu;
static HIMAGELIST largeIcons, smallIcons;
static WCHAR settings[MAX_PATH];
enum { GRID, LIST, CATEGORY };
static int viewMode;
static BOOL pinsExpanded = TRUE;
static BOOL interceptedClick, interceptedEscape, winForwarded, contextMenuOpen;
static DWORD pendingWin;
static int menuWidth, menuHeight, tileWidth, iconSize, pinnedHeight, cornerRadius;
static HTHEME theme, explorerTheme, folderWindowTheme;
static HICON viewIcons[3], backIcon;
enum { FOLD_GLYPH_SIZE = 11 };
static WORD foldGlyph[2][FOLD_GLYPH_SIZE];
static BOOL foldGlyphAvailable[2];
static unsigned themeRevision;
static int accountHeight = XP_ACCOUNT_HEIGHT;
static HFONT menuFont, headingFont, folderFont, folderCaptionFont, accountFont;
static int cardFrameX, cardFrameY, cardCaptionHeight;
static SIZE cardCaptionButton;
static BOOL ownsMenuFont;
static void round_window(HWND hwnd, int radius);
static WCHAR roots[2][MAX_PATH];
static HANDLE watches[2] = {INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE};

/* Reuse one bitmap per paint target. No composition styles or Vista APIs are
   needed: each finished surface reaches the screen in a single BitBlt. */
typedef struct {
    HDC dc;
    HBITMAP bitmap, original;
    int width, height, saved;
} PaintBuffer;
static PaintBuffer windowBuffer, contentBuffer, actionBuffer, footerBuffer, folderBuffer;
static BOOL windowSurfaceValid;
static int windowSurfaceWidth, windowSurfaceHeight;
typedef struct {
    PaintBuffer buffer;
    BOOL valid;
    int fallback;
} PanelCache;
static PanelCache panelCache[3];

static void release_buffer(PaintBuffer *buffer)
{
    if (buffer->dc && buffer->original) SelectObject(buffer->dc, buffer->original);
    if (buffer->bitmap) DeleteObject(buffer->bitmap);
    if (buffer->dc) DeleteDC(buffer->dc);
    memset(buffer, 0, sizeof(*buffer));
}

static BOOL size_buffer(PaintBuffer *buffer, HDC target, int width, int height)
{
    if (buffer->saved || width <= 0 || height <= 0) return FALSE;
    if (buffer->dc && buffer->width == width && buffer->height == height) return TRUE;
    release_buffer(buffer);
    buffer->dc = CreateCompatibleDC(target);
    buffer->bitmap = buffer->dc ? CreateCompatibleBitmap(target, width, height) : NULL;
    buffer->original = buffer->bitmap ? SelectObject(buffer->dc, buffer->bitmap) : NULL;
    if (!buffer->original || buffer->original == HGDI_ERROR) {
        buffer->original = NULL;
        release_buffer(buffer);
        return FALSE;
    }
    buffer->width = width;
    buffer->height = height;
    return TRUE;
}

static HDC begin_buffer(PaintBuffer *buffer, HDC target, RECT bounds)
{
    int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    if (buffer->saved || width <= 0 || height <= 0) return target;
    /* Buttons have different sizes; keep the largest canvas instead of
       reallocating it for every adjacent button during a full repaint. */
    if ((!buffer->dc || buffer->width < width || buffer->height < height) &&
        !size_buffer(buffer, target, max(width, buffer->width), max(height, buffer->height)))
        return target;
    buffer->saved = SaveDC(buffer->dc);
    if (!buffer->saved) return target;
    SetViewportOrgEx(buffer->dc, -bounds.left, -bounds.top, NULL);
    IntersectClipRect(buffer->dc, bounds.left, bounds.top, bounds.right, bounds.bottom);
    return buffer->dc;
}

static BOOL end_buffer(PaintBuffer *buffer, HDC target, HDC painted, RECT bounds)
{
    if (painted == target) return TRUE;
    BOOL copied = BitBlt(target, bounds.left, bounds.top, bounds.right - bounds.left,
                         bounds.bottom - bounds.top, painted, bounds.left, bounds.top, SRCCOPY);
    RestoreDC(buffer->dc, buffer->saved);
    buffer->saved = 0;
    return copied;
}

static void clear_panel_cache(void)
{
    windowSurfaceValid = FALSE;
    for (size_t i = 0; i < ARRAYSIZE(panelCache); ++i) {
        release_buffer(&panelCache[i].buffer);
        panelCache[i].valid = FALSE;
    }
}

static int setting(const WCHAR *name, int fallback, int low, int high)
{
    int value = (int)GetPrivateProfileIntW(L"Layout", name, fallback, settings);
    return max(low, min(high, value));
}

static BOOL save_pin(const Item *item)
{
    return WritePrivateProfileStringW(L"PinnedItems", item->relative, item->pinned ? L"1" : L"0", settings);
}

static WCHAR group_letter(const WCHAR *name);
static int compare_items(const void *left, const void *right);

static int load_icon(const Item *item, const Item *cached, BOOL small)
{
    HIMAGELIST destination = small ? smallIcons : largeIcons;
    HICON icon = NULL;
    if (cached) {
        HIMAGELIST source = small ? cachedSmall : cachedLarge;
        int width, height;
        if (ImageList_GetIconSize(source, &width, &height) && width == (small ? 16 : iconSize))
            icon = ImageList_GetIcon(source, small ? cached->smallIcon : cached->icon, ILD_TRANSPARENT);
    }
    if (!icon) {
        SHFILEINFOW info;
        if (SHGetFileInfoW(item->path, 0, &info, sizeof(info),
                           SHGFI_ICON | (small ? SHGFI_SMALLICON : SHGFI_LARGEICON)))
            icon = info.hIcon;
    }
    int index = ImageList_AddIcon(destination, icon ? icon : LoadIconW(NULL, IDI_APPLICATION));
    if (icon) DestroyIcon(icon);
    return index;
}

static BOOL uninstall_name(const WCHAR *name)
{
    static const WCHAR *prefixes[] = {
        L"Uninstall", L"Uninstaller", L"Удалить", L"Деинсталляция", L"Деинсталлятор"
    };
    for (size_t i = 0; i < ARRAYSIZE(prefixes); ++i) {
        int length = lstrlenW(prefixes[i]);
        if (lstrlenW(name) >= length &&
            CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, name, length,
                           prefixes[i], length) == CSTR_EQUAL &&
            (!name[length] || wcschr(L" -_.(", name[length])))
            return TRUE;
    }
    return FALSE;
}

static BOOL uninstall_target(const WCHAR *target, const WCHAR *arguments)
{
    const WCHAR *base = wcsrchr(target, L'\\');
    base = base ? base + 1 : target;
    if (uninstall_name(base) || !lstrcmpiW(base, L"unwise.exe") ||
        !lstrcmpiW(base, L"uninst.exe") || !lstrcmpiW(base, L"unins.exe"))
        return TRUE;
    if (lstrlenW(base) == 12 && !_wcsnicmp(base, L"unins", 5) &&
        base[5] >= L'0' && base[5] <= L'9' && base[6] >= L'0' && base[6] <= L'9' &&
        base[7] >= L'0' && base[7] <= L'9' && !lstrcmpiW(base + 8, L".exe"))
        return TRUE;
    if (lstrcmpiW(base, L"msiexec.exe") && lstrcmpiW(base, L"msiexec")) return FALSE;
    WCHAR command[1032] = L"msiexec ";
    lstrcpynW(command + 8, arguments, ARRAYSIZE(command) - 8);
    int argc;
    WCHAR **argv = CommandLineToArgvW(command, &argc);
    if (!argv) return FALSE;
    BOOL uninstall = FALSE;
    for (int i = 1; i < argc; ++i) {
        const WCHAR *arg = argv[i];
        if (*arg != L'/' && *arg != L'-') continue;
        size_t length = wcscspn(arg, L"{");
        if ((length == 2 && !_wcsnicmp(arg + 1, L"x", 1)) ||
            (length == 10 && !_wcsnicmp(arg + 1, L"uninstall", 9))) {
            uninstall = TRUE;
            break;
        }
    }
    LocalFree(argv);
    return uninstall;
}

static IShellLinkW *load_shortcut(const Item *item)
{
    if (item->folder) return NULL;
    const WCHAR *extension = wcsrchr(item->path, L'.');
    if (!extension || lstrcmpiW(extension, L".lnk")) return NULL;
    IShellLinkW *link = NULL;
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IShellLinkW, (void **)&link))) return NULL;
    IPersistFile *file = NULL;
    HRESULT result = IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&file);
    if (SUCCEEDED(result)) {
        result = IPersistFile_Load(file, item->path, STGM_READ);
        IPersistFile_Release(file);
    }
    if (SUCCEEDED(result)) return link;
    IShellLinkW_Release(link);
    return NULL;
}

static BOOL shortcut_uninstalls(const Item *item)
{
    const WCHAR *extension = wcsrchr(item->path, L'.');
    if (item->folder || !extension || lstrcmpiW(extension, L".lnk")) return FALSE;
    if (uninstall_name(item->name)) return TRUE;
    IShellLinkW *link = load_shortcut(item);
    if (!link) return FALSE;
    WCHAR target[MAX_PATH] = L"", arguments[1024] = L"";
    IShellLinkW_GetPath(link, target, ARRAYSIZE(target), NULL, SLGP_RAWPATH);
    IShellLinkW_GetArguments(link, arguments, ARRAYSIZE(arguments));
    IShellLinkW_Release(link);
    return uninstall_target(target, arguments);
}

static BOOL show_item(const Item *item)
{
    return !hideUninstallers || !item->uninstaller;
}

static ULONGLONG file_time_value(FILETIME time)
{
    return ((ULONGLONG)time.dwHighDateTime << 32) | time.dwLowDateTime;
}

static void creation_stamp(const Item *item, WCHAR stamp[17])
{
    wsprintfW(stamp, L"%08lX%08lX", item->created.dwHighDateTime, item->created.dwLowDateTime);
}

static void update_recent(void)
{
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULONGLONG current = file_time_value(now);
    const ULONGLONG week = (ULONGLONG)7 * 24 * 60 * 60 * 10000000;
    for (size_t i = 0; i < count; ++i) {
        Item *item = &items[i];
        ULONGLONG created = file_time_value(item->created);
        item->recentOwn = FALSE;
        if (created && created <= current && current - created < week) {
            WCHAR stamp[17], used[17];
            creation_stamp(item, stamp);
            GetPrivateProfileStringW(L"RecentUsed", item->relative, L"", used, ARRAYSIZE(used), settings);
            item->recentOwn = lstrcmpW(stamp, used) != 0;
        }
        item->recent = item->recentOwn;
    }
    /* A new descendant also marks every containing group, including merged folders. */
    for (size_t i = 0; i < count; ++i) {
        if (!items[i].recentOwn || !show_item(&items[i])) continue;
        for (size_t j = 0; j < count; ++j) {
            if (!items[j].folder) continue;
            int length = lstrlenW(items[j].relative);
            if (lstrlenW(items[i].relative) > length && items[i].relative[length] == L'\\' &&
                !_wcsnicmp(items[i].relative, items[j].relative, length))
                items[j].recent = TRUE;
        }
    }
}

static void mark_used(Item *item)
{
    if (!item->recentOwn) return;
    WCHAR stamp[17];
    creation_stamp(item, stamp);
    if (WritePrivateProfileStringW(L"RecentUsed", item->relative, stamp, settings))
        update_recent();
}

static void add_item(const WCHAR *path, const WCHAR *relative, const WCHAR *filename,
                     BOOL folder, BOOL topLevel, FILETIME lastWrite, FILETIME created)
{
    const WCHAR *extension = wcsrchr(filename, L'.');
    if (!folder && (!extension || (_wcsicmp(extension, L".lnk") && _wcsicmp(extension, L".url") &&
                       _wcsicmp(extension, L".pif") && _wcsicmp(extension, L".appref-ms"))))
        return;

    int explicitPin = (int)GetPrivateProfileIntW(L"PinnedItems", relative, -1, settings);
    for (size_t i = 0; i < count; ++i) {
        Item *existing = &items[i];
        if (existing->folder != folder || lstrcmpiW(existing->relative, relative)) continue;
        if (explicitPin < 0)
            existing->pinned |= GetPrivateProfileIntW(L"Pinned", path, 0, settings) != 0;
        if (folder && CompareFileTime(&created, &existing->created) > 0)
            existing->created = created;
        return;
    }

    if (count == capacity) {
        size_t next = capacity ? capacity * 2 : 64;
        Item *grown = realloc(items, next * sizeof(*items));
        if (!grown) return;
        items = grown;
        capacity = next;
    }

    Item *item = &items[count++];
    lstrcpyW(item->path, path);
    lstrcpyW(item->relative, relative);
    item->folder = folder;
    item->topLevel = topLevel;
    if (folder)
        lstrcpyW(item->name, filename);
    else
        lstrcpynW(item->name, filename, (int)(extension - filename) + 1);
    item->pinned = explicitPin < 0 ? GetPrivateProfileIntW(L"Pinned", path, 0, settings) != 0 :
                                   explicitPin != 0;

    item->lastWrite = lastWrite;
    item->created = created;
    item->recentOwn = item->recent = FALSE;
    item->previewCount = 0;
    const Item *cached = cachedCount ? bsearch(item, cachedItems, cachedCount,
                                               sizeof(*cachedItems), compare_items) : NULL;
    if (cached && (cached->folder != folder || CompareFileTime(&lastWrite, &cached->lastWrite)))
        cached = NULL;
    item->uninstaller = cached ? cached->uninstaller : shortcut_uninstalls(item);
    item->icon = load_icon(item, cached, FALSE);
    item->smallIcon = load_icon(item, cached, TRUE);
}

static void scan_folder(const WCHAR *folder, const WCHAR *programs, const WCHAR *prefix)
{
    WCHAR pattern[MAX_PATH];
    if (lstrlenW(folder) + 2 >= MAX_PATH) return;
    wsprintfW(pattern, L"%s\\*", folder);
    WIN32_FIND_DATAW entry;
    HANDLE scan = FindFirstFileW(pattern, &entry);
    if (scan == INVALID_HANDLE_VALUE) return;

    do {
        if (!lstrcmpW(entry.cFileName, L".") || !lstrcmpW(entry.cFileName, L"..") ||
            (entry.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_REPARSE_POINT)))
            continue;
        if (lstrlenW(folder) + lstrlenW(entry.cFileName) + 1 >= MAX_PATH) continue;
        WCHAR path[MAX_PATH];
        wsprintfW(path, L"%s\\%s", folder, entry.cFileName);
        BOOL directory = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (directory && programs && !lstrcmpiW(path, programs)) {
            scan_folder(path, NULL, prefix);
        } else {
            WCHAR relative[MAX_PATH];
            if (*prefix)
                wsprintfW(relative, L"%s\\%s", prefix, entry.cFileName);
            else
                lstrcpyW(relative, entry.cFileName);
            add_item(path, relative, entry.cFileName, directory, !*prefix,
                     entry.ftLastWriteTime, entry.ftCreationTime);
            if (directory) scan_folder(path, NULL, relative);
        }
    } while (FindNextFileW(scan, &entry));

    FindClose(scan);
}

static int compare_items(const void *left, const void *right)
{
    const Item *a = left, *b = right;
    WCHAR aGroup = group_letter(a->name), bGroup = group_letter(b->name);
    if (aGroup != bGroup) {
        if (aGroup == L'#') return -1;
        if (bGroup == L'#') return 1;
        int order = CompareStringW(LOCALE_USER_DEFAULT, 0, &aGroup, 1, &bGroup, 1);
        return order == CSTR_EQUAL ? (int)aGroup - (int)bGroup : order - CSTR_EQUAL;
    }
    int order = CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, a->name, -1, b->name, -1);
    return order == CSTR_EQUAL ? lstrcmpiW(a->path, b->path) : order - CSTR_EQUAL;
}

static BOOL matches(const WCHAR *name, const WCHAR *query)
{
    int length = lstrlenW(query);
    for (int remaining = lstrlenW(name); remaining >= length; --remaining, ++name)
        if (!length || CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE,
                                      name, length, query, length) == CSTR_EQUAL)
            return TRUE;
    return FALSE;
}

static RECT client(HWND hwnd)
{
    RECT rect = {0};
    GetClientRect(hwnd, &rect);
    return rect;
}

static WCHAR openFolder[MAX_PATH];
static BOOL looseFolder;
static BOOL belongs_to_folder(const Item *item, const WCHAR *folder)
{
    const WCHAR *separator = wcsrchr(item->relative, L'\\');
    int length = lstrlenW(folder);
    return separator && separator - item->relative == length &&
           CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, item->relative, length,
                          folder, length) == CSTR_EQUAL;
}

static void show_folder(int index, int direction);
static void close_folder(void);

static void hide_menu(void)
{
    HWND captured = GetCapture();
    if (captured && (captured == content || captured == folderList))
        ReleaseCapture();
    passiveForeground = NULL;
    ShowWindow(window, SW_HIDE);
    close_folder();
}

static void launch(int index)
{
    if (index == (int)count) {
        show_folder(index, 1);
        return;
    }
    if (index < 0 || (size_t)index >= count) return;
    Item *item = &items[index];
    if (item->folder) {
        show_folder(index, 1);
        return;
    }
    hide_menu();
    if ((INT_PTR)ShellExecuteW(window, L"open", item->path, NULL, NULL, SW_SHOWNORMAL) <= 32)
        MessageBoxW(NULL, item->name, tr(L"Could not open shortcut", L"Не удалось открыть ярлык"), MB_ICONERROR);
    else
        mark_used(item);
}

static HRESULT create_folder_link(const WCHAR *source, const WCHAR *destination)
{
    IShellLinkW *link = NULL;
    HRESULT result = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                      &IID_IShellLinkW, (void **)&link);
    if (FAILED(result)) return result;
    result = IShellLinkW_SetPath(link, source);
    if (SUCCEEDED(result)) {
        IPersistFile *file = NULL;
        result = IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&file);
        if (SUCCEEDED(result)) {
            result = IPersistFile_Save(file, destination, TRUE);
            IPersistFile_Release(file);
        }
    }
    IShellLinkW_Release(link);
    return result;
}

static BOOL copy_shortcut_to_desktop(const Item *item)
{
    WCHAR desktop[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, SHGFP_TYPE_CURRENT, desktop)))
        return FALSE;
    const WCHAR *extension = item->folder ? L".lnk" : wcsrchr(item->path, L'.');
    if (!extension) return FALSE;

    WCHAR candidate[MAX_PATH];
    for (unsigned suffix = 1; suffix <= 9999; ++suffix) {
        WCHAR number[12] = L"";
        if (suffix > 1) wsprintfW(number, L" (%u)", suffix);
        if (lstrlenW(desktop) + 1 + lstrlenW(item->name) + lstrlenW(number) +
            lstrlenW(extension) >= MAX_PATH)
            return FALSE;
        wsprintfW(candidate, L"%s\\%s%s%s", desktop, item->name, number, extension);
        if (item->folder) {
            /* Reserve the name before saving so an existing Desktop shortcut is never overwritten. */
            HANDLE reserved = CreateFileW(candidate, GENERIC_WRITE, 0, NULL,
                                          CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
            if (reserved == INVALID_HANDLE_VALUE) {
                DWORD error = GetLastError();
                if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) continue;
                return FALSE;
            }
            CloseHandle(reserved);
            if (FAILED(create_folder_link(item->path, candidate))) {
                DeleteFileW(candidate);
                return FALSE;
            }
        } else if (!CopyFileW(item->path, candidate, TRUE)) {
            DWORD error = GetLastError();
            if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) continue;
            return FALSE;
        }
        SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, candidate, NULL);
        return TRUE;
    }
    return FALSE;
}

typedef struct {
    HWND owner;
    POINT origin;
    BOOL moving, imageVisible;
    Item item;
} ShortcutDrag;

static ShortcutDrag shortcutDrag;

static void stop_shortcut_drag_image(void)
{
    if (!shortcutDrag.imageVisible) return;
    ImageList_DragLeave(NULL);
    ImageList_EndDrag();
    shortcutDrag.imageVisible = FALSE;
}

static void show_shortcut_drag_image(POINT point)
{
    int icon = shortcutDrag.item.icon;
    if (icon < 0 || !ImageList_BeginDrag(largeIcons, icon, 0, 0)) return;
    if (ImageList_DragEnter(NULL, point.x + 10, point.y + 12))
        shortcutDrag.imageVisible = TRUE;
    else
        ImageList_EndDrag();
}

static void start_shortcut_drag(HWND hwnd, int index, LPARAM coordinates)
{
    if (index < 0 || (size_t)index >= count) return;
    stop_shortcut_drag_image();
    shortcutDrag.owner = hwnd;
    shortcutDrag.origin = (POINT){GET_X_LPARAM(coordinates), GET_Y_LPARAM(coordinates)};
    ClientToScreen(hwnd, &shortcutDrag.origin);
    shortcutDrag.moving = FALSE;
    shortcutDrag.item = items[index];
    SetCapture(hwnd);
    if (GetCapture() != hwnd) shortcutDrag.owner = NULL;
}

static BOOL update_shortcut_drag(HWND hwnd, LPARAM coordinates, POINT *point)
{
    if (shortcutDrag.owner != hwnd) return FALSE;
    *point = (POINT){GET_X_LPARAM(coordinates), GET_Y_LPARAM(coordinates)};
    ClientToScreen(hwnd, point);
    if (!shortcutDrag.moving &&
        (abs(point->x - shortcutDrag.origin.x) >= max(1, GetSystemMetrics(SM_CXDRAG)) ||
         abs(point->y - shortcutDrag.origin.y) >= max(1, GetSystemMetrics(SM_CYDRAG)))) {
        shortcutDrag.moving = TRUE;
        show_shortcut_drag_image(*point);
    } else if (shortcutDrag.imageVisible) {
        ImageList_DragMove(point->x + 10, point->y + 12);
    }
    return shortcutDrag.moving;
}

static BOOL finish_shortcut_drag(HWND hwnd, LPARAM coordinates)
{
    POINT point;
    if (!update_shortcut_drag(hwnd, coordinates, &point)) {
        if (shortcutDrag.owner == hwnd) shortcutDrag.owner = NULL;
        return FALSE;
    }
    stop_shortcut_drag_image();
    shortcutDrag.owner = NULL;
    if (GetCapture() == hwnd) ReleaseCapture();
    RECT menu;
    if (GetWindowRect(window, &menu) && !PtInRect(&menu, point)) {
        hide_menu();
        if (!copy_shortcut_to_desktop(&shortcutDrag.item))
            MessageBoxW(NULL, shortcutDrag.item.name, tr(L"Could not create Desktop shortcut", L"Не удалось создать ярлык на рабочем столе"), MB_ICONERROR);
    }
    return TRUE;
}

static void cancel_shortcut_drag(HWND hwnd)
{
    if (shortcutDrag.owner == hwnd) {
        shortcutDrag.owner = NULL;
        stop_shortcut_drag_image();
    }
}

enum { PINS_HEADER = -1, APPS_HEADER = -2, RESULTS_HEADER = -3, EMPTY_PINS = -4, EMPTY_RESULTS = -5 };

typedef enum { NO_PREVIEW, PLAIN_PREVIEW, FRAMED_PREVIEW } PreviewStyle;

typedef struct {
    RECT rect;
    int item;
    BOOL tile;
    PreviewStyle preview;
    WCHAR letter;
} Entry;

static Entry *entries;
static size_t entryCount, entryCapacity;
static BOOL pinOverflow;
static int contentHeight, scrollY, selected = -1, hovered = -1, pressedEntry = -1, wheelDelta;

static void add_entry(RECT rect, int item, BOOL tile, PreviewStyle preview, WCHAR letter)
{
    if (entryCount == entryCapacity) {
        size_t next = entryCapacity ? entryCapacity * 2 : 128;
        Entry *grown = realloc(entries, next * sizeof(*entries));
        if (!grown) return;
        entries = grown;
        entryCapacity = next;
    }
    entries[entryCount++] = (Entry){rect, item, tile, preview, letter};
}

typedef struct {
    int width, y, columns, column, rowHeight;
    BOOL tile;
    PreviewStyle preview;
} Flow;

static void finish_row(Flow *flow)
{
    if (flow->column) flow->y += flow->rowHeight;
    flow->column = 0;
}

static void add_band(Flow *flow, int item, int height, WCHAR letter)
{
    finish_row(flow);
    RECT band = {16, flow->y, flow->width - 16, flow->y + height};
    add_entry(band, item, FALSE, NO_PREVIEW, letter);
    flow->y += height;
}

static void add_shortcut(Flow *flow, size_t item)
{
    int usable = flow->width - 32;
    RECT rect = {
        16 + usable * flow->column / flow->columns,
        flow->y,
        16 + usable * (flow->column + 1) / flow->columns,
        flow->y + flow->rowHeight
    };
    add_entry(rect, (int)item, flow->tile, flow->preview, 0);
    if (++flow->column == flow->columns) finish_row(flow);
}

static int viewport_height(void)
{
    return max(1, client(content).bottom);
}

static void set_scroll(int y)
{
    scrollY = max(0, min(y, contentHeight - viewport_height()));
    SCROLLINFO info = {sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL,
                       0, max(0, contentHeight - 1), (UINT)viewport_height(), scrollY, 0};
    if (folderPage && folderCard && IsWindowVisible(folderCard))
        ShowScrollBar(content, SB_VERT, FALSE);
    else
        SetScrollInfo(content, SB_VERT, &info, TRUE);
    hovered = -1;
    BOOL showView = FALSE;
    for (size_t i = 0; i < entryCount; ++i) {
        if (entries[i].item != APPS_HEADER) continue;
        RECT rect = entries[i].rect;
        if (rect.top >= scrollY && rect.bottom <= scrollY + viewport_height()) {
            MoveWindow(view, rect.right - 112, rect.top - scrollY + 3, 112, 24, TRUE);
            showView = TRUE;
        }
        break;
    }
    ShowWindow(view, showView && !IsWindowVisible(folderCard) ? SW_SHOWNA : SW_HIDE);
    BOOL showPins = FALSE;
    for (size_t i = 0; i < entryCount; ++i) {
        if (entries[i].item != PINS_HEADER) continue;
        RECT rect = entries[i].rect;
        if (pinOverflow && rect.top >= scrollY && rect.bottom <= scrollY + viewport_height()) {
            MoveWindow(pinsToggle, rect.right - 91, rect.top - scrollY + 3, 91, 24, TRUE);
            showPins = TRUE;
        }
        break;
    }
    ShowWindow(pinsToggle, showPins && !IsWindowVisible(folderCard) ? SW_SHOWNA : SW_HIDE);
    InvalidateRect(content, NULL, FALSE);
}

static WCHAR group_letter(const WCHAR *name)
{
    WORD type = 0;
    if (!GetStringTypeW(CT_CTYPE1, name, 1, &type) || !(type & C1_ALPHA)) return L'#';
    WCHAR letter = name[0];
    CharUpperBuffW(&letter, 1);
    return letter;
}

static void refresh(BOOL fromTop)
{
    if (!content) return;
    WCHAR query[MAX_PATH];
    GetWindowTextW(search, query, MAX_PATH);
    BOOL searching = query[0] != 0;
    const int width = max(64, client(content).right);
    const int columns = max(1, (width - 32) / tileWidth);
    Flow flow = {width, 5, columns, 0, iconSize + 39, TRUE, PLAIN_PREVIEW};
    entryCount = 0;
    selected = -1;
    pressedEntry = -1;

    pinOverflow = FALSE;
    if (!searching) {
        add_band(&flow, PINS_HEADER, 30, 0);
        const int pinnedStart = flow.y;
        int pinCount = 0;
        for (size_t i = 0; i < count; ++i) {
            if (!items[i].pinned || !show_item(&items[i])) continue;
            if (++pinCount <= columns * 2 || pinsExpanded) add_shortcut(&flow, i);
        }
        pinOverflow = pinCount > columns * 2;
        if (!pinCount) add_band(&flow, EMPTY_PINS, 38, 0);
        finish_row(&flow);
        if (pinCount && pinsExpanded)
            flow.y = max(flow.y, pinnedStart + pinnedHeight);
        flow.y += 12;
    }

    add_band(&flow, searching ? RESULTS_HEADER : APPS_HEADER, 30, 0);
    flow.tile = !searching && viewMode != LIST;
    flow.preview = !searching && viewMode == CATEGORY ? FRAMED_PREVIEW : NO_PREVIEW;
    flow.columns = flow.tile ? columns : 1;
    flow.rowHeight = flow.preview == FRAMED_PREVIEW ? max(32, iconSize) + 45 :
                     flow.tile ? iconSize + 39 : 28;

    WCHAR currentLetter = 0;
    size_t firstResult = entryCount;
    BOOL looseShortcuts = FALSE;
    for (size_t i = 0; i < count; ++i) {
        if (searching ? items[i].pinned : !items[i].topLevel) continue;
        if (!show_item(&items[i]) || !matches(items[i].name, query)) continue;
        if (!searching && viewMode == CATEGORY && !items[i].folder) {
            looseShortcuts = TRUE;
            continue;
        }
        if (!searching && viewMode != CATEGORY) {
            WCHAR letter = group_letter(items[i].name);
            if (letter != currentLetter) {
                if (currentLetter) {
                    finish_row(&flow);
                    flow.y += 8;
                }
                add_band(&flow, 0, 25, letter);
                currentLetter = letter;
            }
        }
        if (!flow.tile) flow.rowHeight = items[i].recent ? 44 : 28;
        add_shortcut(&flow, i);
        if (selected < 0) selected = (int)entryCount - 1;
    }
    if (looseShortcuts) add_shortcut(&flow, count);
    if (selected < 0 && entryCount > firstResult) selected = (int)firstResult;
    if (entryCount == firstResult) add_band(&flow, EMPTY_RESULTS, 36, 0);
    finish_row(&flow);
    contentHeight = flow.y + 8;
    set_scroll(fromTop ? 0 : scrollY);
}

static BOOL sidebar_visible(void)
{
    return showSystemLinks && enabledSystemLinks;
}

static int footer_link_slot(int link)
{
    switch (link) {
    case SEARCH_LINK: return 0;
    case CONTROL_PANEL_LINK: return 1;
    case COMPUTER_LINK: return 2;
    case RUN_LINK: return 3;
    default: return -1;
    }
}

static RECT menu_band(int part)
{
    RECT rect = client(window);
    if (part == SPP_LOGOFF)
        rect.top = rect.bottom - footerHeight;
    else {
        rect.top = accountHeight;
        rect.bottom -= footerHeight;
    }
    return rect;
}

static RECT program_bounds(void)
{
    RECT rect = menu_band(SPP_PLACESLIST);
    rect.top += SEARCH_BAR_HEIGHT;
    if (sidebar_visible()) rect.left = SIDEBAR_WIDTH;
    return rect;
}

static RECT panel_content(int part, RECT bounds)
{
    RECT inside = bounds;
    if (!theme) {
        InflateRect(&inside, -CLASSIC_EDGE, -CLASSIC_EDGE);
    } else {
        int border = max(1, GetSystemMetrics(SM_CXBORDER));
        if (part != SPP_PROGLIST || !sidebar_visible()) inside.left += border;
        inside.right -= border;
    }
    inside.left = max(bounds.left, min(inside.left, bounds.right - 1));
    inside.top = max(bounds.top, min(inside.top, bounds.bottom - 1));
    inside.right = max(inside.left + 1, min(inside.right, bounds.right));
    inside.bottom = max(inside.top + 1, min(inside.bottom, bounds.bottom));
    return inside;
}

static void layout(void)
{
    windowSurfaceValid = FALSE;
    RECT rect = client(window);
    int width = rect.right, height = rect.bottom;
    int contentTop = accountHeight + SEARCH_BAR_HEIGHT;
    BOOL sidebar = sidebar_visible();
    int available = height - contentTop - footerHeight - 20;
    int visibleLinks = 0;
    for (size_t i = 0; i < ARRAYSIZE(systemButtons); ++i)
        if (enabledSystemLinks & (1u << i)) ++visibleLinks;
    int linkStep = max(17, min(29, available / max(1, visibleLinks)));
    int linkGap = linkStep >= 26 ? 10 : 4;
    int searchLeft = systemIcons[SEARCH_LINK] ? 43 : 15;
    MoveWindow(search, searchLeft, accountHeight + 12, max(1, width - searchLeft - 15), 22, TRUE);
    RECT programs = panel_content(SPP_PROGLIST, program_bounds());
    MoveWindow(content, programs.left, programs.top, programs.right - programs.left,
               programs.bottom - programs.top, TRUE);
    RECT places = panel_content(SPP_PLACESLIST, menu_band(SPP_PLACESLIST));
    int linkLeft = max(8, places.left + 4);
    int row = 0;
    BOOL showGap = (enabledSystemLinks & 3u) && (enabledSystemLinks & ~3u);
    for (size_t i = 0; i < ARRAYSIZE(systemButtons); ++i) {
        HWND button = systemButtons[i];
        int slot = sidebar ? -1 : footer_link_slot((int)i);
        BOOL visible = sidebar && (enabledSystemLinks & (1u << i));
        if (slot >= 0) {
            MoveWindow(button, 111 + slot * 32, height - (footerHeight + 26) / 2, 29, 26, TRUE);
        } else if (visible) {
            MoveWindow(button, linkLeft, contentTop + 10 + row * linkStep +
                       (i >= 2 && showGap ? linkGap : 0),
                       SIDEBAR_WIDTH - linkLeft - 8, linkStep - 1, TRUE);
            ++row;
        }
        ShowWindow(button, visible || slot >= 0 ? SW_SHOWNA : SW_HIDE);
    }
    MoveWindow(options, 13, height - (footerHeight + 26) / 2, 89, 26, TRUE);
    int sessionTop = height - (footerHeight + sessionHeight) / 2;
    int linkRight = sidebar ? 102 : 236;
    int buttonWidth = min(sessionWidth, max(38, (width - linkRight - 23) / 2));
    int shutdownLeft = width - 15 - buttonWidth;
    MoveWindow(logoffButton, shutdownLeft - 8 - buttonWidth, sessionTop,
               buttonWidth, sessionHeight, TRUE);
    MoveWindow(shutdownButton, shutdownLeft, sessionTop, buttonWidth, sessionHeight, TRUE);
    round_window(window, theme ? cornerRadius : 0);
    refresh(FALSE);
    if (folderCard && IsWindowVisible(folderCard)) show_folder(-1, 0);
}

static BOOL draw_theme(HTHEME handle, HDC dc, int part, int state, const RECT *rect)
{
    return handle && IsThemePartDefined(handle, part, state) &&
           SUCCEEDED(DrawThemeBackground(handle, dc, part, state, rect, NULL));
}

static BOOL draw_panel_surface(HDC dc, RECT target, int part, int fallback)
{
    /* StartPanel contains Explorer's frames and accent strips. Only its content
       is a reusable background for our search, sidebar and program widgets. */
    RECT source = {0};
    if (FAILED(GetThemeRect(theme, part, 0, TMT_DEFAULTPANESIZE, &source))) {
        SIZE size = {0};
        GetThemePartSize(theme, dc, part, 0, NULL, TS_TRUE, &size);
        source.right = max(64, size.cx);
        source.bottom = max(64, size.cy);
    }
    OffsetRect(&source, -source.left, -source.top);
    MARGINS sizing = {0};
    GetThemeMargins(theme, dc, part, 0, TMT_SIZINGMARGINS, NULL, &sizing);
    RECT interior = source;
    if (FAILED(GetThemeBackgroundContentRect(theme, dc, part, 0, &source, &interior))) {
        interior.left += max(0, sizing.cxLeftWidth);
        interior.right -= max(0, sizing.cxRightWidth);
        interior.top += max(0, sizing.cyTopHeight);
        interior.bottom -= max(0, sizing.cyBottomHeight);
    }
    int borderX = max(1, GetSystemMetrics(SM_CXBORDER));
    int borderY = max(1, GetSystemMetrics(SM_CYBORDER));
    if (interior.left < source.left) interior.left = source.left + max(borderX, sizing.cxLeftWidth);
    if (interior.right > source.right) interior.right = source.right - max(borderX, sizing.cxRightWidth);
    if (interior.top < source.top) interior.top = source.top + max(borderY, sizing.cyTopHeight);
    if (interior.bottom > source.bottom) interior.bottom = source.bottom - max(borderY, sizing.cyBottomHeight);
    interior.left = max(source.left + borderX, interior.left);
    interior.right = min(source.right - borderX, interior.right);
    interior.top = max(source.top + borderY, interior.top);
    interior.bottom = min(source.bottom - borderY, interior.bottom);
    if (interior.right <= interior.left || interior.bottom <= interior.top) return FALSE;

    int width = target.right - target.left, height = target.bottom - target.top;
    if (width <= 0 || height <= 0) return FALSE;
    int sizingType = ST_STRETCH;
    GetThemeEnumValue(theme, part, 0, TMT_SIZINGTYPE, &sizingType);
    if (sizingType == ST_TILE) {
        /* Let UxTheme tile at its native scale; extend the canvas by its padding. */
        source.right = width + interior.left + source.right - interior.right;
        source.bottom = height + interior.top + source.bottom - interior.bottom;
        interior.right = interior.left + width;
        interior.bottom = interior.top + height;
    }
    if (source.right <= 0 || source.bottom <= 0 || source.right > 4096 || source.bottom > 4096)
        return FALSE;
    HDC buffer = CreateCompatibleDC(dc);
    HBITMAP image = buffer ? CreateCompatibleBitmap(dc, source.right, source.bottom) : NULL;
    HBITMAP previous = image ? SelectObject(buffer, image) : NULL;
    BOOL painted = FALSE;
    if (previous) {
        FillRect(buffer, &source, GetSysColorBrush(fallback));
        if (draw_theme(theme, buffer, part, 0, &source)) {
            int stretch = SetStretchBltMode(dc, COLORONCOLOR);
            painted = StretchBlt(dc, target.left, target.top, width, height, buffer,
                                 interior.left, interior.top, interior.right - interior.left,
                                 interior.bottom - interior.top, SRCCOPY);
            if (stretch) SetStretchBltMode(dc, stretch);
        }
        SelectObject(buffer, previous);
    }
    if (image) DeleteObject(image);
    if (buffer) DeleteDC(buffer);
    return painted;
}

static void render_panel(HDC dc, RECT rect, int part, int fallback)
{
    FillRect(dc, &rect, GetSysColorBrush(fallback));
    if (theme && (part == SPP_PROGLIST || part == SPP_PLACESLIST)) {
        draw_panel_surface(dc, rect, part, fallback);
    } else {
        draw_theme(theme, dc, part, 0, &rect);
    }
}

/* Full panel coordinates are preserved when copying cached backgrounds into
   child buttons, so gradients and tiled themes still meet at their seams. */
static void draw_panel(HDC dc, RECT rect, int part, int fallback)
{
    int slot = part == SPP_PROGLIST ? 0 : part == SPP_PLACESLIST ? 1 :
               part == SPP_LOGOFF ? 2 : -1;
    int width = rect.right - rect.left, height = rect.bottom - rect.top;
    if (slot >= 0 && width > 0 && height > 0 && width <= 2048 && height <= 2048) {
        PanelCache *cache = &panelCache[slot];
        if (cache->buffer.width != width || cache->buffer.height != height ||
            cache->fallback != fallback) cache->valid = FALSE;
        if (size_buffer(&cache->buffer, dc, width, height)) {
            if (!cache->valid) {
                RECT surface = {0, 0, width, height};
                render_panel(cache->buffer.dc, surface, part, fallback);
                cache->fallback = fallback;
                cache->valid = TRUE;
            }
            if (BitBlt(dc, rect.left, rect.top, width, height,
                       cache->buffer.dc, 0, 0, SRCCOPY)) return;
        }
    }
    render_panel(dc, rect, part, fallback);
}

static void paint_body_frame(HDC dc, RECT body)
{
    if (!theme) return;
    int width = body.right - body.left, height = body.bottom - body.top;
    if (width <= 0 || height <= 0) return;
    int border = min(width, max(1, GetSystemMetrics(SM_CXBORDER)));
    HDC buffer = CreateCompatibleDC(dc);
    HBITMAP image = buffer ? CreateCompatibleBitmap(dc, width, height) : NULL;
    HBITMAP previous = image ? SelectObject(buffer, image) : NULL;
    if (previous) {
        RECT source = {0, 0, width, height};
        for (int side = 0; side < 2; ++side) {
            FillRect(buffer, &source, GetSysColorBrush(COLOR_3DSHADOW));
            /* Render the complete nine-slice first: a thin destination clip can
               make UxTheme omit its stretched edge while keeping its corners. */
            draw_theme(theme, buffer, side ? SPP_PLACESLIST : SPP_PROGLIST, 0, &source);
            int x = side ? width - border : 0;
            BitBlt(dc, body.left + x, body.top, border, height, buffer, x, 0, SRCCOPY);
        }
        SelectObject(buffer, previous);
    }
    if (image) DeleteObject(image);
    if (buffer) DeleteDC(buffer);
}

static void paint_header_separator(HDC dc, RECT body)
{
    if (!theme) return;
    MARGINS left = {0}, right = {0};
    if (FAILED(GetThemeMargins(theme, dc, SPP_PROGLIST, 0, TMT_SIZINGMARGINS, NULL, &left)) ||
        FAILED(GetThemeMargins(theme, dc, SPP_PLACESLIST, 0, TMT_SIZINGMARGINS, NULL, &right)))
        return;
    int band = left.cyTopHeight;
    /* A matching thin top slice is the native shared separator below UserPane.
       Taller slices contain panel decoration rather than a header accent. */
    if (band <= 0 || band != right.cyTopHeight ||
        band > GetSystemMetrics(SM_CYEDGE) + GetSystemMetrics(SM_CYBORDER))
        return;
    int width = body.right - body.left, height = body.bottom - body.top;
    if (width < 2 || height < band) return;
    int join = width / 2;
    RECT nativeLeft, nativeRight;
    if (SUCCEEDED(GetThemeRect(theme, SPP_PROGLIST, 0, TMT_DEFAULTPANESIZE, &nativeLeft)) &&
        SUCCEEDED(GetThemeRect(theme, SPP_PLACESLIST, 0, TMT_DEFAULTPANESIZE, &nativeRight))) {
        int first = nativeLeft.right - nativeLeft.left;
        int second = nativeRight.right - nativeRight.left;
        if (first > 0 && second > 0) join = MulDiv(width, first, first + second);
    }
    join = max(1, min(width - 1, join));
    HDC buffer = CreateCompatibleDC(dc);
    HBITMAP image = buffer ? CreateCompatibleBitmap(dc, width, height) : NULL;
    HBITMAP previous = image ? SelectObject(buffer, image) : NULL;
    if (previous) {
        RECT first = {0, 0, join, height}, second = {join, 0, width, height};
        RECT background = {0, 0, width, height};
        FillRect(buffer, &background, GetSysColorBrush(COLOR_BTNFACE));
        if (draw_theme(theme, buffer, SPP_PROGLIST, 0, &first) &&
            draw_theme(theme, buffer, SPP_PLACESLIST, 0, &second)) {
            int shared = 0;
            while (shared < band) {
                COLORREF a = GetPixel(buffer, join - 1, shared);
                COLORREF b = GetPixel(buffer, join, shared);
                /* A shared header accent meets at the native column seam.
                   Unrelated panel edges (e.g. Royale) must stay with their panels. */
                if (a == CLR_INVALID || b == CLR_INVALID ||
                    abs((int)GetRValue(a) - (int)GetRValue(b)) > 16 ||
                    abs((int)GetGValue(a) - (int)GetGValue(b)) > 16 ||
                    abs((int)GetBValue(a) - (int)GetBValue(b)) > 16)
                    break;
                ++shared;
            }
            if (shared)
                BitBlt(dc, body.left, body.top, width, shared, buffer, 0, 0, SRCCOPY);
        }
        SelectObject(buffer, previous);
    }
    if (image) DeleteObject(image);
    if (buffer) DeleteDC(buffer);
}

static COLORREF panel_text(int part, int fallback)
{
    COLORREF color;
    return theme && SUCCEEDED(GetThemeColor(theme, part, 0, TMT_TEXTCOLOR, &color)) ?
           color : GetSysColor(fallback);
}

static RECT entry_rect(const Entry *entry)
{
    RECT rect = entry->rect;
    OffsetRect(&rect, 0, -scrollY);
    return rect;
}

static void invalidate_entry(int index)
{
    if (index < 0 || (size_t)index >= entryCount) return;
    RECT rect = entry_rect(&entries[index]);
    InvalidateRect(content, &rect, FALSE);
}

static BOOL is_shortcut(const Entry *entry)
{
    return !entry->letter && entry->item >= 0;
}

static COLORREF mix_colors(COLORREF first, COLORREF second, int percent)
{
    return RGB((GetRValue(first) * (100 - percent) + GetRValue(second) * percent) / 100,
               (GetGValue(first) * (100 - percent) + GetGValue(second) * percent) / 100,
               (GetBValue(first) * (100 - percent) + GetBValue(second) * percent) / 100);
}

static void paint_program_frame(HDC dc, RECT programs)
{
    draw_panel(dc, programs, SPP_PROGLIST, COLOR_WINDOW);
    if (!theme) DrawEdge(dc, &programs, EDGE_SUNKEN, BF_RECT);
}

static COLORREF theme_sample(int part, int fallback)
{
    COLORREF color = GetSysColor(fallback);
    if (!theme) return color;
    HDC screen = GetDC(window);
    if (!screen) return color;
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP image = dc ? CreateCompatibleBitmap(screen, 64, 48) : NULL;
    HBITMAP old = image ? SelectObject(dc, image) : NULL;
    if (old) {
        draw_panel(dc, (RECT){0, 0, 64, 48}, part, fallback);
        COLORREF sample = GetPixel(dc, 32, 24);
        if (sample != CLR_INVALID) color = sample;
        SelectObject(dc, old);
    }
    if (image) DeleteObject(image);
    if (dc) DeleteDC(dc);
    ReleaseDC(window, screen);
    return color;
}

static void fill_color(HDC dc, const RECT *rect, COLORREF color)
{
    COLORREF previous = SetDCBrushColor(dc, color);
    FillRect(dc, rect, GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, previous);
}

static void round_window(HWND hwnd, int radius)
{
    RECT bounds = client(hwnd);
    if (bounds.right <= 0 || bounds.bottom <= 0) return;
    typedef struct { int radius, width, height; unsigned revision; BOOL applied; } RegionSize;
    static RegionSize menuRegion;
    RegionSize *size = &menuRegion;
    if (size->applied && size->radius == radius && size->revision == themeRevision &&
        size->width == bounds.right && size->height == bounds.bottom)
        return;

    HRGN region = radius ? CreateRoundRectRgn(0, 0, bounds.right + 1, bounds.bottom + 1,
                                              radius * 2, radius * 2) : NULL;
    if (radius && !region) return;

    /* Only the menu's top edge uses the theme mask. The footer stays square. */
    if (region) {
        if (theme && IsThemeBackgroundPartiallyTransparent(theme, SPP_USERPANE, 0)) {
            HRGN native = NULL;
            RECT header = {0, 0, bounds.right, accountHeight};
            HDC dc = GetDC(hwnd);
            if (dc && SUCCEEDED(GetThemeBackgroundRegion(theme, dc, SPP_USERPANE, 0, &header, &native)) &&
                native) {
                DeleteObject(region);
                region = native;
            }
            if (dc) ReleaseDC(hwnd, dc);
        }
        HRGN lower = CreateRectRgn(0, radius, bounds.right, bounds.bottom);
        if (!lower) {
            DeleteObject(region);
            return;
        }
        int shape = CombineRgn(region, region, lower, RGN_OR);
        DeleteObject(lower);
        if (shape == ERROR) {
            DeleteObject(region);
            return;
        }
    }

    *size = (RegionSize){radius, bounds.right, bounds.bottom, themeRevision, TRUE};
    if (!SetWindowRgn(hwnd, region, TRUE)) {
        size->applied = FALSE;
        if (region) DeleteObject(region);
    }
}

static void paint_tile_title(HDC dc, const WCHAR *name, RECT rect)
{
    const UINT flags = DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX;
    TEXTMETRICW metrics;
    int width = rect.right - rect.left;
    if (width <= 0 || !GetTextMetricsW(dc, &metrics)) return;
    int lineHeight = metrics.tmHeight;
    if (rect.bottom - rect.top < lineHeight) return;

    int length = lstrlenW(name), fit = 0;
    SIZE measured;
    if (rect.bottom - rect.top < lineHeight * 2 ||
        !GetTextExtentExPointW(dc, name, length, width, &fit, NULL, &measured) ||
        fit >= length || fit <= 0) {
        rect.bottom = rect.top + lineHeight;
        DrawTextW(dc, name, length, &rect, flags);
        return;
    }

    int first = fit;
    while (first > 0 && name[first] != L' ') --first;
    if (!first) first = fit;
    /* Leave a surrogate pair on the same line when a very long word must break. */
    if (first > 0 && name[first - 1] >= 0xd800 && name[first - 1] <= 0xdbff) --first;
    if (!first) {
        rect.bottom = rect.top + lineHeight;
        DrawTextW(dc, name, length, &rect, flags);
        return;
    }
    int next = first;
    while (name[next] == L' ') ++next;
    RECT firstRow = rect;
    firstRow.bottom = firstRow.top + lineHeight;
    DrawTextW(dc, name, first, &firstRow, flags);
    rect.top = firstRow.bottom;
    rect.bottom = rect.top + lineHeight;
    DrawTextW(dc, name + next, -1, &rect, flags);
}

static double color_luminance(COLORREF color)
{
    double channels[] = {GetRValue(color) / 255.0, GetGValue(color) / 255.0,
                         GetBValue(color) / 255.0};
    for (size_t i = 0; i < ARRAYSIZE(channels); ++i)
        channels[i] = channels[i] <= 0.04045 ? channels[i] / 12.92 :
                      pow((channels[i] + 0.055) / 1.055, 2.4);
    return channels[0] * 0.2126 + channels[1] * 0.7152 + channels[2] * 0.0722;
}

static COLORREF recent_label_color(COLORREF background)
{
    const COLORREF greens[] = {RGB(0, 96, 64), RGB(128, 240, 176)};
    double base = color_luminance(background);
    for (size_t i = 0; i < ARRAYSIZE(greens); ++i) {
        double ink = color_luminance(greens[i]);
        double ratio = (max(base, ink) + 0.05) / (min(base, ink) + 0.05);
        if (ratio >= 4.5) return greens[i];
    }
    return base > 0.179 ? RGB(0, 0, 0) : RGB(255, 255, 255);
}

static COLORREF readable_text(HDC dc, RECT rect, COLORREF preferred, BOOL centered)
{
    int x = centered ? (rect.left + rect.right) / 2 : rect.left;
    COLORREF background = GetPixel(dc, x, max(0, rect.top));
    if (background == CLR_INVALID) return preferred;
    double base = color_luminance(background), ink = color_luminance(preferred);
    if ((max(base, ink) + 0.05) / (min(base, ink) + 0.05) >= 4.5) return preferred;
    return base > 0.179 ? RGB(0, 0, 0) : RGB(255, 255, 255);
}

static void paint_recent_label(HDC dc, RECT rect, BOOL centered, BOOL highlighted)
{
    HIGHCONTRASTW contrast = {sizeof(contrast), 0, NULL};
    BOOL highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
                        (contrast.dwFlags & HCF_HIGHCONTRASTON);
    int x = centered ? (rect.left + rect.right) / 2 : rect.left;
    COLORREF background = GetPixel(dc, x, max(0, rect.top));
    if (background == CLR_INVALID) background = GetSysColor(COLOR_WINDOW);
    COLORREF previous = SetTextColor(dc, highlighted ? GetSysColor(COLOR_HIGHLIGHTTEXT) :
                                    highContrast ? GetSysColor(COLOR_WINDOWTEXT) :
                                    recent_label_color(background));
    DrawTextW(dc, tr(L"New", L"Новое"), -1, &rect,
              DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS | (centered ? DT_CENTER : 0));
    SetTextColor(dc, previous);
}

static BOOL loose_recent(void)
{
    for (size_t i = 0; i < count; ++i)
        if (items[i].topLevel && !items[i].folder && show_item(&items[i]) && items[i].recent)
            return TRUE;
    return FALSE;
}

static void paint_entry(HDC dc, int index, RECT rect)
{
    const Entry *entry = &entries[index];
    COLORREF text = panel_text(SPP_PROGLIST, COLOR_WINDOWTEXT);
    SetTextColor(dc, readable_text(dc, rect, text, FALSE));
    if (entry->letter) {
        WCHAR label[] = {entry->letter, 0};
        InflateRect(&rect, 0, -2);
        fill_color(dc, &rect, groupColor);
        SetTextColor(dc, readable_text(dc, rect, text, FALSE));
        rect.left += 8;
        DrawTextW(dc, label, -1, &rect, DT_SINGLELINE | DT_VCENTER);
        return;
    }

    if (!is_shortcut(entry)) {
        const WCHAR *label;
        switch (entry->item) {
        case PINS_HEADER: label = tr(L"Pinned", L"Закреплённые"); break;
        case APPS_HEADER: label = tr(L"All programs", L"Все программы"); break;
        case RESULTS_HEADER: label = tr(L"Search results", L"Результаты поиска"); break;
        case EMPTY_PINS: label = tr(L"Right-click a shortcut to pin it here.", L"Закрепите ярлык через контекстное меню."); break;
        default: label = tr(L"No shortcuts found.", L"Ярлыки не найдены."); break;
        }
        if (entry->item <= EMPTY_PINS)
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        HFONT previous = NULL;
        if (entry->item > EMPTY_PINS && headingFont)
            previous = SelectObject(dc, headingFont);
        DrawTextW(dc, label, -1, &rect, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (previous) SelectObject(dc, previous);
        return;
    }

    BOOL focused = GetFocus() == content && selected == index;
    if (hovered == index || focused) {
        FillRect(dc, &rect, GetSysColorBrush(COLOR_HIGHLIGHT));
        SetTextColor(dc, GetSysColor(COLOR_HIGHLIGHTTEXT));
    }

    const Item *item = (size_t)entry->item < count ? &items[entry->item] : NULL;
    const WCHAR *name = item ? item->name : tr(L"Other shortcuts", L"Другие ярлыки");
    BOOL recent = item ? item->recent : loose_recent();
    BOOL highlighted = hovered == index || focused;
    if (entry->tile) {
        int center = (rect.left + rect.right) / 2;
        int iconTop = rect.top + 4;
        int titleOffset = iconSize + 7;
        int shown = !item ? loosePreviewCount :
                    entry->preview != NO_PREVIEW ? item->previewCount : 0;
        const int *icons = item ? item->preview : loosePreview;
        if (entry->preview == FRAMED_PREVIEW) {
            int side = max(32, iconSize) + 8;
            RECT frame = {center - side / 2, rect.top + 2, center - side / 2 + side,
                          rect.top + 2 + side};
            COLORREF accent = groupFrameColor;
            if (hovered == index || focused)
                accent = mix_colors(accent, GetSysColor(COLOR_HIGHLIGHTTEXT), 45);
            fill_color(dc, &frame, groupColor);
            COLORREF previous = SetDCBrushColor(dc, accent);
            FrameRect(dc, &frame, GetStockObject(DC_BRUSH));
            SetDCBrushColor(dc, previous);
            iconTop = frame.top + (side - (shown ? 32 : iconSize)) / 2;
            titleOffset = side + 5;
        }
        for (int i = 0; i < shown; ++i)
            ImageList_Draw(smallIcons, icons[i], dc, center - (shown == 1 ? 8 : 16) + (i % 2) * 16,
                           iconTop + (shown < 3 ? 8 : (i / 2) * 16), ILD_TRANSPARENT);
        if (!shown && item)
            ImageList_Draw(largeIcons, item->icon, dc, center - iconSize / 2, iconTop, ILD_TRANSPARENT);
        rect.top += titleOffset;
        rect.left += 3;
        rect.right -= 3;
        if (!highlighted) SetTextColor(dc, readable_text(dc, rect, text, TRUE));
        RECT title = rect;
        TEXTMETRICW metrics;
        GetTextMetricsW(dc, &metrics);
        if (recent) title.bottom = title.top + metrics.tmHeight;
        paint_tile_title(dc, name, title);
        if (recent) {
            rect.top = title.bottom;
            paint_recent_label(dc, rect, TRUE, highlighted);
        }
    } else {
        ImageList_Draw(smallIcons, item->smallIcon, dc, rect.left + 7,
                       (rect.top + rect.bottom - 16) / 2, ILD_TRANSPARENT);
        rect.left += 31;
        rect.right -= 6;
        if (!highlighted) SetTextColor(dc, readable_text(dc, rect, text, FALSE));
        RECT title = rect;
        if (recent) {
            title.top += 4;
            title.bottom = (rect.top + rect.bottom) / 2;
            rect.top = title.bottom;
            paint_recent_label(dc, rect, FALSE, highlighted);
        }
        DrawTextW(dc, name, -1, &title, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
}

static RECT program_background(HWND hwnd)
{
    RECT background = program_bounds();
    MapWindowPoints(window, hwnd, (POINT *)&background, 2);
    return background;
}

static void paint_content(HWND hwnd)
{
    PAINTSTRUCT paint;
    HDC dc = BeginPaint(hwnd, &paint);
    RECT rect = client(hwnd);
    if (folderCard && IsWindowVisible(folderCard)) {
        RECT card;
        if (GetWindowRect(folderCard, &card)) {
            MapWindowPoints(NULL, hwnd, (POINT *)&card, 2);
            ExcludeClipRect(dc, card.left, card.top, card.right, card.bottom);
        }
    }
    if (folderSlidePrevious) {
        HDC previous = CreateCompatibleDC(dc);
        if (previous) {
            HBITMAP old = SelectObject(previous, folderSlidePrevious);
            if (old) {
                BOOL painted = BitBlt(dc, folderSlidePreviousX, 0, rect.right, rect.bottom,
                                      previous, 0, 0, SRCCOPY);
                SelectObject(previous, old);
                DeleteDC(previous);
                if (painted) {
                    EndPaint(hwnd, &paint);
                    return;
                }
            } else {
                DeleteDC(previous);
            }
        }
    }
    HDC target = begin_buffer(&contentBuffer, dc, rect);
    RECT dirty = paint.rcPaint;
    /* Text contrast samples pixels inside its entry. Include whole intersecting
       entries in the memory clip, even when only a fragment was exposed. */
    for (size_t i = 0; i < entryCount; ++i) {
        RECT row = entry_rect(&entries[i]), intersection;
        if (IntersectRect(&intersection, &paint.rcPaint, &row)) UnionRect(&dirty, &dirty, &row);
    }
    IntersectClipRect(target, dirty.left, dirty.top, dirty.right, dirty.bottom);
    draw_panel(target, program_background(hwnd), SPP_PROGLIST, COLOR_WINDOW);
    HFONT oldFont = SelectObject(target, menuFont);
    SetBkMode(target, TRANSPARENT);
    for (size_t i = 0; i < entryCount; ++i) {
        RECT row = entry_rect(&entries[i]);
        if (row.top >= rect.bottom) break;
        if (row.bottom > 0 && RectVisible(target, &row)) paint_entry(target, (int)i, row);
    }
    SelectObject(target, oldFont);
    end_buffer(&contentBuffer, dc, target, rect);
    EndPaint(hwnd, &paint);
}

static int hit_entry(LPARAM coordinates)
{
    POINT point = {GET_X_LPARAM(coordinates), GET_Y_LPARAM(coordinates) + scrollY};
    for (size_t i = 0; i < entryCount; ++i)
        if (is_shortcut(&entries[i]) && PtInRect(&entries[i].rect, point)) return (int)i;
    return -1;
}

static int edge_entry(int direction)
{
    for (int i = direction > 0 ? 0 : (int)entryCount - 1;
         i >= 0 && (size_t)i < entryCount; i += direction)
        if (is_shortcut(&entries[i])) return i;
    return -1;
}

static void select_entry(int index)
{
    if (index < 0) return;
    int previous = selected;
    selected = index;
    RECT rect = entries[index].rect;
    if (rect.top < scrollY)
        set_scroll(rect.top);
    else if (rect.bottom > scrollY + viewport_height())
        set_scroll(rect.bottom - viewport_height());
    else {
        invalidate_entry(previous);
        invalidate_entry(selected);
    }
}

static void navigate(UINT key)
{
    if (key == VK_HOME || key == VK_END || selected < 0) {
        select_entry(edge_entry(key == VK_END ? -1 : 1));
        return;
    }
    int direction = key == VK_LEFT || key == VK_UP ? -1 : 1;
    int best = -1;
    int distance = INT_MAX;
    RECT origin = entries[selected].rect;
    for (int i = selected + direction; i >= 0 && (size_t)i < entryCount; i += direction) {
        if (!is_shortcut(&entries[i])) continue;
        RECT rect = entries[i].rect;
        if (key == VK_LEFT || key == VK_RIGHT) {
            best = i;
            break;
        }
        if (rect.top == origin.top) continue;
        if (best >= 0 && rect.top != entries[best].rect.top) break;
        int offset = abs(rect.left + rect.right - origin.left - origin.right);
        if (offset < distance) {
            distance = offset;
            best = i;
        }
    }
    select_entry(best);
}

static void scroll_wheel(WPARAM wParam)
{
    UINT lines = 3;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    wheelDelta += GET_WHEEL_DELTA_WPARAM(wParam);
    int notches = wheelDelta / WHEEL_DELTA;
    wheelDelta %= WHEEL_DELTA;
    int step = lines == WHEEL_PAGESCROLL ? viewport_height() : (int)lines * 24;
    if (notches) set_scroll(scrollY - notches * step);
}

static int popup(HMENU menu, POINT point)
{
    if (!menu) return 0;
    contextMenuOpen = TRUE;
    int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                point.x, point.y, 0, window, NULL);
    contextMenuOpen = FALSE;
    DestroyMenu(menu);
    if (GetForegroundWindow() != window) hide_menu();
    return choice;
}

enum { PIN_COMMAND = 1, SHELL_FIRST = 100, SHELL_LAST = 0x7fff };
static IContextMenu2 *activeShellMenu2;
static IContextMenu3 *activeShellMenu3;

static IContextMenu *shell_menu_for(const WCHAR *path)
{
    PIDLIST_ABSOLUTE full = NULL;
    if (FAILED(SHParseDisplayName(path, NULL, &full, 0, NULL))) return NULL;
    IShellFolder *parent = NULL;
    PCUITEMID_CHILD child;
    IContextMenu *context = NULL;
    if (SUCCEEDED(SHBindToParent(full, &IID_IShellFolder, (void **)&parent, &child))) {
        IShellFolder_GetUIObjectOf(parent, window, 1, &child, &IID_IContextMenu, NULL, (void **)&context);
        IShellFolder_Release(parent);
    }
    CoTaskMemFree(full);
    return context;
}

static void item_context_menu(int index, POINT point)
{
    if (index < 0 || (size_t)index >= count) return;
    Item item = items[index];
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    IContextMenu *context = shell_menu_for(item.path);
    UINT shellCount = 0;
    if (context) {
        UINT flags = CMF_NORMAL;
        if (GetKeyState(VK_SHIFT) < 0) flags |= CMF_EXTENDEDVERBS;
        HRESULT result = IContextMenu_QueryContextMenu(context, menu, 0, SHELL_FIRST, SHELL_LAST, flags);
        if (SUCCEEDED(result)) shellCount = HRESULT_CODE(result);
        if (shellCount && FAILED(IContextMenu_QueryInterface(context, &IID_IContextMenu3,
                                                              (void **)&activeShellMenu3)))
            IContextMenu_QueryInterface(context, &IID_IContextMenu2, (void **)&activeShellMenu2);
    }
    if (shellCount) AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, PIN_COMMAND, item.pinned ? tr(L"Unpin from StartXP", L"Открепить от StartXP") : tr(L"Pin to StartXP", L"Закрепить в StartXP"));
    int choice = popup(menu, point);

    if (activeShellMenu3) IContextMenu3_Release(activeShellMenu3);
    if (activeShellMenu2) IContextMenu2_Release(activeShellMenu2);
    activeShellMenu3 = NULL;
    activeShellMenu2 = NULL;

    if (choice == PIN_COMMAND) {
        for (size_t i = 0; i < count; ++i) {
            if (lstrcmpiW(items[i].path, item.path)) continue;
            items[i].pinned = !item.pinned;
            save_pin(&items[i]);
            refresh(FALSE);
            break;
        }
    } else if (context && choice >= SHELL_FIRST && (UINT)(choice - SHELL_FIRST) < shellCount) {
        WCHAR verb[64] = L"";
        IContextMenu_GetCommandString(context, choice - SHELL_FIRST, GCS_VERBW, NULL,
                                     (LPSTR)verb, ARRAYSIZE(verb));
        CMINVOKECOMMANDINFOEX invoke = {0};
        invoke.cbSize = sizeof(invoke);
        invoke.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
        invoke.lpVerb = MAKEINTRESOURCEA(choice - SHELL_FIRST);
        invoke.lpVerbW = MAKEINTRESOURCEW(choice - SHELL_FIRST);
        invoke.nShow = SW_SHOWNORMAL;
        invoke.ptInvoke = point;
        hide_menu();
        if (FAILED(IContextMenu_InvokeCommand(context, (CMINVOKECOMMANDINFO *)&invoke)))
            MessageBoxW(NULL, item.name, tr(L"Windows could not run the selected command", L"Не удалось выполнить команду"), MB_ICONERROR);
        else if (!lstrcmpiW(verb, L"open") || !lstrcmpiW(verb, L"runas")) {
            for (size_t i = 0; i < count; ++i)
                if (!lstrcmpiW(items[i].path, item.path)) {
                    mark_used(&items[i]);
                    break;
                }
        }
    }
    if (context) IContextMenu_Release(context);
}

static void item_menu(int index, POINT point)
{
    if (index >= 0) item_context_menu(entries[index].item, point);
}

static LRESULT CALLBACK content_proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_COMMAND:
    case WM_NOTIFY:
    case WM_DRAWITEM:
        return SendMessageW(window, message, wParam, lParam);
    case WM_PAINT:
        paint_content(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        invalidate_entry(selected);
        return 0;
    case WM_MOUSEWHEEL:
        scroll_wheel(wParam);
        return 0;
    case WM_VSCROLL: {
        int next = scrollY;
        SCROLLINFO info = {sizeof(info), SIF_TRACKPOS, 0, 0, 0, 0, 0};
        switch (LOWORD(wParam)) {
        case SB_LINEUP: next -= 26; break;
        case SB_LINEDOWN: next += 26; break;
        case SB_PAGEUP: next -= viewport_height(); break;
        case SB_PAGEDOWN: next += viewport_height(); break;
        case SB_TOP: next = 0; break;
        case SB_BOTTOM: next = contentHeight; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION:
            if (GetScrollInfo(hwnd, SB_VERT, &info)) next = info.nTrackPos;
            break;
        }
        set_scroll(next);
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT point;
        int index = update_shortcut_drag(hwnd, lParam, &point) ? -1 : hit_entry(lParam);
        if (index != hovered) {
            invalidate_entry(hovered);
            hovered = index;
            invalidate_entry(hovered);
        }
        TRACKMOUSEEVENT tracking = {sizeof(tracking), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tracking);
        return 0;
    }
    case WM_MOUSELEAVE:
        invalidate_entry(hovered);
        hovered = -1;
        return 0;
    case WM_LBUTTONDOWN:
        if (IsWindowVisible(folderCard)) {
            close_folder();
            pressedEntry = -1;
        } else {
            pressedEntry = hit_entry(lParam);
        }
        invalidate_entry(selected);
        invalidate_entry(hovered);
        selected = hovered = pressedEntry;
        invalidate_entry(selected);
        SetFocus(hwnd);
        if (pressedEntry >= 0) {
            start_shortcut_drag(hwnd, entries[pressedEntry].item, lParam);
            if (GetCapture() != hwnd) SetCapture(hwnd);
        }
        return 0;
    case WM_LBUTTONUP: {
        int pressed = pressedEntry;
        pressedEntry = -1;
        if (finish_shortcut_drag(hwnd, lParam)) return 0;
        if (GetCapture() == hwnd) ReleaseCapture();
        if (pressed >= 0 && pressed == hit_entry(lParam)) launch(entries[pressed].item);
        return 0;
    }
    case WM_CANCELMODE:
        cancel_shortcut_drag(hwnd);
        pressedEntry = -1;
        if (GetCapture() == hwnd) ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        cancel_shortcut_drag(hwnd);
        pressedEntry = -1;
        return 0;
    case WM_CONTEXTMENU: {
        POINT point = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (point.x == -1 && point.y == -1) {
            if (selected < 0) return 0;
            RECT rect = entry_rect(&entries[selected]);
            point = (POINT){rect.left, rect.bottom};
            ClientToScreen(hwnd, &point);
            item_menu(selected, point);
        } else {
            POINT local = point;
            ScreenToClient(hwnd, &local);
            item_menu(hit_entry(MAKELPARAM(local.x, local.y)), point);
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wParam == VK_UP || wParam == VK_DOWN || wParam == VK_LEFT || wParam == VK_RIGHT ||
            wParam == VK_HOME || wParam == VK_END) {
            navigate((UINT)wParam);
            return 0;
        }
        if (wParam == VK_PRIOR || wParam == VK_NEXT) {
            set_scroll(scrollY + (wParam == VK_NEXT ? 1 : -1) * viewport_height());
            return 0;
        }
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static HWND start_button(HWND taskbar)
{
    if (!taskbar) return NULL;
    HWND button = FindWindowExW(taskbar, NULL, L"Button", NULL);
    if (!button) return NULL;
    DWORD shellPid, buttonPid;
    GetWindowThreadProcessId(taskbar, &shellPid);
    GetWindowThreadProcessId(button, &buttonPid);
    return shellPid == buttonPid && IsWindowVisible(button) ? button : NULL;
}

static void build_previews(void)
{
    loosePreviewCount = 0;
    for (size_t i = 0; i < count; ++i) {
        Item *item = &items[i];
        item->previewCount = 0;
        if (!show_item(item)) continue;
        if (!item->folder) {
            if (item->topLevel && loosePreviewCount < 4)
                loosePreview[loosePreviewCount++] = item->smallIcon;
            continue;
        }
        for (size_t j = 0; j < count && item->previewCount < 4; ++j) {
            if (show_item(&items[j]) && belongs_to_folder(&items[j], item->relative))
                item->preview[item->previewCount++] = items[j].smallIcon;
        }
    }
}

static void seed_default_pins(void)
{
    static const WCHAR *executables[] = {
        L"iexplore.exe", L"mspaint.exe", L"moviemk.exe", L"notepad.exe",
        L"spider.exe", L"pinball.exe", L"explorer.exe", L"wmplayer.exe"
    };
    Item *candidates[ARRAYSIZE(executables)] = {0};
    int priorities[ARRAYSIZE(executables)] = {0};
    for (size_t i = 0; i < count; ++i) {
        Item *item = &items[i];
        if (item->uninstaller) continue;
        IShellLinkW *link = load_shortcut(item);
        if (!link) continue;
        WCHAR target[MAX_PATH] = L"", arguments[1024] = L"";
        IShellLinkW_GetPath(link, target, ARRAYSIZE(target), NULL, 0);
        IShellLinkW_GetArguments(link, arguments, ARRAYSIZE(arguments));
        IShellLinkW_Release(link);
        const WCHAR *base = wcsrchr(target, L'\\');
        base = base ? base + 1 : target;
        for (size_t j = 0; j < ARRAYSIZE(executables); ++j) {
            if (lstrcmpiW(base, executables[j])) continue;
            DWORD attributes = GetFileAttributesW(target);
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) break;
            int priority = 1 + (!arguments[0] ? 2 : 0) + (item->topLevel ? 1 : 0);
            if (priority > priorities[j]) {
                priorities[j] = priority;
                candidates[j] = item;
            }
            break;
        }
    }

    BOOL saved = TRUE;
    for (size_t i = 0; i < ARRAYSIZE(candidates); ++i) {
        Item *item = candidates[i];
        if (!item || item->pinned ||
            GetPrivateProfileIntW(L"PinnedItems", item->relative, -1, settings) != (UINT)-1)
            continue;
        item->pinned = TRUE;
        if (!save_pin(item)) {
            item->pinned = FALSE;
            saved = FALSE;
        }
    }
    if (saved && WritePrivateProfileStringW(L"Layout", L"SeedDefaultPins", NULL, settings))
        seedDefaultPins = FALSE;
}

static void update_catalog(void)
{
    HIMAGELIST nextLarge = ImageList_Create(iconSize, iconSize, ILC_COLOR32 | ILC_MASK, 16, 16);
    HIMAGELIST nextSmall = ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, 16, 16);
    if (!nextLarge || !nextSmall) {
        if (nextLarge) ImageList_Destroy(nextLarge);
        if (nextSmall) ImageList_Destroy(nextSmall);
        return;
    }
    cachedItems = items;
    cachedCount = count;
    cachedLarge = largeIcons;
    cachedSmall = smallIcons;
    largeIcons = nextLarge;
    smallIcons = nextSmall;
    items = NULL;
    count = capacity = 0;
    const int programsIds[] = {CSIDL_PROGRAMS, CSIDL_COMMON_PROGRAMS};
    for (size_t i = 0; i < ARRAYSIZE(roots); ++i) {
        if (!roots[i][0]) continue;
        WCHAR programs[MAX_PATH] = L"";
        SHGetFolderPathW(NULL, programsIds[i], NULL, SHGFP_TYPE_CURRENT, programs);
        scan_folder(roots[i], programs, L"");
    }
    if (count) qsort(items, count, sizeof(*items), compare_items);
    update_recent();
    if (seedDefaultPins && (roots[0][0] || roots[1][0])) seed_default_pins();
    build_previews();
    ListView_SetImageList(folderList, largeIcons, LVSIL_NORMAL);
    free(cachedItems);
    cachedItems = NULL;
    cachedCount = 0;
    ImageList_Destroy(cachedLarge);
    ImageList_Destroy(cachedSmall);
    refresh(FALSE);
    if (IsWindowVisible(folderCard)) {
        BOOL found = looseFolder;
        for (size_t i = 0; i < count && !found; ++i)
            found = items[i].folder && !lstrcmpiW(items[i].relative, openFolder);
        if (found) show_folder(-1, 0);
        else close_folder();
    }
}

static BOOL catalog_changed(void)
{
    BOOL changed = FALSE;
    for (size_t i = 0; i < ARRAYSIZE(watches); ++i) {
        if (watches[i] == INVALID_HANDLE_VALUE || WaitForSingleObject(watches[i], 0) != WAIT_OBJECT_0)
            continue;
        changed = TRUE;
        if (!FindNextChangeNotification(watches[i])) {
            FindCloseChangeNotification(watches[i]);
            watches[i] = INVALID_HANDLE_VALUE;
        }
    }
    return changed;
}

static BOOL is_native_start(HWND hwnd)
{
    WCHAR name[32];
    if (!hwnd || !GetClassNameW(hwnd, name, ARRAYSIZE(name)) ||
        lstrcmpW(name, L"DV2ControlHost") || !IsWindowVisible(hwnd))
        return FALSE;
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!taskbar) return FALSE;
    DWORD shellPid = 0, windowPid = 0;
    GetWindowThreadProcessId(taskbar, &shellPid);
    GetWindowThreadProcessId(hwnd, &windowPid);
    return shellPid && shellPid == windowPid;
}

static BOOL taskbar_popup_active(HWND taskbar, HWND *owner)
{
    DWORD shellProcess = 0;
    DWORD shellThread = GetWindowThreadProcessId(taskbar, &shellProcess);
    if (!shellThread) return FALSE;

    GUITHREADINFO info = {0};
    info.cbSize = sizeof(info);
    if (GetGUIThreadInfo(shellThread, &info) && (info.flags & GUI_POPUPMENUMODE)) {
        if (owner) *owner = info.hwndMenuOwner ? info.hwndMenuOwner : taskbar;
        return TRUE;
    }

    /* Explorer can create the popup on another thread. Match its process so
       menus belonging to ordinary applications do not block StartXP. */
    HWND popup = NULL;
    while ((popup = FindWindowExW(NULL, popup, MAKEINTATOM(32768), NULL)) != NULL) {
        if (!IsWindowVisible(popup)) continue;
        DWORD process = 0;
        DWORD thread = GetWindowThreadProcessId(popup, &process);
        if (process != shellProcess) continue;
        if (owner) {
            HWND popupOwner = GetWindow(popup, GW_OWNER);
            if (GetGUIThreadInfo(thread, &info) && info.hwndMenuOwner)
                popupOwner = info.hwndMenuOwner;
            *owner = popupOwner ? popupOwner : taskbar;
        }
        return TRUE;
    }
    return FALSE;
}

static void CALLBACK observe_foreground(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                       LONG object, LONG child, DWORD thread, DWORD time)
{
    (void)hook;
    (void)event;
    (void)object;
    (void)child;
    (void)thread;
    (void)time;
    if (hwnd && hwnd != window) PostMessageW(window, CHECK_FOREGROUND, (WPARAM)hwnd, 0);
}

/* Keep the launcher topmost, but below the shell's existing topmost windows.
   Inserting only our window preserves Explorer's own styles and relative order. */
static void order_below_shell(void)
{
    if (!IsWindowVisible(window)) return;
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", NULL);
    DWORD shellProcess = 0;
    if (!taskbar || !GetWindowThreadProcessId(taskbar, &shellProcess)) return;
    HWND lastShell = NULL;
    BOOL passedMenu = FALSE, needsMove = FALSE;
    for (HWND current = GetTopWindow(NULL); current;
         current = GetWindow(current, GW_HWNDNEXT)) {
        if (!(GetWindowLongW(current, GWL_EXSTYLE) & WS_EX_TOPMOST)) break;
        if (current == window) passedMenu = TRUE;
        DWORD process = 0;
        GetWindowThreadProcessId(current, &process);
        if (process == shellProcess && IsWindowVisible(current)) {
            lastShell = current;
            if (passedMenu) needsMove = TRUE;
        }
    }
    if (needsMove && lastShell)
        SetWindowPos(window, lastShell, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

static void CALLBACK observe_shell_order(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                         LONG object, LONG child, DWORD thread, DWORD time)
{
    (void)hook; (void)event; (void)object; (void)child; (void)thread; (void)time;
    if (!hwnd || !IsWindowVisible(window)) return;
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", NULL);
    DWORD shellProcess = 0, process = 0;
    if (taskbar) GetWindowThreadProcessId(taskbar, &shellProcess);
    GetWindowThreadProcessId(hwnd, &process);
    if (shellProcess && shellProcess == process)
        PostMessageW(window, ORDER_MENU, 0, 0);
}

static RECT taskbar_work_area(RECT work, RECT monitor, RECT bar)
{
    RECT intersection;
    if (!IntersectRect(&intersection, &monitor, &bar)) return work;
    int width = bar.right - bar.left, height = bar.bottom - bar.top;
    RECT available = work;
    if (width >= height) {
        int thickness = min(height, monitor.bottom - monitor.top - 1);
        if (bar.top + height / 2 < monitor.top + (monitor.bottom - monitor.top) / 2)
            available.top = max(available.top, max(bar.bottom, monitor.top + thickness));
        else
            available.bottom = min(available.bottom, min(bar.top, monitor.bottom - thickness));
    } else {
        int thickness = min(width, monitor.right - monitor.left - 1);
        if (bar.left + width / 2 < monitor.left + (monitor.right - monitor.left) / 2)
            available.left = max(available.left, max(bar.right, monitor.left + thickness));
        else
            available.right = min(available.right, min(bar.left, monitor.right - thickness));
    }
    return available.right > available.left && available.bottom > available.top ? available : work;
}

static RECT classic_taskbar_contact(RECT work, RECT monitor, RECT bar, SIZE frame)
{
    /* Explorer may reserve a few pixels past the tray's actual rectangle.
       Close that seam only when the tray is fully docked, allowing frame padding. */
    if (bar.right - bar.left >= bar.bottom - bar.top) {
        if (bar.left > work.left || bar.right < work.right) return work;
        if (bar.bottom >= monitor.bottom && bar.bottom - monitor.bottom <= frame.cy &&
            bar.top < monitor.bottom &&
            bar.top > work.bottom && bar.top - work.bottom <= frame.cy)
            work.bottom = bar.top;
        else if (bar.top <= monitor.top && monitor.top - bar.top <= frame.cy &&
                 bar.bottom > monitor.top &&
                 bar.bottom < work.top && work.top - bar.bottom <= frame.cy)
            work.top = bar.bottom;
    } else {
        if (bar.top > work.top || bar.bottom < work.bottom) return work;
        if (bar.right >= monitor.right && bar.right - monitor.right <= frame.cx &&
            bar.left < monitor.right &&
            bar.left > work.right && bar.left - work.right <= frame.cx)
            work.right = bar.left;
        else if (bar.left <= monitor.left && monitor.left - bar.left <= frame.cx &&
                 bar.right > monitor.left &&
                 bar.right < work.left && work.left - bar.right <= frame.cx)
            work.left = bar.right;
    }
    return work;
}

static void open_menu(void)
{
    if (contextMenuOpen || settingsOpen || IsWindowVisible(window) ||
        is_native_start(GetForegroundWindow()) ||
        is_native_start(FindWindowW(L"DV2ControlHost", NULL))) return;
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", NULL);
    if (taskbar_popup_active(taskbar, NULL)) return;
    HWND button = start_button(taskbar);
    MONITORINFO monitor = {sizeof(monitor), {0}, {0}, 0};
    POINT origin = {0, 0};
    HMONITOR display = taskbar ? MonitorFromWindow(taskbar, MONITOR_DEFAULTTOPRIMARY) :
                                 MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    if (!GetMonitorInfoW(display, &monitor)) return;
    RECT work = monitor.rcWork, anchor, tray;
    BOOL trayVisible = IsWindowVisible(taskbar) && GetWindowRect(taskbar, &tray);
    if (trayVisible) {
        work = taskbar_work_area(work, monitor.rcMonitor, tray);
        if (!theme) {
            SIZE frame = {GetSystemMetrics(SM_CXSIZEFRAME), GetSystemMetrics(SM_CYSIZEFRAME)};
            work = classic_taskbar_contact(work, monitor.rcMonitor, tray, frame);
        }
    }
    int width = min(menuWidth, work.right - work.left);
    int height = min(menuHeight, work.bottom - work.top);
    int x = work.left, y = work.bottom - height;
    if (GetWindowRect(button ? button : taskbar, &anchor)) {
        /* Classic Explorer insets the button within a horizontal taskbar. */
        BOOL alignToWorkArea = !theme && trayVisible &&
                               tray.right - tray.left >= tray.bottom - tray.top;
        if (!alignToWorkArea) x = max(work.left, min(anchor.left, work.right - width));
        if (anchor.top < work.top || anchor.right <= work.left || anchor.left >= work.right)
            y = max(work.top, min(anchor.top, work.bottom - height));
    }
    refresh_account(refreshPictureOnOpen);
    update_recent();
    refresh(FALSE);
    openingMenu = TRUE;
    /* Stay above applications; restore shell priority after foreground activation. */
    SetWindowPos(window, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE);
    if (GetWindowTextLengthW(search)) SetWindowTextW(search, L"");
    set_scroll(0);
    ShowWindow(window, SW_SHOWNOACTIVATE);
    SetForegroundWindow(window);
    HWND current = GetForegroundWindow();
    passiveForeground = current == window ? NULL : current;
    if (current == window) SetFocus(search);
    openingMenu = FALSE;
    order_below_shell();
    RedrawWindow(window, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

static void toggle_menu(void)
{
    if (contextMenuOpen || settingsOpen) return;
    if (IsWindowVisible(window)) hide_menu();
    else open_menu();
}

static BOOL foreground_dismisses_menu(HWND current, HWND eventWindow)
{
    return !openingMenu && !contextMenuOpen && current && current == eventWindow &&
           current != window && current != passiveForeground;
}

static LRESULT CALLBACK mouse_hook(int code, WPARAM message, LPARAM data)
{
    if (code == HC_ACTION) {
        if (message == WM_MOUSEWHEEL && !contextMenuOpen && IsWindowVisible(window)) {
            const MSLLHOOKSTRUCT *wheel = (const MSLLHOOKSTRUCT *)data;
            HWND target = WindowFromPoint(wheel->pt);
            if (target == window || IsChild(window, target)) {
                WPARAM delta = MAKEWPARAM(0, HIWORD(wheel->mouseData));
                LPARAM point = MAKELPARAM(wheel->pt.x, wheel->pt.y);
                if (PostMessageW(window, SCROLL_MENU, delta, point)) return 1;
            }
        }
        if (message == WM_LBUTTONUP && interceptedClick) {
            interceptedClick = FALSE;
            return 1;
        }
        if (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN) {
            POINT point = ((const MSLLHOOKSTRUCT *)data)->pt;
            RECT rect;
            if (message == WM_LBUTTONDOWN) {
                HWND taskbar = FindWindowW(L"Shell_TrayWnd", NULL);
                HWND button = start_button(taskbar);
                if (button && GetWindowRect(button, &rect) && PtInRect(&rect, point)) {
                    HWND target = WindowFromPoint(point);
                    BOOL hit = target == button || target == taskbar ||
                               (target && GetAncestor(target, GA_ROOT) == taskbar);
                    if (hit) {
                        HWND owner;
                        if (taskbar_popup_active(taskbar, &owner)) {
                            /* Cancel the shell popup explicitly. A forwarded click could
                               both dismiss it and invoke Explorer's own Start button. */
                            PostMessageW(owner, WM_CANCELMODE, 0, 0);
                            interceptedClick = TRUE;
                            return 1;
                        }
                        if (!is_native_start(FindWindowW(L"DV2ControlHost", NULL)) &&
                            PostMessageW(window, TOGGLE, 0, 0)) {
                            interceptedClick = TRUE;
                            return 1;
                        }
                    }
                }
            }
            if (IsWindowVisible(window) && GetWindowRect(window, &rect) && !PtInRect(&rect, point))
                PostMessageW(window, DISMISS_MENU, 0, 0);
        }
    }
    return CallNextHookEx(mouse, code, message, data);
}

static INPUT key_input(DWORD vk, DWORD scan, DWORD flags)
{
    INPUT input = {0};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = (WORD)vk;
    input.ki.wScan = (WORD)scan;
    input.ki.dwFlags = flags;
    input.ki.dwExtraInfo = REPLAY_MARK;
    return input;
}

static LRESULT CALLBACK keyboard_hook(int code, WPARAM message, LPARAM data)
{
    if (code == HC_ACTION) {
        const KBDLLHOOKSTRUCT *key = (const KBDLLHOOKSTRUCT *)data;
        if (key->dwExtraInfo != REPLAY_MARK) {
            BOOL down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
            if (key->vkCode == VK_ESCAPE && (interceptedEscape ||
                (down && !pendingWin && GetAsyncKeyState(VK_CONTROL) < 0 &&
                 GetAsyncKeyState(VK_MENU) >= 0 && GetAsyncKeyState(VK_SHIFT) >= 0 &&
                 GetAsyncKeyState(VK_LWIN) >= 0 && GetAsyncKeyState(VK_RWIN) >= 0))) {
                if (down && !interceptedEscape) PostMessageW(window, TOGGLE, 0, 0);
                interceptedEscape = down;
                return 1;
            }
            if (down && key->vkCode == VK_ESCAPE && IsWindowVisible(window) &&
                GetForegroundWindow() != window)
                PostMessageW(window, DISMISS_MENU, 0, 0);
            BOOL isWin = key->vkCode == VK_LWIN || key->vkCode == VK_RWIN;
            if (!pendingWin && isWin && down &&
                !(GetAsyncKeyState(VK_CONTROL) & 0x8000) &&
                !(GetAsyncKeyState(VK_MENU) & 0x8000) &&
                !(GetAsyncKeyState(VK_SHIFT) & 0x8000)) {
                if (!(GetAsyncKeyState(VK_LWIN) & 0x8000) &&
                    !(GetAsyncKeyState(VK_RWIN) & 0x8000)) {
                    pendingWin = key->vkCode;
                    winForwarded = FALSE;
                    return 1;
                }
            } else if (pendingWin && key->vkCode == pendingWin) {
                if (!down) {
                    pendingWin = 0;
                    if (!winForwarded) {
                        PostMessageW(window, TOGGLE, 0, 0);
                        return 1;
                    }
                } else if (!winForwarded) {
                    return 1;
                }
            } else if (pendingWin && !winForwarded && down) {
                /* Reinsert Win and the chord key together to preserve input order. */
                INPUT input[] = {
                    key_input(pendingWin, MapVirtualKeyW(pendingWin, MAPVK_VK_TO_VSC), KEYEVENTF_EXTENDEDKEY),
                    key_input(key->vkCode, key->scanCode, key->flags & LLKHF_EXTENDED ? KEYEVENTF_EXTENDEDKEY : 0)
                };
                UINT sent = SendInput(2, input, sizeof(INPUT));
                winForwarded = sent >= 1;
                if (sent == 2) return 1;
            }
        }
    }
    return CallNextHookEx(keyboard, code, message, data);
}

static DWORD WINAPI run_input_hooks(void *parameter)
{
    HINSTANCE instance = parameter;
    MSG message;
    PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE);
    keyboard = SetWindowsHookExW(WH_KEYBOARD_LL, keyboard_hook, instance, 0);
    mouse = SetWindowsHookExW(WH_MOUSE_LL, mouse_hook, instance, 0);
    SetEvent(inputReady);
    while (GetMessageW(&message, NULL, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (mouse) UnhookWindowsHookEx(mouse);
    if (keyboard) UnhookWindowsHookEx(keyboard);
    return 0;
}

static HWND control(const WCHAR *type, const WCHAR *title, DWORD style, int id)
{
    HWND child = CreateWindowExW(0, type, title, WS_CHILD | WS_VISIBLE | style,
                                0, 0, 0, 0, window, (HMENU)(INT_PTR)id,
                                GetModuleHandleW(NULL), NULL);
    SendMessageW(child, WM_SETFONT, (WPARAM)menuFont, TRUE);
    return child;
}

static RECT folder_caption_bounds(int width)
{
    return (RECT){0, 0, width, cardFrameY + cardCaptionHeight};
}

static BOOL draw_folder_window_part(HDC dc, int part, int state, const RECT *bounds)
{
    // Some XP themes define the image on the part and inherit it for its states.
    return folderWindowTheme &&
           SUCCEEDED(DrawThemeBackground(folderWindowTheme, dc, part, state, bounds, NULL));
}

static COLORREF paint_folder_caption(HDC dc, RECT caption)
{
    FillRect(dc, &caption, GetSysColorBrush(COLOR_ACTIVECAPTION));
    COLORREF ink = GetSysColor(COLOR_CAPTIONTEXT);
    if (draw_folder_window_part(dc, WP_SMALLCAPTION, CS_ACTIVE, &caption)) {
        COLORREF themed;
        if (SUCCEEDED(GetThemeColor(folderWindowTheme, WP_SMALLCAPTION, CS_ACTIVE, TMT_TEXTCOLOR, &themed)))
            ink = themed;
    } else {
        caption.left += cardFrameX;
        caption.right -= cardFrameX;
        caption.top += cardFrameY;
        DrawCaption(folderCard, dc, &caption, DC_ACTIVE | DC_GRADIENT | DC_SMALLCAP);
    }
    return ink;
}

static LRESULT CALLBACK folder_proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_COMMAND || message == WM_NOTIFY || message == WM_DRAWITEM)
        return SendMessageW(window, message, wParam, lParam);
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT paint;
        HDC screen = BeginPaint(hwnd, &paint);
        RECT rect = client(hwnd);
        HDC dc = folderPage ? screen : begin_buffer(&folderBuffer, screen, rect);
        FillRect(dc, &rect, GetSysColorBrush(COLOR_WINDOW));
        int titleTop = folderPage ? 34 : cardFrameY;
        int titleBottom = folderPage ? 68 : cardFrameY + cardCaptionHeight;
        int iconX = folderPage ? 14 : cardFrameX + CARD_TITLE_PAD;
        if (!folderPage && IsWindowVisible(folderBack)) iconX += cardCaptionButton.cx + CARD_TITLE_PAD;
        COLORREF titleColor = GetSysColor(COLOR_WINDOWTEXT);
        if (!folderPage) {
            RECT left = {0, titleBottom, cardFrameX, rect.bottom - cardFrameY};
            RECT right = {rect.right - cardFrameX, titleBottom, rect.right, rect.bottom - cardFrameY};
            RECT bottom = {0, rect.bottom - cardFrameY, rect.right, rect.bottom};
            FillRect(dc, &rect, GetSysColorBrush(COLOR_BTNFACE));
            RECT interior = {cardFrameX, titleBottom, right.left, bottom.top};
            FillRect(dc, &interior, GetSysColorBrush(COLOR_WINDOW));
            BOOL leftDrawn = draw_folder_window_part(dc, WP_SMALLFRAMELEFT, FS_ACTIVE, &left);
            BOOL rightDrawn = draw_folder_window_part(dc, WP_SMALLFRAMERIGHT, FS_ACTIVE, &right);
            BOOL bottomDrawn = draw_folder_window_part(dc, WP_SMALLFRAMEBOTTOM, FS_ACTIVE, &bottom);
            titleColor = paint_folder_caption(dc, folder_caption_bounds(rect.right));
            if (!leftDrawn || !rightDrawn || !bottomDrawn) DrawEdge(dc, &rect, EDGE_RAISED, BF_RECT);
        } else {
            RECT rule = {14, titleBottom, rect.right - 14, titleBottom + 1};
            FillRect(dc, &rule, GetSysColorBrush(COLOR_3DSHADOW));
        }
        if (folderIcon >= 0)
            ImageList_Draw(smallIcons, folderIcon, dc, iconX,
                           (titleTop + titleBottom - 16) / 2, ILD_TRANSPARENT);
        RECT title = {iconX + (folderIcon >= 0 ? (folderPage ? 23 : 21) : 0), titleTop,
                      rect.right - (folderPage ? 14 : cardFrameX + cardCaptionButton.cx + 2 * CARD_TITLE_PAD), titleBottom};
        HFONT titleFont = folderPage ? folderFont : folderCaptionFont;
        HFONT oldFont = SelectObject(dc, titleFont ? titleFont : menuFont);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, titleColor);
        DrawTextW(dc, folderCaption, -1, &title,
                  DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (folderEmpty) {
            int bottom = folderPage ? CARD_INSET : cardFrameY + CARD_CONTENT_PAD;
            RECT empty = {14, titleBottom + 5, rect.right - 14, rect.bottom - bottom};
            SelectObject(dc, menuFont);
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
            DrawTextW(dc, tr(L"No shortcuts", L"Нет ярлыков"), -1, &empty, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        }
        SelectObject(dc, oldFont);
        if (!folderPage) end_buffer(&folderBuffer, screen, dc, rect);
        EndPaint(hwnd, &paint);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static void stop_folder_slide(void)
{
    KillTimer(window, FOLDER_SLIDE_TIMER);
    folderSlideWidth = 0;
    if (folderSlidePrevious) {
        DeleteObject(folderSlidePrevious);
        folderSlidePrevious = NULL;
    }
}

static HBITMAP capture_folder_page(void)
{
    RECT rect = client(folderCard);
    HDC source = GetDC(folderCard);
    if (!source) return NULL;
    HDC buffer = CreateCompatibleDC(source);
    HBITMAP image = buffer ? CreateCompatibleBitmap(source, rect.right, rect.bottom) : NULL;
    HBITMAP old = image ? SelectObject(buffer, image) : NULL;
    BOOL captured = old && BitBlt(buffer, 0, 0, rect.right, rect.bottom, source, 0, 0, SRCCOPY);
    if (old) SelectObject(buffer, old);
    if (buffer) DeleteDC(buffer);
    ReleaseDC(folderCard, source);
    if (captured) return image;
    if (image) DeleteObject(image);
    return NULL;
}

static void close_folder(void)
{
    stop_folder_slide();
    BOOL wasOpen = folderCard && IsWindowVisible(folderCard);
    if (folderList && GetCapture() == folderList) ReleaseCapture();
    if (folderCard) ShowWindow(folderCard, SW_HIDE);
    if (folderPage && content && (wasOpen || openFolder[0] || looseFolder)) {
        ShowScrollBar(content, SB_VERT, TRUE);
        refresh(FALSE);
    } else if (wasOpen && IsWindowVisible(window)) {
        set_scroll(scrollY);
    }
    openFolder[0] = 0;
    looseFolder = FALSE;
}

static void update_folder_slide(void)
{
    if (!folderSlideWidth) return;
    DWORD elapsed = GetTickCount() - folderSlideStarted;
    if (elapsed < FOLDER_SLIDE_MS) {
        int position = folderSlideFrom + MulDiv(folderSlideTo - folderSlideFrom,
                                                (int)elapsed, FOLDER_SLIDE_MS);
        folderSlidePreviousX = position - folderSlideFrom;
        SetWindowPos(folderCard, NULL, position, 0, 0, 0,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSIZE);
        if (folderSlidePrevious) InvalidateRect(content, NULL, FALSE);
        return;
    }
    stop_folder_slide();
    if (folderSlideCloses) {
        close_folder();
        SetFocus(content);
    } else {
        SetWindowPos(folderCard, NULL, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSIZE);
    }
}

static void start_folder_slide(int from, int to, BOOL closes)
{
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETMENUANIMATION, 0, &animate, 0);
    folderSlideWidth = max(1, client(content).right);
    folderSlideFrom = from;
    folderSlideTo = to;
    folderSlideCloses = closes;
    folderSlideStarted = GetTickCount();
    if (!animate || !SetTimer(window, FOLDER_SLIDE_TIMER, 15, NULL))
        folderSlideStarted -= FOLDER_SLIDE_MS;
    update_folder_slide();
}

static void folder_tile_label(HDC dc, const WCHAR *name, int maxWidth, WCHAR output[MAX_PATH])
{
    lstrcpynW(output, name, MAX_PATH);
    int length = lstrlenW(output), fit;
    SIZE measured;
    if (!dc || !GetTextExtentExPointW(dc, output, length, maxWidth, &fit, NULL, &measured) ||
        fit >= length)
        return;

    SIZE dots;
    if (!GetTextExtentPoint32W(dc, L"...", 3, &dots) ||
        !GetTextExtentExPointW(dc, output, length, max(0, maxWidth - dots.cx), &fit, NULL, &measured))
        return;
    fit = min(fit, MAX_PATH - 4);
    if (fit && output[fit - 1] >= 0xd800 && output[fit - 1] <= 0xdbff) --fit;
    while (fit && output[fit - 1] == L' ') --fit;
    lstrcpyW(output + fit, L"...");
}

static BOOL folder_label_fits(HDC dc, WCHAR *label, int width, int height)
{
    RECT measure = {0, 0, width, 0};
    DrawTextW(dc, label, -1, &measure, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
    return measure.right <= width && measure.bottom <= height;
}

static void wrap_folder_label(HDC dc, const WCHAR *name, int width, int height, WCHAR *label)
{
    lstrcpynW(label, name, MAX_PATH);
    if (!dc || folder_label_fits(dc, label, width, height)) return;

    int low = 0, high = min(lstrlenW(label), MAX_PATH - 4);
    while (low < high) {
        int mid = low + (high - low + 1) / 2;
        memcpy(label, name, mid * sizeof(*label));
        lstrcpyW(label + mid, L"...");
        if (folder_label_fits(dc, label, width, height)) low = mid;
        else high = mid - 1;
    }
    if (low && name[low - 1] >= 0xd800 && name[low - 1] <= 0xdbff) --low;
    while (low && name[low - 1] == L' ') --low;
    memcpy(label, name, low * sizeof(*label));
    lstrcpyW(label + low, L"...");
}

static BOOL visible_in_folder(const Item *item)
{
    return show_item(item) && (looseFolder ? item->topLevel && !item->folder :
                                            belongs_to_folder(item, openFolder));
}

static void show_folder(int index, int direction)
{
    BOOL nested = folderPage && IsWindowVisible(folderCard);
    if (direction && folderSlideWidth && nested) return;
    if (index >= 0 && (size_t)index < count) {
        mark_used(&items[index]);
        InvalidateRect(content, NULL, FALSE);
    }
    stop_folder_slide();
    if (nested && direction) {
        BOOL animate = TRUE;
        SystemParametersInfoW(SPI_GETMENUANIMATION, 0, &animate, 0);
        if (animate) folderSlidePrevious = capture_folder_page();
        folderSlidePreviousX = 0;
        if (!folderSlidePrevious) direction = 0;
    }
    if (index >= 0) {
        looseFolder = (size_t)index == count;
        if (!looseFolder) lstrcpyW(openFolder, items[index].relative);
    }
    folderIcon = -1;
    for (size_t i = 0; !looseFolder && i < count; ++i) {
        if (items[i].folder && !lstrcmpiW(items[i].relative, openFolder)) {
            folderIcon = items[i].smallIcon;
            break;
        }
    }
    const WCHAR *name = wcsrchr(openFolder, L'\\');
    lstrcpyW(folderCaption, looseFolder ? tr(L"Other shortcuts", L"Другие ярлыки") : name ? name + 1 : openFolder);
    if (folderPage) ShowScrollBar(content, SB_VERT, FALSE);
    RECT rect = client(content);
    HDC labels = GetDC(folderList);
    HFONT previousFont = labels ? SelectObject(labels, menuFont) : NULL;
    TEXTMETRICW metrics = {0};
    if (labels) GetTextMetricsW(labels, &metrics);
    int rowHeight = iconSize + (folderPage ? 60 : max(48, metrics.tmHeight * 3 + 9));
    int inset = folderPage ? CARD_INSET : cardFrameX + CARD_CONTENT_PAD;
    int listBottom = folderPage ? CARD_INSET : cardFrameY + CARD_CONTENT_PAD;
    int listTop = folderPage ? PAGE_LIST_TOP : cardFrameY + cardCaptionHeight + CARD_CONTENT_PAD;
    int width = rect.right;
    int spacing = max(tileWidth, 76);
    int scrollbar = GetSystemMetrics(SM_CXVSCROLL);
    int maxHeight = max(1, rect.bottom - 2 * CARD_MARGIN);
    int visibleRows = max(1, min(4, (maxHeight - listTop - listBottom - 4) / rowHeight));
    int columns, columnWidth;
    if (folderPage) {
        int usableWidth = max(1, width - 2 * inset - 4 - scrollbar);
        columns = max(1, usableWidth / spacing);
        columnWidth = max(1, usableWidth / columns);
    } else {
        int total = 0;
        for (size_t i = 0; i < count; ++i)
            if (visible_in_folder(&items[i])) ++total;
        int maxWidth = min(CARD_MAX_WIDTH, max(1, rect.right - 2 * CARD_MARGIN));
        int preferred = total <= 1 ? max(spacing, 156) : max(spacing, 102);
        int padding = 2 * inset + 4;
        columns = min(max(1, total), min(4, max(1, (maxWidth - padding) / preferred)));
        int reserve = total > columns * visibleRows ? scrollbar : 0;
        width = min(maxWidth, columns * preferred + padding + reserve);
        columnWidth = max(1, (width - padding - reserve) / columns);
    }
    LONG style = GetWindowLongW(folderList, GWL_STYLE);
    LONG labelStyle = folderPage ? style | LVS_NOLABELWRAP : style & ~LVS_NOLABELWRAP;
    if (labelStyle != style) SetWindowLongW(folderList, GWL_STYLE, labelStyle);
    ListView_SetIconSpacing(folderList, columnWidth, rowHeight);
    SendMessageW(folderList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(folderList);
    for (size_t i = 0; i < count; ++i) {
        Item *item = &items[i];
        if (!visible_in_folder(item)) continue;
        LVITEMW row = {0};
        row.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
        row.iItem = ListView_GetItemCount(folderList);
        WCHAR label[MAX_PATH];
        int labelWidth = max(1, columnWidth - 14);
        if (folderPage) folder_tile_label(labels, item->name, labelWidth, label);
        else wrap_folder_label(labels, item->name, labelWidth, 2 * metrics.tmHeight, label);
        row.pszText = label;
        row.iImage = item->icon;
        row.lParam = (LPARAM)i;
        ListView_InsertItem(folderList, &row);
    }
    if (labels) {
        if (previousFont) SelectObject(labels, previousFont);
        ReleaseDC(folderList, labels);
    }
    folderEmpty = ListView_GetItemCount(folderList) == 0;
    if (!folderEmpty)
        ListView_SetItemState(folderList, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    int rows = max(1, (ListView_GetItemCount(folderList) + columns - 1) / columns);
    BOOL hasParent = name && !looseFolder;
    int bodyHeight = folderEmpty ? 38 : min(visibleRows, rows) * rowHeight + 4;
    int height = folderPage ? rect.bottom : min(maxHeight, listTop + bodyHeight + listBottom);
    BOOL animate = folderPage && direction != 0;
    int x = folderPage ? direction * width : (rect.right - width) / 2;
    int y = folderPage ? 0 : (rect.bottom - height) / 2;
    ShowWindow(view, SW_HIDE);
    ShowWindow(pinsToggle, SW_HIDE);
    SetWindowPos(folderCard, HWND_TOP, x, y, width, height, SWP_NOACTIVATE | SWP_NOREDRAW);
    int captionButtonY = cardFrameY + (cardCaptionHeight - cardCaptionButton.cy) / 2;
    MoveWindow(folderClose, width - cardFrameX - CARD_TITLE_PAD - cardCaptionButton.cx,
               captionButtonY, cardCaptionButton.cx, cardCaptionButton.cy, TRUE);
    MoveWindow(folderBack, folderPage ? CARD_INSET : cardFrameX + CARD_TITLE_PAD,
               folderPage ? 7 : captionButtonY, folderPage ? 72 : cardCaptionButton.cx,
               folderPage ? 22 : cardCaptionButton.cy, TRUE);

    ShowWindow(folderClose, folderPage ? SW_HIDE : SW_SHOWNA);
    ShowWindow(folderBack, folderPage || hasParent ? SW_SHOWNA : SW_HIDE);
    if (!folderPage) ShowScrollBar(folderList, SB_BOTH, FALSE);
    MoveWindow(folderList, inset, listTop, max(1, width - 2 * inset),
               max(1, height - listTop - listBottom), TRUE);
    ListView_Arrange(folderList, LVA_DEFAULT);
    SendMessageW(folderList, WM_SETREDRAW, TRUE, 0);
    ShowWindow(folderList, folderEmpty ? SW_HIDE : SW_SHOWNA);
    if (!folderEmpty) ListView_EnsureVisible(folderList, 0, FALSE);
    ShowWindow(folderCard, SW_SHOWNOACTIVATE);
    InvalidateRect(content, NULL, FALSE);
    RedrawWindow(folderCard, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
    if (animate) start_folder_slide(x, 0, FALSE);
    SetFocus(folderPage ? folderBack : folderClose);
}

static void parent_folder(void)
{
    if (folderSlideWidth) return;
    WCHAR *separator = wcsrchr(openFolder, L'\\');
    if (!separator) {
        if (folderPage) start_folder_slide(0, client(content).right, TRUE);
        else {
            close_folder();
            SetFocus(content);
        }
        return;
    }
    *separator = 0;
    show_folder(-1, -1);
}

static int folder_item_index(int rowIndex)
{
    LVITEMW row = {0};
    row.mask = LVIF_PARAM;
    row.iItem = rowIndex;
    if (rowIndex < 0 || !ListView_GetItem(folderList, &row) || row.lParam < 0 ||
        (size_t)row.lParam >= count)
        return -1;
    return (int)row.lParam;
}

static LRESULT paint_folder_recent(NMLVCUSTOMDRAW *draw)
{
    if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYPOSTPAINT;
    if (draw->nmcd.dwDrawStage != CDDS_POSTPAINT) return CDRF_DODEFAULT;
    HDC dc = draw->nmcd.hdc;
    int saved = SaveDC(dc);
    SelectObject(dc, menuFont);
    SetBkMode(dc, TRANSPARENT);
    int spacing = LOWORD(SendMessageW(folderList, LVM_GETITEMSPACING, FALSE, 0));
    RECT viewport = client(folderList);
    for (int row = 0; row < ListView_GetItemCount(folderList); ++row) {
        int index = folder_item_index(row);
        RECT label;
        if (index < 0 || !items[index].recent ||
            !ListView_GetItemRect(folderList, row, &label, LVIR_LABEL)) continue;
        int center = (label.left + label.right) / 2;
        label.left = center - spacing / 2 + 7;
        label.right = center + spacing / 2 - 7;
        label.top = label.bottom;
        label.bottom += 18;
        if (label.top < viewport.bottom && label.bottom > viewport.top)
            paint_recent_label(dc, label, TRUE, FALSE);
    }
    RestoreDC(dc, saved);
    return CDRF_DODEFAULT;
}

static void activate_folder_item(int rowIndex)
{
    int index = folder_item_index(rowIndex);
    if (index >= 0) launch(index);
}

static LRESULT CALLBACK folder_drag_proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                         UINT_PTR subclass, DWORD_PTR data)
{
    (void)data;
    if (message == WM_CONTEXTMENU) {
        POINT point = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int row;
        if (point.x == -1 && point.y == -1) {
            row = ListView_GetNextItem(hwnd, -1, LVNI_SELECTED);
            RECT bounds;
            if (row < 0 || !ListView_GetItemRect(hwnd, row, &bounds, LVIR_BOUNDS)) return 0;
            point = (POINT){bounds.left, bounds.bottom};
            ClientToScreen(hwnd, &point);
        } else {
            LVHITTESTINFO hit = {0};
            hit.pt = point;
            ScreenToClient(hwnd, &hit.pt);
            row = ListView_HitTest(hwnd, &hit);
            if (!(hit.flags & LVHT_ONITEM)) return 0;
        }
        item_context_menu(folder_item_index(row), point);
        return 0;
    }
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK || message == WM_LBUTTONUP) {
        LVHITTESTINFO hit = {0};
        hit.pt = (POINT){GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int row = ListView_HitTest(hwnd, &hit);
        int index = folder_item_index((hit.flags & LVHT_ONITEM) ? row : -1);
        if (message == WM_LBUTTONUP) {
            if (shortcutDrag.owner == hwnd) {
                BOOL same = index >= 0 && !lstrcmpiW(items[index].path, shortcutDrag.item.path);
                if (finish_shortcut_drag(hwnd, lParam)) return 0;
                ReleaseCapture();
                if (same) launch(index);
                return 0;
            }
        } else if (index >= 0) {
            SetFocus(hwnd);
            ListView_SetItemState(hwnd, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            start_shortcut_drag(hwnd, index, lParam);
            return 0;
        }
    } else if (message == WM_MOUSEMOVE) {
        POINT point;
        if (update_shortcut_drag(hwnd, lParam, &point)) return 0;
    } else if (message == WM_CAPTURECHANGED || message == WM_CANCELMODE || message == WM_NCDESTROY) {
        cancel_shortcut_drag(hwnd);
        if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, folder_drag_proc, subclass);
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

static const WCHAR *view_label(void)
{
    if (viewMode == CATEGORY) return tr(L"View: Category", L"Вид: категории");
    if (viewMode == LIST) return tr(L"View: List", L"Вид: список");
    return tr(L"View: Grid", L"Вид: значки");
}

static void change_view(void)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING | (viewMode == CATEGORY ? MF_CHECKED : 0), 3, tr(L"Category", L"Категории"));
    AppendMenuW(menu, MF_STRING | (viewMode == GRID ? MF_CHECKED : 0), 1, tr(L"Grid", L"Значки"));
    AppendMenuW(menu, MF_STRING | (viewMode == LIST ? MF_CHECKED : 0), 2, tr(L"List", L"Список"));
    RECT rect;
    GetWindowRect(view, &rect);
    int choice = popup(menu, (POINT){rect.left, rect.bottom});
    if (choice) {
        viewMode = choice - 1;
        WritePrivateProfileStringW(L"Layout", L"View", viewMode == CATEGORY ? L"2" :
                                   viewMode == LIST ? L"1" : L"0", settings);
        SetWindowTextW(view, view_label());
        refresh(FALSE);
    }
}

static HRESULT shell_dialog(const WCHAR *name)
{
    CLSID clsid;
    HRESULT result = CLSIDFromProgID(L"Shell.Application", &clsid);
    if (FAILED(result)) return result;
    IDispatch *shell = NULL;
    result = CoCreateInstance(&clsid, NULL, CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER,
                              &IID_IDispatch, (void **)&shell);
    if (FAILED(result)) return result;
    LPOLESTR method = (LPOLESTR)name;
    DISPID id;
    result = IDispatch_GetIDsOfNames(shell, &IID_NULL, &method, 1, LOCALE_USER_DEFAULT, &id);
    if (SUCCEEDED(result)) {
        DISPPARAMS arguments = {NULL, NULL, 0, 0};
        result = IDispatch_Invoke(shell, id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD,
                                  &arguments, NULL, NULL, NULL);
    }
    IDispatch_Release(shell);
    return result;
}

static LPITEMIDLIST system_folder(int index)
{
    LPITEMIDLIST folder = NULL;
    if (systemLinks[index].csidl)
        SHGetSpecialFolderLocation(window, systemLinks[index].csidl, &folder);
    return folder;
}

static BOOL open_control_panel(const WCHAR *applet)
{
    WCHAR path[MAX_PATH];
    UINT length = GetSystemDirectoryW(path, ARRAYSIZE(path));
    if (!length || length + ARRAYSIZE(L"\\control.exe") > ARRAYSIZE(path)) return FALSE;
    lstrcatW(path, L"\\control.exe");
    return (INT_PTR)ShellExecuteW(NULL, L"open", path, applet, NULL, SW_SHOWNORMAL) > 32;
}

static void open_system_link(int index)
{
    const SystemLink *link = &systemLinks[index];
    hide_menu();
    BOOL opened = FALSE;
    if (index == APPWIZ_LINK) {
        opened = open_control_panel(L"appwiz.cpl");
    } else if (link->method) {
        opened = SUCCEEDED(shell_dialog(link->method));
    } else {
        LPITEMIDLIST folder = system_folder(index);
        if (folder) {
            SHELLEXECUTEINFOW run = {0};
            run.cbSize = sizeof(run);
            run.fMask = SEE_MASK_IDLIST;
            run.lpIDList = folder;
            run.nShow = SW_SHOWNORMAL;
            opened = ShellExecuteExW(&run);
            CoTaskMemFree(folder);
        }
    }
    if (!opened) MessageBoxW(NULL, tr(link->label, link->russianLabel), tr(L"Could not open system shortcut", L"Не удалось открыть системный ярлык"), MB_ICONERROR);
}

static void session_action(BOOL logoff)
{
    hide_menu();
    if (!logoff) {
        if (FAILED(shell_dialog(L"ShutdownWindows")))
            MessageBoxW(NULL, tr(L"Could not open the Windows power dialog.", L"Не удалось открыть окно выключения Windows."), L"StartXP", MB_ICONERROR);
        return;
    }
    /* Windows XP's shell selects the dialog and available actions for this session. */
    typedef int (WINAPI *LogoffDialog)(HWND);
    HMODULE shell = GetModuleHandleW(L"shell32.dll");
    LogoffDialog showLogoff = shell ?
        (LogoffDialog)(void *)GetProcAddress(shell, MAKEINTRESOURCEA(54)) : NULL;
    if (showLogoff)
        showLogoff(NULL);
    else
        MessageBoxW(NULL, tr(L"Could not open the Windows logoff dialog.", L"Не удалось открыть окно выхода из Windows."), L"StartXP", MB_ICONERROR);
}

static void load_system_icons(void)
{
    for (size_t i = 0; i < ARRAYSIZE(systemLinks); ++i) {
        LPITEMIDLIST folder = system_folder((int)i);
        SHFILEINFOW info;
        if (folder && SHGetFileInfoW((LPCWSTR)folder, 0, &info, sizeof(info),
                                    SHGFI_PIDL | SHGFI_ICON | SHGFI_SMALLICON))
            systemIcons[i] = info.hIcon;
        CoTaskMemFree(folder);
    }
    WCHAR path[MAX_PATH];
    UINT length = GetSystemDirectoryW(path, ARRAYSIZE(path));
    if (length && length + 12 < ARRAYSIZE(path)) {
        lstrcatW(path, L"\\appwiz.cpl");
        ExtractIconExW(path, 0, NULL, &systemIcons[APPWIZ_LINK], 1);
        path[length] = 0;
        lstrcatW(path, L"\\shell32.dll");
        if (!systemIcons[SEARCH_LINK]) ExtractIconExW(path, -23, NULL, &systemIcons[SEARCH_LINK], 1);
        if (!systemIcons[RUN_LINK]) ExtractIconExW(path, -25, NULL, &systemIcons[RUN_LINK], 1);
    }
    if (!viewIcons[CATEGORY]) {
        SHFILEINFOW info;
        if (SHGetFileInfoW(L"Folder", FILE_ATTRIBUTE_DIRECTORY, &info, sizeof(info),
                           SHGFI_USEFILEATTRIBUTES | SHGFI_ICON | SHGFI_SMALLICON))
            viewIcons[CATEGORY] = info.hIcon;
    }
}

static HBITMAP load_luna_bitmap(const WCHAR *name)
{
    WCHAR path[MAX_PATH];
    const WCHAR suffix[] = L"\\Resources\\Themes\\Luna\\luna.msstyles";
    UINT length = GetWindowsDirectoryW(path, ARRAYSIZE(path));
    if (!length || length + ARRAYSIZE(suffix) > ARRAYSIZE(path)) return NULL;
    lstrcatW(path, suffix);
    HMODULE style = LoadLibraryExW(path, NULL, LOAD_LIBRARY_AS_DATAFILE);
    if (!style) return NULL;
    HBITMAP image = LoadBitmapW(style, name);
    FreeLibrary(style);
    return image;
}

static BOOL valid_session_size(SIZE size)
{
    return size.cx > 0 && size.cx <= 288 && size.cx % 3 == 0 &&
           size.cy > 0 && size.cy <= 96;
}

static SIZE session_resource_size(HMODULE style, int state)
{
    SIZE size = {0};
    WCHAR name[MAX_PATH];
    if (FAILED(GetThemeFilename(theme, SPP_LOGOFFBUTTONS, state, TMT_IMAGEFILE,
                                name, ARRAYSIZE(name))))
        return size;
    /* XP .msstyles encode relative image filenames as bitmap resource names. */
    for (WCHAR *c = name; *c; ++c)
        if (*c == L'\\' || *c == L'/' || *c == L'.') *c = L'_';
    CharUpperBuffW(name, lstrlenW(name));
    HBITMAP bitmap = LoadBitmapW(style, name);
    if (bitmap) {
        BITMAP info;
        if (GetObjectW(bitmap, sizeof(info), &info))
            size = (SIZE){info.bmWidth, info.bmHeight};
        DeleteObject(bitmap);
    }
    return size;
}

static HBITMAP load_classic_session_strip(HMODULE explorer, int id)
{
    HBITMAP source = LoadBitmapW(explorer, MAKEINTRESOURCEW(id));
    if (!source) return NULL;
    BITMAP dimensions;
    HBITMAP image = NULL;
    if (GetObjectW(source, sizeof(dimensions), &dimensions) &&
        valid_session_size((SIZE){dimensions.bmWidth, dimensions.bmHeight})) {
        int width = dimensions.bmWidth, height = dimensions.bmHeight;
        BITMAPINFO format = {0};
        format.bmiHeader.biSize = sizeof(format.bmiHeader);
        format.bmiHeader.biWidth = width;
        format.bmiHeader.biHeight = -height;
        format.bmiHeader.biPlanes = 1;
        format.bmiHeader.biBitCount = 32;
        format.bmiHeader.biCompression = BI_RGB;
        DWORD *pixels = NULL;
        image = CreateDIBSection(classicSessionDC, &format, DIB_RGB_COLORS, (void **)&pixels, NULL, 0);
        if (image && GetDIBits(classicSessionDC, source, 0, height, pixels, &format, DIB_RGB_COLORS) == height) {
            /* The white margins are transparent. Keep the white key and power
               symbols inside each tile opaque. AlphaBlend expects premultiplied RGB. */
            int cell = width / 3;
            for (int y = 0; y < height; ++y) {
                for (int tile = 0; tile < 3; ++tile) {
                    DWORD *row = pixels + y * width + tile * cell;
                    int left = 0, right = cell;
                    while (left < right && (row[left] & 0xffffff) == 0xffffff) row[left++] = 0;
                    while (right > left && (row[right - 1] & 0xffffff) == 0xffffff) row[--right] = 0;
                    for (int x = left; x < right; ++x) row[x] |= 0xff000000;
                }
            }
        } else if (image) {
            DeleteObject(image);
            image = NULL;
        }
    }
    DeleteObject(source);
    return image;
}

static void load_classic_session_buttons(void)
{
    WCHAR path[MAX_PATH];
    const WCHAR suffix[] = L"\\explorer.exe";
    UINT length = GetWindowsDirectoryW(path, ARRAYSIZE(path));
    if (!length || length > ARRAYSIZE(path) - ARRAYSIZE(suffix)) return;
    lstrcatW(path, suffix);
    HMODULE explorer = LoadLibraryExW(path, NULL, LOAD_LIBRARY_AS_DATAFILE);
    if (!explorer) return;
    classicSessionDC = CreateCompatibleDC(NULL);
    if (classicSessionDC) {
        classicSessionImages[0] = load_classic_session_strip(explorer, 7010);
        classicSessionImages[1] = load_classic_session_strip(explorer, 7011);
    }
    FreeLibrary(explorer);
}

static BOOL draw_classic_session_icon(HDC dc, RECT row, int index, BOOL hot)
{
    HBITMAP image = classicSessionImages[hot];
    if (!image && hot) image = classicSessionImages[0];
    if (!image) return FALSE;
    BITMAP dimensions;
    if (!GetObjectW(image, sizeof(dimensions), &dimensions)) return FALSE;
    int cell = dimensions.bmWidth / 3, height = dimensions.bmHeight;
    HBITMAP old = SelectObject(classicSessionDC, image);
    if (!old) return FALSE;
    int x = row.left + (row.right - row.left - cell) / 2;
    int y = row.top + (row.bottom - row.top - height) / 2;
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    BOOL painted = AlphaBlend(dc, x, y, cell, height,
                              classicSessionDC, cell * index, 0, cell, height, blend);
    SelectObject(classicSessionDC, old);
    return painted;
}

static void measure_session_buttons(void)
{
    memset(sessionSizes, 0, sizeof(sessionSizes));
    sessionWidth = 38;
    sessionHeight = 26;
    footerHeight = FOOTER_HEIGHT;
    if (!theme) {
        load_classic_session_buttons();
        return;
    }

    WCHAR path[MAX_PATH];
    HMODULE style = NULL;
    if (SUCCEEDED(GetCurrentThemeName(path, ARRAYSIZE(path), NULL, 0, NULL, 0)))
        style = LoadLibraryExW(path, NULL, LOAD_LIBRARY_AS_DATAFILE);
    HDC dc = GetDC(window);
    for (int state = SPLS_NORMAL; state <= SPLS_PRESSED; ++state) {
        PROPERTYORIGIN origin;
        if (state == SPLS_PRESSED &&
            SUCCEEDED(GetThemePropertyOrigin(theme, SPP_LOGOFFBUTTONS, state, TMT_IMAGEFILE, &origin)) &&
            origin != PO_STATE)
            continue;
        SIZE size = style ? session_resource_size(style, state) : (SIZE){0};
        if (!valid_session_size(size) &&
            (!dc || FAILED(GetThemePartSize(theme, dc, SPP_LOGOFFBUTTONS, state, NULL, TS_TRUE, &size))))
            continue;
        if (valid_session_size(size)) {
            sessionSizes[state] = size;
            sessionWidth = max(sessionWidth, size.cx / 3 + 8);
            sessionHeight = max(sessionHeight, size.cy + 2);
        }
    }
    if (dc) ReleaseDC(window, dc);
    if (style) FreeLibrary(style);
    footerHeight = max(FOOTER_HEIGHT, sessionHeight + 18);
}

static BOOL draw_session_strip(HDC dc, RECT row, int index, int state)
{
    SIZE size = sessionSizes[state];
    if (!size.cx) return FALSE;
    int cell = size.cx / 3;
    int x = row.left + (row.right - row.left - cell) / 2;
    int y = row.top + (row.bottom - row.top - size.cy) / 2;
    RECT clip = {x, y, x + cell, y + size.cy};
    if (!IntersectRect(&clip, &clip, &row)) return FALSE;
    RECT image = {x - cell * index, y, x - cell * index + size.cx, y + size.cy};
    return SUCCEEDED(DrawThemeBackground(theme, dc, SPP_LOGOFFBUTTONS, state, &image, &clip));
}

static void paint_session_icon(HDC dc, RECT row, BOOL logoff, int state)
{
    int index = logoff ? 1 : 2;
    if (!theme && draw_classic_session_icon(dc, row, index, state != SPLS_NORMAL)) return;
    if (draw_session_strip(dc, row, index, state) ||
        (state == SPLS_PRESSED && draw_session_strip(dc, row, index, SPLS_HOT)) ||
        (state != SPLS_NORMAL && draw_session_strip(dc, row, index, SPLS_NORMAL)))
        return;

    /* Classic/partial themes still have usable commands without Luna assets. */
    COLORREF ink = GetSysColor(state == SPLS_NORMAL ? COLOR_BTNTEXT : COLOR_HIGHLIGHTTEXT);
    if (state != SPLS_NORMAL) FillRect(dc, &row, GetSysColorBrush(COLOR_HIGHLIGHT));
    HPEN pen = CreatePen(PS_SOLID, 2, ink);
    if (!pen) return;
    HPEN old = SelectObject(dc, pen);
    int x = (row.left + row.right) / 2, y = (row.top + row.bottom) / 2;
    if (logoff) {
        MoveToEx(dc, x - 1, y - 7, NULL);
        LineTo(dc, x - 7, y - 7);
        LineTo(dc, x - 7, y + 7);
        LineTo(dc, x - 1, y + 7);
        MoveToEx(dc, x - 4, y, NULL);
        LineTo(dc, x + 7, y);
        MoveToEx(dc, x + 3, y - 4, NULL);
        LineTo(dc, x + 7, y);
        LineTo(dc, x + 3, y + 4);
    } else {
        Arc(dc, x - 7, y - 6, x + 8, y + 8, x - 4, y - 6, x + 4, y - 6);
        MoveToEx(dc, x, y - 8, NULL);
        LineTo(dc, x, y + 1);
    }
    SelectObject(dc, old);
    DeleteObject(pen);
}

static LRESULT CALLBACK action_hover(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                     UINT_PTR subclass, DWORD_PTR data)
{
    if (message == WM_ERASEBKGND) return 1;

    if (data && message == WM_LBUTTONDOWN)
        SendMessageW(window, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
    if (message == WM_MOUSEMOVE && hoveredAction != hwnd) {
        TRACKMOUSEEVENT tracking = {sizeof(tracking), TME_LEAVE, hwnd, 0};
        if (TrackMouseEvent(&tracking)) {
            if (hoveredAction) InvalidateRect(hoveredAction, NULL, FALSE);
            hoveredAction = hwnd;
            InvalidateRect(hwnd, NULL, FALSE);
        }
    } else if (message == WM_MOUSELEAVE || message == WM_SHOWWINDOW || message == WM_NCDESTROY) {
        if (hoveredAction == hwnd) {
            hoveredAction = NULL;
            if (message == WM_MOUSELEAVE) InvalidateRect(hwnd, NULL, FALSE);
        }
        if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, action_hover, subclass);
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

static void render_action(const DRAWITEMSTRUCT *draw)
{
    const BOOL power = draw->CtlID == SESSION_LOGOFF || draw->CtlID == SESSION_SHUTDOWN;
    const int link = power ? -1 : (int)draw->CtlID - SYSTEM_FIRST;
    BOOL footerLink = !power && !sidebar_visible() && footer_link_slot(link) >= 0;
    BOOL hoveredButton = hoveredAction == draw->hwndItem;
    BOOL active = hoveredButton || (draw->itemState & (ODS_SELECTED | ODS_FOCUS));
    RECT bounds = draw->rcItem;
    HDC dc = draw->hDC;
    int part = power || footerLink ? SPP_LOGOFF : SPP_PLACESLIST;
    COLORREF text = placesText;
    POINT origin = {0, 0};
    MapWindowPoints(draw->hwndItem, window, &origin, 1);
    RECT band = menu_band(part);
    OffsetRect(&band, -origin.x, -origin.y);
    int saved = SaveDC(dc);
    if (saved) {
        IntersectClipRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom);
        draw_panel(dc, band, part, COLOR_BTNFACE);
        RestoreDC(dc, saved);
    } else {
        FillRect(dc, &bounds, GetSysColorBrush(COLOR_BTNFACE));
    }
    if (power) {
        int state = draw->itemState & ODS_SELECTED ? SPLS_PRESSED :
                    hoveredButton || (draw->itemState & ODS_HOTLIGHT) ? SPLS_HOT : SPLS_NORMAL;
        paint_session_icon(dc, bounds, draw->CtlID == SESSION_LOGOFF, state);
        if ((draw->itemState & ODS_FOCUS) && !(draw->itemState & ODS_NOFOCUSRECT) &&
            !(SendMessageW(draw->hwndItem, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
            InflateRect(&bounds, -2, -1);
            DrawFocusRect(dc, &bounds);
        }
        return;
    }
    if (active) {
        FillRect(dc, &bounds, GetSysColorBrush(COLOR_HIGHLIGHT));
        text = GetSysColor(COLOR_HIGHLIGHTTEXT);
    }
    int x = footerLink ? (bounds.left + bounds.right - 16) / 2 : bounds.left + 7;
    int y = (bounds.top + bounds.bottom - 16) / 2;
    if (systemIcons[link]) {
        DrawIconEx(dc, x, y, systemIcons[link], 16, 16, 0, NULL, DI_NORMAL);
    } else if (link != SEARCH_LINK && link != RUN_LINK) {
        DrawIconEx(dc, x, y, LoadIconW(NULL, IDI_APPLICATION), 16, 16, 0, NULL, DI_NORMAL);
    }
    if (footerLink) return;
    WCHAR label[64];
    GetWindowTextW(draw->hwndItem, label, ARRAYSIZE(label));
    HFONT previous = SelectObject(dc, link < 2 && headingFont ? headingFont : menuFont);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, text);
    bounds.left += 29;
    bounds.right -= 3;
    DrawTextW(dc, label, -1, &bounds, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, previous);
}

static void load_view_icons(void)
{
    HWND toolbar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL, WS_CHILD, 0, 0, 0, 0,
                                  window, NULL, GetModuleHandleW(NULL), NULL);
    if (!toolbar) return;
    SendMessageW(toolbar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    LRESULT viewBase = SendMessageW(toolbar, TB_LOADIMAGES, IDB_VIEW_SMALL_COLOR, (LPARAM)HINST_COMMCTRL);
    if (viewBase >= 0) {
        HIMAGELIST icons = (HIMAGELIST)SendMessageW(toolbar, TB_GETIMAGELIST, 0, 0);
        const int indexes[] = {VIEW_LARGEICONS, VIEW_LIST, VIEW_SMALLICONS};
        if (icons)
            for (size_t i = 0; i < ARRAYSIZE(indexes); ++i)
                viewIcons[i] = ImageList_GetIcon(icons, (int)viewBase + indexes[i], ILD_TRANSPARENT);
    }
    LRESULT historyBase = SendMessageW(toolbar, TB_LOADIMAGES, IDB_HIST_SMALL_COLOR, (LPARAM)HINST_COMMCTRL);
    HIMAGELIST history = (HIMAGELIST)SendMessageW(toolbar, TB_GETIMAGELIST, 0, 0);
    if (history && historyBase >= 0)
        backIcon = ImageList_GetIcon(history, (int)historyBase + HIST_BACK, ILD_TRANSPARENT);
    DestroyWindow(toolbar);
}

static BOOL read_fold_glyph(HDC dc, int x, int y, WORD rows[FOLD_GLYPH_SIZE])
{
    unsigned ink = 0;
    for (int row = 0; row < FOLD_GLYPH_SIZE; ++row) {
        rows[row] = 0;
        for (int column = 0; column < FOLD_GLYPH_SIZE; ++column) {
            COLORREF color = GetPixel(dc, x + column, y + row);
            if (color != CLR_INVALID &&
                GetRValue(color) + GetGValue(color) + GetBValue(color) < 340) {
                rows[row] |= (WORD)(1u << column);
                ++ink;
            }
        }
    }
    return ink > 0 && ink < FOLD_GLYPH_SIZE * FOLD_GLYPH_SIZE / 2;
}

static BOOL load_theme_fold_glyph(HDC dc, int part, WORD rows[FOLD_GLYPH_SIZE])
{
    SIZE size;
    if (!explorerTheme ||
        FAILED(GetThemePartSize(explorerTheme, dc, part, 1, NULL, TS_TRUE, &size)) ||
        size.cx < FOLD_GLYPH_SIZE || size.cy < FOLD_GLYPH_SIZE || size.cx > 48 || size.cy > 48)
        return FALSE;
    RECT rect = {0, 0, size.cx, size.cy};
    FillRect(dc, &rect, GetStockObject(WHITE_BRUSH));
    return draw_theme(explorerTheme, dc, part, 1, &rect) &&
           read_fold_glyph(dc, (size.cx - FOLD_GLYPH_SIZE) / 2,
                           (size.cy - FOLD_GLYPH_SIZE) / 2, rows);
}

static void load_fold_glyphs(void)
{
    HDC screen = GetDC(window);
    if (!screen) return;
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP buffer = dc ? CreateCompatibleBitmap(screen, 48, 48) : NULL;
    ReleaseDC(window, screen);
    HBITMAP previous = buffer ? SelectObject(dc, buffer) : NULL;
    if (previous) {
        const int parts[] = {EBP_NORMALGROUPEXPAND, EBP_NORMALGROUPCOLLAPSE};
        const WCHAR *names[] = {L"BLUE_NORMALGROUPEXPAND_BMP", L"BLUE_NORMALGROUPCOLLAPSE_BMP"};
        for (size_t i = 0; i < ARRAYSIZE(parts); ++i) {
            foldGlyphAvailable[i] = load_theme_fold_glyph(dc, parts[i], foldGlyph[i]);
            if (foldGlyphAvailable[i]) continue;
            HBITMAP fallback = load_luna_bitmap(names[i]);
            BITMAP bitmap;
            if (fallback && GetObjectW(fallback, sizeof(bitmap), &bitmap) &&
                bitmap.bmWidth >= FOLD_GLYPH_SIZE && bitmap.bmHeight >= bitmap.bmWidth) {
                HBITMAP old = SelectObject(dc, fallback);
                if (old) {
                    int inset = (bitmap.bmWidth - FOLD_GLYPH_SIZE) / 2;
                    foldGlyphAvailable[i] = read_fold_glyph(dc, inset, inset, foldGlyph[i]);
                    SelectObject(dc, old);
                }
            }
            if (fallback) DeleteObject(fallback);
        }
        SelectObject(dc, previous);
    }
    if (buffer) DeleteObject(buffer);
    if (dc) DeleteDC(dc);
}

static void render_folder_caption_button(const DRAWITEMSTRUCT *draw)
{
    HDC dc = draw->hDC;
    RECT bounds = draw->rcItem;
    POINT origin = {0, 0};
    MapWindowPoints(draw->hwndItem, folderCard, &origin, 1);
    RECT caption = folder_caption_bounds(client(folderCard).right);
    OffsetRect(&caption, -origin.x, -origin.y);
    COLORREF ink = paint_folder_caption(dc, caption);
    BOOL pressed = (draw->itemState & ODS_SELECTED) != 0;
    BOOL hot = hoveredAction == draw->hwndItem || (draw->itemState & ODS_HOTLIGHT);
    if (draw->CtlID == FOLDER_CLOSE) {
        int state = pressed ? CBS_PUSHED : hot ? CBS_HOT : CBS_NORMAL;
        if (!draw_folder_window_part(dc, WP_SMALLCLOSEBUTTON, state, &bounds)) {
            RECT glyph = bounds;
            DrawFrameControl(dc, &glyph, DFC_CAPTION, DFCS_CAPTIONCLOSE | (pressed ? DFCS_PUSHED : 0));
        }
    } else {
        if (pressed || hot) {
            FillRect(dc, &bounds, GetSysColorBrush(COLOR_HIGHLIGHT));
            ink = GetSysColor(COLOR_HIGHLIGHTTEXT);
        }
        HPEN pen = CreatePen(PS_SOLID, 1, ink);
        if (pen) {
            HPEN old = SelectObject(dc, pen);
            int x = (bounds.left + bounds.right) / 2 + pressed;
            int y = (bounds.top + bounds.bottom) / 2 + pressed;
            MoveToEx(dc, x + 5, y, NULL);
            LineTo(dc, x - 5, y);
            MoveToEx(dc, x, y - 4, NULL);
            LineTo(dc, x - 4, y);
            LineTo(dc, x + 1, y + 5);
            SelectObject(dc, old);
            DeleteObject(pen);
        }
    }
    if ((draw->itemState & ODS_FOCUS) && !(draw->itemState & ODS_NOFOCUSRECT) &&
        !(SendMessageW(draw->hwndItem, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
        InflateRect(&bounds, -2, -2);
        DrawFocusRect(dc, &bounds);
    }
}

static void render_utility(const DRAWITEMSTRUCT *draw)
{
    if (!folderPage && (draw->CtlID == FOLDER_BACK || draw->CtlID == FOLDER_CLOSE)) {
        render_folder_caption_button(draw);
        return;
    }
    HDC dc = draw->hDC;
    RECT bounds = draw->rcItem;
    BOOL footer = draw->CtlID == OPTIONS;
    BOOL back = draw->CtlID == FOLDER_BACK;
    HWND panel = footer ? window : content;
    RECT background = footer ? menu_band(SPP_LOGOFF) : program_background(content);
    POINT origin = {0, 0};
    MapWindowPoints(draw->hwndItem, panel, &origin, 1);
    OffsetRect(&background, -origin.x, -origin.y);
    int part = footer ? SPP_LOGOFF : SPP_PROGLIST;
    if (back) FillRect(dc, &bounds, GetSysColorBrush(COLOR_WINDOW));
    else draw_panel(dc, background, part, footer ? COLOR_BTNFACE : COLOR_WINDOW);

    BOOL hot = hoveredAction == draw->hwndItem;
    BOOL fold = draw->CtlID == PINS_TOGGLE;
    unsigned glyph = pinsExpanded ? 1 : 0;
    HICON icon = fold ? NULL : back ? backIcon : footer ? settingsIcon : viewIcons[viewMode];
    int iconWidth = icon ? 16 : fold && foldGlyphAvailable[glyph] ? FOLD_GLYPH_SIZE : 0;
    int gap = iconWidth ? (footer ? 4 : 5) : 0;
    WCHAR label[64];
    GetWindowTextW(draw->hwndItem, label, ARRAYSIZE(label));
    HFONT previous = SelectObject(dc, menuFont);
    COLORREF color = back ? GetSysColor(COLOR_WINDOWTEXT) : panel_text(part, footer ? COLOR_BTNTEXT : COLOR_WINDOWTEXT);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);

    SIZE size = {0};
    GetTextExtentPoint32W(dc, label, lstrlenW(label), &size);
    int left = bounds.left + 5;
    if (!footer && !back) left = max(left, bounds.right - 5 - size.cx - iconWidth - gap);
    RECT text = bounds;
    text.left = left + (fold ? 0 : iconWidth + gap);
    text.right -= footer ? 3 : 5;
    if (fold) text.right -= iconWidth + gap;
    int x = fold ? text.right + gap : left;
    int y = (bounds.top + bounds.bottom - iconWidth) / 2;
    if (icon) {
        DrawIconEx(dc, x, y, icon, 16, 16, 0, NULL, DI_NORMAL);
    } else if (fold && iconWidth) {
        for (int row = 0; row < FOLD_GLYPH_SIZE; ++row)
            for (int column = 0; column < FOLD_GLYPH_SIZE; ++column)
                if (foldGlyph[glyph][row] & (1u << column))
                    SetPixelV(dc, x + column, y + row, color);
    }
    DrawTextW(dc, label, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (size.cy > 0) {
        int top = (text.top + text.bottom - size.cy) / 2;
        int right = min(text.right, text.left + size.cx);
        if (hot) {
            RECT underline = {text.left, top + size.cy - 1, right, top + size.cy};
            fill_color(dc, &underline, color);
        }
        if ((draw->itemState & ODS_FOCUS) && !(draw->itemState & ODS_NOFOCUSRECT) &&
            !(SendMessageW(draw->hwndItem, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
            RECT focus = {text.left - 1, top - 1, right + 1, top + size.cy + 1};
            DrawFocusRect(dc, &focus);
        }
    }
    SelectObject(dc, previous);
}

static void paint_button(const DRAWITEMSTRUCT *draw, BOOL utility)
{
    DRAWITEMSTRUCT buffered = *draw;
    buffered.hDC = begin_buffer(&actionBuffer, draw->hDC, draw->rcItem);
    if (utility) render_utility(&buffered);
    else render_action(&buffered);
    end_buffer(&actionBuffer, draw->hDC, buffered.hDC, draw->rcItem);
}

static BOOL is_footer_button(HWND child)
{
    if (child == options || child == logoffButton || child == shutdownButton) return TRUE;
    int id = GetDlgCtrlID(child);
    return !sidebar_visible() && id >= SYSTEM_FIRST &&
           id < SYSTEM_FIRST + (int)ARRAYSIZE(systemButtons) && footer_link_slot(id - SYSTEM_FIRST) >= 0;
}

/* StartXP paints the footer as a single surface. Its child buttons still
   handle mouse and keyboard input and can repaint individually on interaction. */
static BOOL paint_footer(HDC screen, HDC base, RECT band)
{
    if (!RectVisible(screen, &band)) return FALSE;
    HDC dc = begin_buffer(&footerBuffer, screen, band);
    if (dc == screen) return FALSE;
    BOOL copied = BitBlt(dc, band.left, band.top, band.right - band.left, band.bottom - band.top,
                         base, band.left, band.top, SRCCOPY);
    if (copied) {
        for (HWND button = GetWindow(window, GW_CHILD); button; button = GetWindow(button, GW_HWNDNEXT)) {
            if (!IsWindowVisible(button) || !is_footer_button(button)) continue;
            RECT bounds;
            if (!GetWindowRect(button, &bounds)) continue;
            MapWindowPoints(NULL, window, (POINT *)&bounds, 2);
            int saved = SaveDC(dc);
            if (!saved) continue;
            OffsetViewportOrgEx(dc, bounds.left, bounds.top, NULL);
            RECT item = {0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top};
            IntersectClipRect(dc, 0, 0, item.right, item.bottom);
            LRESULT state = SendMessageW(button, BM_GETSTATE, 0, 0);
            UINT flags = (state & BST_PUSHED ? ODS_SELECTED : 0) | (GetFocus() == button ? ODS_FOCUS : 0);
            DRAWITEMSTRUCT draw = {ODT_BUTTON, (UINT)GetDlgCtrlID(button), 0, ODA_DRAWENTIRE,
                                   flags, button, dc, item, 0};
            if (button == options) render_utility(&draw);
            else render_action(&draw);
            RestoreDC(dc, saved);
        }
        return end_buffer(&footerBuffer, screen, dc, band);
    } else {
        RestoreDC(dc, footerBuffer.saved);
        footerBuffer.saved = 0;
    }
    return FALSE;
}

static void clip_launcher_children(HDC dc, BOOL footerComposed)
{
    for (HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (!IsWindowVisible(child) || (footerComposed && is_footer_button(child))) continue;
        RECT bounds;
        if (!GetWindowRect(child, &bounds)) continue;
        MapWindowPoints(NULL, window, (POINT *)&bounds, 2);
        ExcludeClipRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom);
    }
}

static void close_theme(void)
{
    clear_panel_cache();
    for (size_t i = 0; i < ARRAYSIZE(classicSessionImages); ++i) {
        if (classicSessionImages[i]) DeleteObject(classicSessionImages[i]);
        classicSessionImages[i] = NULL;
    }
    if (classicSessionDC) DeleteDC(classicSessionDC);
    classicSessionDC = NULL;
    if (theme) CloseThemeData(theme);
    if (explorerTheme) CloseThemeData(explorerTheme);
    if (folderWindowTheme) CloseThemeData(folderWindowTheme);
    if (ownsMenuFont) DeleteObject(menuFont);
    if (headingFont) DeleteObject(headingFont);
    if (folderFont) DeleteObject(folderFont);
    if (folderCaptionFont) DeleteObject(folderCaptionFont);
    if (accountFont) DeleteObject(accountFont);
}

static void load_theme(void)
{
    close_theme();
    ++themeRevision;
    theme = OpenThemeData(window, L"StartPanel");
    measure_session_buttons();
    explorerTheme = OpenThemeData(content, L"ExplorerBar");
    folderWindowTheme = OpenThemeData(folderCard, L"Window");
    load_fold_glyphs();
    accountHeight = XP_ACCOUNT_HEIGHT;
    RECT nativeHeader;
    if (theme && SUCCEEDED(GetThemeRect(theme, SPP_USERPANE, 0, TMT_DEFAULTPANESIZE, &nativeHeader))) {
        int height = nativeHeader.bottom - nativeHeader.top;
        if (height >= XP_ACCOUNT_HEIGHT && height <= 96)
            accountHeight = height;
    }
    placesText = panel_text(SPP_PLACESLIST, COLOR_BTNTEXT);
    COLORREF programBackground = theme_sample(SPP_PROGLIST, COLOR_WINDOW);
    groupColor = mix_colors(programBackground, GetSysColor(COLOR_HIGHLIGHT), 13);
    COLORREF border = GetSysColor(COLOR_HIGHLIGHT);
    COLORREF themedBorder;
    if (theme && SUCCEEDED(GetThemeColor(theme, SPP_PROGLIST, 0, TMT_BORDERCOLOR, &themedBorder)))
        border = themedBorder;
    groupFrameColor = mix_colors(programBackground, border, 70);

    NONCLIENTMETRICSW metrics = {0};
    metrics.cbSize = sizeof(metrics);
    LOGFONTW font = {0};
    menuFont = NULL;
    ownsMenuFont = FALSE;
    headingFont = NULL;
    folderFont = NULL;
    folderCaptionFont = NULL;
    cardFrameX = max(1, GetSystemMetrics(SM_CXSIZEFRAME));
    cardFrameY = max(1, GetSystemMetrics(SM_CYSIZEFRAME));
    cardCaptionHeight = max(16, GetSystemMetrics(SM_CYSMCAPTION));
    cardCaptionButton.cx = max(12, GetSystemMetrics(SM_CXSMSIZE));
    cardCaptionButton.cy = max(12, min(cardCaptionHeight, GetSystemMetrics(SM_CYSMSIZE)));
    accountFont = NULL;
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0)) {
        folderCaptionFont = CreateFontIndirectW(&metrics.lfSmCaptionFont);
        font = metrics.lfMenuFont;
        menuFont = CreateFontIndirectW(&font);
        ownsMenuFont = menuFont != NULL;
        font.lfWeight = FW_BOLD;
        headingFont = CreateFontIndirectW(&font);
        font.lfHeight = font.lfHeight < 0 ? font.lfHeight - 3 : font.lfHeight + 3;
        folderFont = CreateFontIndirectW(&font);
    }
    HDC dc = GetDC(window);
    if (dc) {
        LOGFONTW account = {0};
        if (!theme || FAILED(GetThemeFont(theme, dc, SPP_USERPANE, 0, TMT_FONT, &account)) ||
            !account.lfFaceName[0]) {
            account.lfHeight = -MulDiv(14, GetDeviceCaps(dc, LOGPIXELSY), 72);
            account.lfWeight = FW_MEDIUM;
            lstrcpyW(account.lfFaceName, L"Franklin Gothic Medium");
        }
        accountFont = CreateFontIndirectW(&account);
        ReleaseDC(window, dc);
    }
    if (!menuFont) menuFont = GetStockObject(DEFAULT_GUI_FONT);
    HWND controls[] = {search, view, pinsToggle, options, folderBack, folderClose, folderList};
    for (size_t i = 0; i < ARRAYSIZE(systemButtons); ++i)
        if (systemButtons[i]) SendMessageW(systemButtons[i], WM_SETFONT, (WPARAM)menuFont, TRUE);
    ListView_SetBkColor(folderList, GetSysColor(COLOR_WINDOW));
    ListView_SetTextBkColor(folderList, CLR_NONE);
    ListView_SetTextColor(folderList, GetSysColor(COLOR_WINDOWTEXT));
    for (size_t i = 0; i < ARRAYSIZE(controls); ++i)
        if (controls[i]) SendMessageW(controls[i], WM_SETFONT, (WPARAM)menuFont, TRUE);
    RedrawWindow(window, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

typedef struct {
    int control;
    const WCHAR *key;
    int *value;
    UINT minimum, maximum;
} NumberSetting;

static NumberSetting settingsFields[] = {
    {IDC_MENU_WIDTH, L"Width", &menuWidth, 420, 1200},
    {IDC_MENU_HEIGHT, L"Height", &menuHeight, 380, 1000},
    {IDC_TILE_WIDTH, L"TileWidth", &tileWidth, 64, 160},
    {IDC_ICON_SIZE, L"IconSize", &iconSize, 16, 48},
    {IDC_RADIUS, L"Radius", &cornerRadius, 0, 20},
    {IDC_PIN_HEIGHT, L"PinnedHeight", &pinnedHeight, 0, 190}
};

static const WCHAR runKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const WCHAR runValue[] = L"StartXP";

static BOOL startup_enabled(void)
{
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, runKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return FALSE;
    DWORD type = 0, size = 0;
    LONG result = RegQueryValueExW(key, runValue, NULL, &type, NULL, &size);
    RegCloseKey(key);
    return result == ERROR_SUCCESS && type == REG_SZ && size > sizeof(WCHAR);
}

static BOOL set_startup(BOOL enabled)
{
    HKEY key;
    LONG error = RegOpenKeyExW(HKEY_CURRENT_USER, runKey, 0, KEY_SET_VALUE, &key);
    if (!enabled && error == ERROR_FILE_NOT_FOUND) return TRUE;
    if (enabled && error == ERROR_FILE_NOT_FOUND)
        error = RegCreateKeyExW(HKEY_CURRENT_USER, runKey, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL);
    if (error != ERROR_SUCCESS) return FALSE;
    if (enabled) {
        WCHAR path[MAX_PATH], command[MAX_PATH + 16];
        DWORD length = GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
        if (!length || length >= ARRAYSIZE(path)) {
            RegCloseKey(key);
            return FALSE;
        }
        wsprintfW(command, L"\"%s\" --startup", path);
        error = RegSetValueExW(key, runValue, 0, REG_SZ, (const BYTE *)command,
                               (lstrlenW(command) + 1) * sizeof(WCHAR));
    } else {
        error = RegDeleteValueW(key, runValue);
        if (error == ERROR_FILE_NOT_FOUND) error = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return error == ERROR_SUCCESS;
}

static void update_sidebar_checkboxes(HWND dialog)
{
    BOOL sidebar = IsDlgButtonChecked(dialog, IDC_SHOW_LINKS) == BST_CHECKED;
    for (size_t i = 0; i < ARRAYSIZE(systemLinks); ++i)
        EnableWindow(GetDlgItem(dialog, IDC_LINK_FIRST + (int)i), sidebar);
}

static INT_PTR CALLBACK layout_dialog(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (message) {
    case WM_INITDIALOG:
        SendDlgItemMessageW(dialog, IDC_SETTINGS_ICON, STM_SETICON,
                            (WPARAM)LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDI_STARTXP)), 0);
        for (size_t i = 0; i < ARRAYSIZE(systemLinks); ++i) {
            int id = IDC_LINK_FIRST + (int)i;
            SetDlgItemTextW(dialog, id, tr(systemLinks[i].label, systemLinks[i].russianLabel));
            CheckDlgButton(dialog, id, enabledSystemLinks & (1u << i) ? BST_CHECKED : BST_UNCHECKED);
        }
        CheckDlgButton(dialog, IDC_HIDE_UNINSTALLERS, hideUninstallers ? BST_CHECKED : BST_UNCHECKED);
        for (size_t i = 0; i < ARRAYSIZE(settingsFields); ++i) {
            NumberSetting *field = &settingsFields[i];
            SendDlgItemMessageW(dialog, field->control, EM_SETLIMITTEXT, 4, 0);
            SetDlgItemInt(dialog, field->control, (UINT)*field->value, FALSE);
        }
        SendDlgItemMessageW(dialog, IDC_VIEW_MODE, CB_ADDSTRING, 0, (LPARAM)tr(L"Grid", L"Значки"));
        SendDlgItemMessageW(dialog, IDC_VIEW_MODE, CB_ADDSTRING, 0, (LPARAM)tr(L"List", L"Список"));
        SendDlgItemMessageW(dialog, IDC_VIEW_MODE, CB_ADDSTRING, 0, (LPARAM)tr(L"Category", L"Категории"));
        SendDlgItemMessageW(dialog, IDC_VIEW_MODE, CB_SETCURSEL, viewMode, 0);
        CheckDlgButton(dialog, IDC_SHOW_LINKS, showSystemLinks ? BST_CHECKED : BST_UNCHECKED);
        update_sidebar_checkboxes(dialog);
        CheckDlgButton(dialog, IDC_FOLDER_PAGE, folderPage ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, IDC_START_WITH_WINDOWS, startup_enabled() ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_SHOW_LINKS:
            update_sidebar_checkboxes(dialog);
            return TRUE;
        case IDC_ABOUT: {
            const WCHAR *description = tr(
                L"Idea by Daniel Myslivets\nAn improved Start menu",
                L"Автор идеи — Daniel Myslivets\nУлучшенное меню «Пуск»");
            char ansi[256];
            BOOL substituted = FALSE;
            HICON icon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDI_STARTXP));
            if (WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, description, -1,
                                    ansi, sizeof(ansi), NULL, &substituted) && !substituted)
                ShellAboutA(dialog, "StartXP 1.0", ansi, icon);
            else
                ShellAboutW(dialog, L"StartXP 1.0", description, icon);
            return TRUE;
        }
        case IDCANCEL:
        case IDC_EXIT_STARTXP:
            EndDialog(dialog, LOWORD(wParam));
            return TRUE;
        case IDOK: {
            UINT values[ARRAYSIZE(settingsFields)];
            for (size_t i = 0; i < ARRAYSIZE(settingsFields); ++i) {
                BOOL valid;
                NumberSetting *field = &settingsFields[i];
                values[i] = GetDlgItemInt(dialog, field->control, &valid, FALSE);
                if (!valid || values[i] < field->minimum || values[i] > field->maximum) {
                    WCHAR messageText[150];
                    wsprintfW(messageText, tr(L"Enter a value between %u and %u.",
                                              L"Введите значение от %u до %u."),
                              field->minimum, field->maximum);
                    MessageBoxW(dialog, messageText, tr(L"StartXP Settings", L"Настройки StartXP"), MB_ICONINFORMATION);
                    SetFocus(GetDlgItem(dialog, field->control));
                    return TRUE;
                }
            }

            BOOL startup = IsDlgButtonChecked(dialog, IDC_START_WITH_WINDOWS) == BST_CHECKED;
            if (startup != startup_enabled() && !set_startup(startup)) {
                MessageBoxW(dialog, tr(L"Could not change startup for this Windows account.", L"Не удалось изменить автозапуск для этой учётной записи Windows."),
                            tr(L"StartXP Settings", L"Настройки StartXP"), MB_ICONWARNING);
                return TRUE;
            }
            BOOL saved = TRUE;
            for (size_t i = 0; i < ARRAYSIZE(settingsFields); ++i) {
                WCHAR value[16];
                wsprintfW(value, L"%u", values[i]);
                if (!WritePrivateProfileStringW(L"Layout", settingsFields[i].key, value, settings))
                    saved = FALSE;
                *settingsFields[i].value = (int)values[i];
            }
            int selectedMode = (int)SendDlgItemMessageW(dialog, IDC_VIEW_MODE, CB_GETCURSEL, 0, 0);
            if (selectedMode >= GRID && selectedMode <= CATEGORY) viewMode = selectedMode;
            showSystemLinks = IsDlgButtonChecked(dialog, IDC_SHOW_LINKS) == BST_CHECKED;
            enabledSystemLinks = 0;
            for (size_t i = 0; i < ARRAYSIZE(systemLinks); ++i)
                if (IsDlgButtonChecked(dialog, IDC_LINK_FIRST + (int)i) == BST_CHECKED)
                    enabledSystemLinks |= 1u << i;
            WCHAR linkMask[16];
            wsprintfW(linkMask, L"%u", enabledSystemLinks);
            if (!WritePrivateProfileStringW(L"Layout", L"EnabledSystemLinks", linkMask, settings))
                saved = FALSE;
            hideUninstallers = IsDlgButtonChecked(dialog, IDC_HIDE_UNINSTALLERS) == BST_CHECKED;
            if (!WritePrivateProfileStringW(L"Layout", L"HideUninstallers",
                                            hideUninstallers ? L"1" : L"0", settings))
                saved = FALSE;
            folderPage = IsDlgButtonChecked(dialog, IDC_FOLDER_PAGE) == BST_CHECKED;
            if (!WritePrivateProfileStringW(L"Layout", L"FolderPage", folderPage ? L"1" : L"0", settings))
                saved = FALSE;
            if (!WritePrivateProfileStringW(L"Layout", L"View", viewMode == CATEGORY ? L"2" :
                                            viewMode == LIST ? L"1" : L"0", settings))
                saved = FALSE;
            if (!WritePrivateProfileStringW(L"Layout", L"SystemLinks", showSystemLinks ? L"1" : L"0", settings))
                saved = FALSE;
            if (!saved) MessageBoxW(dialog, tr(L"Some settings could not be saved to disk.", L"Не удалось сохранить некоторые настройки."),
                                    tr(L"StartXP Settings", L"Настройки StartXP"), MB_ICONWARNING);
            EndDialog(dialog, IDOK);
            return TRUE;
        }
        default:
            break;
        }
        break;
    }
    return FALSE;
}

static void show_options(void)
{
    int previousIconSize = iconSize;
    hide_menu();
    settingsOpen = TRUE;
    INT_PTR result = DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(russian ? IDD_LAYOUT_RU : IDD_LAYOUT), NULL,
                                     layout_dialog, 0);
    settingsOpen = FALSE;
    if (result == IDC_EXIT_STARTXP) {
        DestroyWindow(window);
        return;
    }
    if (result == -1) MessageBoxW(NULL, tr(L"Could not open StartXP Settings.", L"Не удалось открыть настройки StartXP."), L"StartXP", MB_ICONERROR);
    if (result == IDOK) {
        if (previousIconSize != iconSize) update_catalog();
        else build_previews();
        ListView_SetIconSpacing(folderList, max(tileWidth, 76), iconSize + 42);
        SetWindowTextW(view, view_label());
        layout();
    }
    toggle_menu();
}

static LRESULT CALLBACK search_cue(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                   UINT_PTR subclass, DWORD_PTR data)
{
    (void)data;
    if (message == WM_NCDESTROY)
        RemoveWindowSubclass(hwnd, search_cue, subclass);
    LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
    if (message == WM_PAINT && !GetWindowTextLengthW(hwnd)) {
        HDC dc = GetDC(hwnd);
        if (dc) {
            HFONT oldFont = SelectObject(dc, menuFont);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, mix_colors(GetSysColor(COLOR_WINDOWTEXT), GetSysColor(COLOR_WINDOW), 35));
            RECT rect = client(hwnd);
            SendMessageW(hwnd, EM_GETRECT, 0, (LPARAM)&rect);
            DrawTextW(dc, tr(L"Search programs", L"Поиск программ"), -1, &rect,
                      DT_SINGLELINE | DT_TOP | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(dc, oldFont);
            ReleaseDC(hwnd, dc);
        }
    }
    return result;
}

static HBITMAP load_account_picture(void)
{
    WCHAR path[MAX_PATH];
    const WCHAR suffix[] = L"\\Microsoft\\User Account Pictures\\";
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_COMMON_APPDATA, NULL, SHGFP_TYPE_CURRENT, path)) &&
        lstrlenW(path) + lstrlenW(suffix) + lstrlenW(accountName) + 4 < MAX_PATH) {
        lstrcatW(path, suffix);
        lstrcatW(path, accountName);
        lstrcatW(path, L".bmp");
        HBITMAP picture = LoadImageW(NULL, path, IMAGE_BITMAP, ACCOUNT_PICTURE_SIZE, ACCOUNT_PICTURE_SIZE, LR_LOADFROMFILE | LR_CREATEDIBSECTION);
        if (picture) return picture;
    }
    DWORD length = GetTempPathW(ARRAYSIZE(path), path);
    if (length && length + (DWORD)lstrlenW(accountName) + 4 < ARRAYSIZE(path)) {
        lstrcatW(path, accountName);
        lstrcatW(path, L".bmp");
        return LoadImageW(NULL, path, IMAGE_BITMAP, ACCOUNT_PICTURE_SIZE, ACCOUNT_PICTURE_SIZE, LR_LOADFROMFILE | LR_CREATEDIBSECTION);
    }
    return NULL;
}

static void refresh_account(BOOL refreshPicture)
{
    WCHAR previousName[ARRAYSIZE(accountDisplayName)];
    lstrcpyW(previousName, accountDisplayName);
    WCHAR currentName[ARRAYSIZE(accountName)];
    DWORD length = ARRAYSIZE(currentName);
    if (GetUserNameW(currentName, &length)) lstrcpyW(accountName, currentName);
    lstrcpyW(accountDisplayName, accountName);
    USER_INFO_10 *userInfo = NULL;
    if (NetUserGetInfo(NULL, accountName, 10, (LPBYTE *)&userInfo) == NERR_Success && userInfo) {
        if (userInfo->usri10_full_name && userInfo->usri10_full_name[0])
            lstrcpynW(accountDisplayName, userInfo->usri10_full_name, ARRAYSIZE(accountDisplayName));
        NetApiBufferFree(userInfo);
    }
    if (lstrcmpW(previousName, accountDisplayName)) windowSurfaceValid = FALSE;
    if (!refreshPicture) return;
    HBITMAP picture = load_account_picture();
    if (picture) {
        if (accountPicture) DeleteObject(accountPicture);
        accountPicture = picture;
        windowSurfaceValid = FALSE;
    }
}

static void load_user_assets(void)
{
    refresh_account(TRUE);
    load_system_icons();
    layout();
    InvalidateRect(window, NULL, FALSE);
}

static BOOL open_account_task(BOOL picture)
{
    /* Pass the initial task through the same shell entry point used by XP Explorer. */
    const WCHAR *command = picture ? L"nusrmgr.cpl ,initialTask=ChangePicture" :
                                     L"nusrmgr.cpl ,initialTask=ChangeName";
    typedef BOOL (WINAPI *RunControlPanel)(LPCWSTR, HWND);
    HMODULE shell = GetModuleHandleW(L"shell32.dll");
    RunControlPanel run = shell ? (RunControlPanel)(void *)GetProcAddress(shell, "SHRunControlPanel") : NULL;
    return run ? run(command, NULL) : open_control_panel(command);
}

static BOOL account_context_menu(LPARAM position)
{
    POINT point = {GET_X_LPARAM(position), GET_Y_LPARAM(position)};
    if (point.x == -1 && point.y == -1) return FALSE;
    POINT hit = point;
    ScreenToClient(window, &hit);
    int top = (accountHeight - ACCOUNT_FRAME_SIZE) / 2;
    RECT avatar = {0, top, ACCOUNT_FRAME_SIZE, top + ACCOUNT_FRAME_SIZE};
    if (!PtInRect(&avatar, hit)) return FALSE;
    HMENU menu = CreatePopupMenu();
    if (!menu) return TRUE;
    AppendMenuW(menu, MF_STRING, 1, tr(L"Change account picture", L"Изменить изображение"));
    AppendMenuW(menu, MF_STRING, 2, tr(L"Change account name", L"Изменить имя учётной записи"));
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, 3, tr(L"Open user folder", L"Открыть папку пользователя"));
    int choice = popup(menu, point);
    if (!choice) return TRUE;

    hide_menu();
    BOOL opened = FALSE;
    if (choice == 3) {
        WCHAR path[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROFILE, NULL, SHGFP_TYPE_CURRENT, path)))
            opened = (INT_PTR)ShellExecuteW(NULL, L"open", path, NULL, NULL, SW_SHOWNORMAL) > 32;
    } else {
        opened = open_account_task(choice == 1);
        if (opened && choice == 1) refreshPictureOnOpen = TRUE;
    }
    if (!opened)
        MessageBoxW(NULL, tr(L"Windows could not open the selected item.",
                             L"Не удалось открыть выбранный элемент Windows."),
                    L"StartXP", MB_ICONERROR);
    return TRUE;
}

static void paint_account(HDC dc, int width)
{
    RECT header = {0, 0, width, accountHeight};
    draw_panel(dc, header, SPP_USERPANE, COLOR_ACTIVECAPTION);
    BOOL gradient = FALSE;
    if (!theme && SystemParametersInfoW(SPI_GETGRADIENTCAPTIONS, 0, &gradient, 0) && gradient) {
        COLORREF start = GetSysColor(COLOR_ACTIVECAPTION);
        COLORREF end = GetSysColor(COLOR_GRADIENTACTIVECAPTION);
        TRIVERTEX colors[] = {
            {header.left, header.top, GetRValue(start) << 8, GetGValue(start) << 8, GetBValue(start) << 8, 0},
            {header.right, header.bottom, GetRValue(end) << 8, GetGValue(end) << 8, GetBValue(end) << 8, 0}
        };
        GRADIENT_RECT fill = {0, 1};
        GradientFill(dc, colors, ARRAYSIZE(colors), &fill, 1, GRADIENT_FILL_RECT_H);
    }
    int frameTop = (accountHeight - ACCOUNT_FRAME_SIZE) / 2;
    RECT frame = {0, frameTop, ACCOUNT_FRAME_SIZE, frameTop + ACCOUNT_FRAME_SIZE};
    RECT picture = frame;
    int inset = (ACCOUNT_FRAME_SIZE - ACCOUNT_PICTURE_SIZE) / 2;
    InflateRect(&picture, -inset, -inset);
    BOOL paintedFrame = draw_theme(theme, dc, SPP_USERPICTURE, 0, &frame);
    if (paintedFrame) {
        RECT nativeContent;
        if (SUCCEEDED(GetThemeBackgroundContentRect(theme, dc, SPP_USERPICTURE, 0, &frame,
                                                     &nativeContent)) &&
            !IsRectEmpty(&nativeContent) && IntersectRect(&nativeContent, &nativeContent, &frame))
            picture = nativeContent;
    } else if (theme && lunaAvatarFrame) {
        BITMAP bitmap;
        HDC source = CreateCompatibleDC(dc);
        if (source && GetObjectW(lunaAvatarFrame, sizeof(bitmap), &bitmap)) {
            HBITMAP previous = SelectObject(source, lunaAvatarFrame);
            if (previous) {
                paintedFrame = TransparentBlt(dc, frame.left, frame.top, frame.right - frame.left,
                                              frame.bottom - frame.top, source, 0, 0,
                                              bitmap.bmWidth, bitmap.bmHeight, GetPixel(source, 0, 0));
                SelectObject(source, previous);
            }
        }
        if (source) DeleteDC(source);
    }
    if (!paintedFrame) {
        RECT flat = picture;
        InflateRect(&flat, 1, 1);
        if (theme) FrameRect(dc, &flat, GetSysColorBrush(COLOR_3DSHADOW));
        else DrawEdge(dc, &flat, EDGE_SUNKEN, BF_RECT);
    }

    int size = min(ACCOUNT_PICTURE_SIZE, min(picture.right - picture.left, picture.bottom - picture.top));
    int x = (picture.left + picture.right - size) / 2;
    int y = (picture.top + picture.bottom - size) / 2;
    BOOL painted = FALSE;
    if (accountPicture) {
        BITMAP bitmap;
        HDC source = CreateCompatibleDC(dc);
        if (source && GetObjectW(accountPicture, sizeof(bitmap), &bitmap)) {
            HBITMAP old = SelectObject(source, accountPicture);
            if (old) {
                painted = StretchBlt(dc, x, y, size, size, source, 0, 0,
                                     bitmap.bmWidth, bitmap.bmHeight, SRCCOPY);
                SelectObject(source, old);
            }
        }
        if (source) DeleteDC(source);
    }
    if (!painted)
        DrawIconEx(dc, x, y, LoadIconW(NULL, IDI_APPLICATION), size, size, 0, NULL, DI_NORMAL);
    int nameLeft = frame.right + 5;
    RECT name = {nameLeft, 0, max(nameLeft, width - 18), accountHeight};
    HFONT oldFont = SelectObject(dc, accountFont ? accountFont : menuFont);
    SetBkMode(dc, TRANSPARENT);
    const UINT flags = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX;
    COLORREF text = panel_text(SPP_USERPANE, COLOR_CAPTIONTEXT);
    int shadowType = TST_SINGLE;
    if (theme && (FAILED(GetThemeEnumValue(theme, SPP_USERPANE, 0, TMT_TEXTSHADOWTYPE, &shadowType)) ||
                  shadowType != TST_NONE)) {
        COLORREF shadow = GetSysColor(COLOR_ACTIVECAPTION);
        GetThemeColor(theme, SPP_USERPANE, 0, TMT_TEXTSHADOWCOLOR, &shadow);
        POINT offset = {1, 1};
        GetThemePosition(theme, SPP_USERPANE, 0, TMT_TEXTSHADOWOFFSET, &offset);
        RECT shifted = name;
        OffsetRect(&shifted, offset.x, offset.y);
        SetTextColor(dc, shadow);
        DrawTextW(dc, accountDisplayName, -1, &shifted, flags);
    }
    SetTextColor(dc, text);
    DrawTextW(dc, accountDisplayName, -1, &name, flags);
    SelectObject(dc, oldFont);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    BOOL shellMenuMessage = message == WM_INITMENUPOPUP || message == WM_MENUCHAR ||
                            (message == WM_DRAWITEM && lParam &&
                             ((const DRAWITEMSTRUCT *)lParam)->CtlType == ODT_MENU) ||
                            (message == WM_MEASUREITEM && lParam &&
                             ((const MEASUREITEMSTRUCT *)lParam)->CtlType == ODT_MENU);
    if (shellMenuMessage) {
        if (activeShellMenu3) {
            LRESULT result = 0;
            if (IContextMenu3_HandleMenuMsg2(activeShellMenu3, message, wParam, lParam, &result) == S_OK)
                return message == WM_DRAWITEM || message == WM_MEASUREITEM ? TRUE : result;
        } else if (activeShellMenu2 && message != WM_MENUCHAR &&
                   IContextMenu2_HandleMenuMsg(activeShellMenu2, message, wParam, lParam) == S_OK) {
            return message == WM_DRAWITEM || message == WM_MEASUREITEM ? TRUE : 0;
        }
    }
    switch (message) {
    case WM_CREATE: {
        window = hwnd;
        menuFont = GetStockObject(DEFAULT_GUI_FONT);
        search = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)SEARCH,
                                 GetModuleHandleW(NULL), NULL);
        SendMessageW(search, EM_SETLIMITTEXT, MAX_PATH - 1, 0);
        SendMessageW(search, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(3, 3));
        SetWindowSubclass(search, search_cue, 1, 0);
        content = CreateWindowExW(WS_EX_CONTROLPARENT, L"StartXP.Content", NULL,
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_CLIPCHILDREN,
                                 0, 0, 0, 0, hwnd, NULL, GetModuleHandleW(NULL), NULL);
        view = control(L"BUTTON", view_label(), WS_TABSTOP | BS_OWNERDRAW, VIEW);
        SetParent(view, content);
        SetWindowSubclass(view, action_hover, 1, 1);
        pinsToggle = control(L"BUTTON", tr(L"Show less", L"Свернуть"), WS_TABSTOP | BS_OWNERDRAW, PINS_TOGGLE);
        SetParent(pinsToggle, content);
        SetWindowSubclass(pinsToggle, action_hover, 1, 1);
        folderCard = CreateWindowExW(WS_EX_CONTROLPARENT, L"StartXP.Folder", NULL,
                                    WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 0, 0,
                                    content, NULL, GetModuleHandleW(NULL), NULL);
        folderBack = control(L"BUTTON", tr(L"Back", L"Назад"), WS_TABSTOP | BS_OWNERDRAW, FOLDER_BACK);
        SetWindowSubclass(folderBack, action_hover, 1, 1);
        folderClose = control(L"BUTTON", tr(L"Close", L"Закрыть"), WS_TABSTOP | BS_OWNERDRAW, FOLDER_CLOSE);
        SetWindowSubclass(folderClose, action_hover, 1, 0);
        folderList = control(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_ICON | LVS_SINGLESEL |
                             LVS_AUTOARRANGE | LVS_SHAREIMAGELISTS | LVS_NOLABELWRAP, 0);
        SetParent(folderBack, folderCard);
        SetParent(folderClose, folderCard);
        SetParent(folderList, folderCard);
        SetWindowSubclass(folderList, folder_drag_proc, 1, 0);
        ListView_SetImageList(folderList, largeIcons, LVSIL_NORMAL);
        ListView_SetIconSpacing(folderList, max(tileWidth, 76), iconSize + 42);
        ListView_SetExtendedListViewStyle(folderList, LVS_EX_DOUBLEBUFFER | LVS_EX_ONECLICKACTIVATE |
                                                     LVS_EX_UNDERLINEHOT | LVS_EX_INFOTIP);
        DWORD length = ARRAYSIZE(accountName);
        if (!GetUserNameW(accountName, &length)) lstrcpyW(accountName, L"StartXP");
        lstrcpyW(accountDisplayName, accountName);
        settingsIcon = LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDI_STARTXP),
                                  IMAGE_ICON, 16, 16, LR_SHARED);
        options = control(L"BUTTON", tr(L"Settings", L"Настройки"), WS_TABSTOP | BS_OWNERDRAW, OPTIONS);
        SetWindowSubclass(options, action_hover, 1, 1);
        load_view_icons();
        for (size_t i = 0; i < ARRAYSIZE(systemButtons); ++i) {
            systemButtons[i] = control(L"BUTTON", tr(systemLinks[i].label, systemLinks[i].russianLabel), WS_TABSTOP | BS_OWNERDRAW,
                                       SYSTEM_FIRST + (int)i);
            SetWindowSubclass(systemButtons[i], action_hover, 1, 0);
        }
        logoffButton = control(L"BUTTON", tr(L"Log Off", L"Выход из системы"), WS_TABSTOP | BS_OWNERDRAW, SESSION_LOGOFF);
        shutdownButton = control(L"BUTTON", tr(L"Turn Off Computer", L"Выключение компьютера"), WS_TABSTOP | BS_OWNERDRAW, SESSION_SHUTDOWN);
        SetWindowSubclass(logoffButton, action_hover, 1, 0);
        SetWindowSubclass(shutdownButton, action_hover, 1, 0);
        lunaAvatarFrame = load_luna_bitmap(L"BLUE_USERTILEBACKGROUND_BMP");
        load_theme();
        return content && search && view && pinsToggle && options &&
               folderCard && folderClose && folderBack && folderList ? 0 : -1;
    }
    case WM_SIZE:
        layout();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC screen = BeginPaint(hwnd, &paint);
        RECT rect = client(hwnd);
        HDC dc = begin_buffer(&windowBuffer, screen, rect);
        if (dc == screen) clip_launcher_children(screen, FALSE);
        /* Exposures from another window or a moving folder do not change the
           root surface. In particular, do not rerun UxTheme/GetPixel for every
           step of Explorer's popup/fade animation on an uncomposited XP desktop. */
        if (dc == screen || !windowSurfaceValid || windowSurfaceWidth != rect.right ||
            windowSurfaceHeight != rect.bottom) {
            FillRect(dc, &rect, GetSysColorBrush(COLOR_BTNFACE));
            paint_account(dc, rect.right);
            RECT searchBar = {0, accountHeight, rect.right, accountHeight + SEARCH_BAR_HEIGHT};
            RECT footer = menu_band(SPP_LOGOFF);
            draw_panel(dc, menu_band(SPP_PLACESLIST), SPP_PLACESLIST, COLOR_BTNFACE);
            RECT programs = {sidebar_visible() ? SIDEBAR_WIDTH : 0, searchBar.bottom,
                             rect.right, footer.top};
            if (sidebar_visible()) {
                if ((enabledSystemLinks & 3u) && (enabledSystemLinks & ~3u)) {
                    HWND last = systemButtons[enabledSystemLinks & 2u ? 1 : 0];
                    RECT row;
                    if (GetWindowRect(last, &row)) {
                        MapWindowPoints(NULL, hwnd, (POINT *)&row, 2);
                        int ruleY = row.bottom + (row.bottom - row.top >= 25 ? 4 : 1);
                        RECT rule = {15, ruleY, SIDEBAR_WIDTH - 15, ruleY + 1};
                        FillRect(dc, &rule, GetSysColorBrush(COLOR_3DSHADOW));
                    }
                }
            }
            paint_program_frame(dc, programs);
            paint_header_separator(dc, menu_band(SPP_PLACESLIST));
            paint_body_frame(dc, menu_band(SPP_PLACESLIST));
            if (systemIcons[SEARCH_LINK])
                DrawIconEx(dc, 23, accountHeight + 14, systemIcons[SEARCH_LINK], 16, 16, 0, NULL, DI_NORMAL);
            draw_panel(dc, footer, SPP_LOGOFF, COLOR_BTNFACE);
            if (!theme) {
                RECT searchDivider = searchBar;
                searchDivider.top = searchDivider.bottom - CLASSIC_EDGE;
                DrawEdge(dc, &searchDivider, EDGE_ETCHED, BF_TOP);
                DrawEdge(dc, &footer, EDGE_ETCHED, BF_TOP);
                DrawEdge(dc, &rect, EDGE_RAISED, BF_RECT);
            }
            windowSurfaceValid = dc != screen;
            windowSurfaceWidth = rect.right;
            windowSurfaceHeight = rect.bottom;
        }
        if (dc != screen) {
            RECT footer = menu_band(SPP_LOGOFF);
            BOOL composed = paint_footer(screen, dc, footer);
            clip_launcher_children(screen, composed);
            if (composed) ExcludeClipRect(screen, footer.left, footer.top, footer.right, footer.bottom);
            end_buffer(&windowBuffer, screen, dc, rect);
        }
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_DISPLAYCHANGE:
        release_buffer(&windowBuffer);
        release_buffer(&contentBuffer);
        release_buffer(&actionBuffer);
        release_buffer(&footerBuffer);
        release_buffer(&folderBuffer);
        /* fall through */
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
    case WM_SETTINGCHANGE:
        load_theme();
        layout();
        RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
        break;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) {
            if (!openingMenu && !contextMenuOpen && !IsChild(hwnd, (HWND)lParam))
                hide_menu();
            return 0;
        }
        passiveForeground = NULL;
        break;
    case WM_CONTEXTMENU:
        if ((HWND)wParam == hwnd && account_context_menu(lParam)) return 0;
        break;
    case SCROLL_MENU:
        if (IsWindowVisible(hwnd) && !contextMenuOpen) {
            if (IsWindowVisible(folderCard)) {
                if (IsWindowVisible(folderList)) SendMessageW(folderList, WM_MOUSEWHEEL, wParam, lParam);
            } else {
                scroll_wheel(wParam);
            }
        }
        return 0;
    case WM_MOUSEWHEEL:
        scroll_wheel(wParam);
        return 0;
    case ORDER_MENU:
        order_below_shell();
        return 0;
    case CHECK_FOREGROUND: {
        HWND foreground = GetForegroundWindow();
        if (foreground_dismisses_menu(foreground, (HWND)wParam))
            hide_menu();
        return 0;
    }
    case WM_TIMER:
        if (wParam == FOLDER_SLIDE_TIMER) {
            update_folder_slide();
            return 0;
        }
        break;
    case OPEN_MENU:
        open_menu();
        return 0;
    case DISMISS_MENU:
        if (!contextMenuOpen) hide_menu();
        return 0;
    case TOGGLE:
    case WM_HOTKEY:
        toggle_menu();
        return 0;
    case WM_DRAWITEM:
        if (wParam == PINS_TOGGLE || wParam == VIEW || wParam == OPTIONS ||
            wParam == FOLDER_BACK || wParam == FOLDER_CLOSE) {
            paint_button((const DRAWITEMSTRUCT *)lParam, TRUE);
            return TRUE;
        }
        if ((wParam >= SYSTEM_FIRST && wParam < SYSTEM_FIRST + ARRAYSIZE(systemButtons)) ||
            wParam == SESSION_LOGOFF || wParam == SESSION_SHUTDOWN) {
            paint_button((const DRAWITEMSTRUCT *)lParam, FALSE);
            return TRUE;
        }
        break;
    case WM_COMMAND:
        if (LOWORD(wParam) >= SYSTEM_FIRST && LOWORD(wParam) < SYSTEM_FIRST + ARRAYSIZE(systemButtons)) {
            open_system_link(LOWORD(wParam) - SYSTEM_FIRST);
            return 0;
        }
        if (LOWORD(wParam) == SESSION_LOGOFF || LOWORD(wParam) == SESSION_SHUTDOWN) {
            session_action(LOWORD(wParam) == SESSION_LOGOFF);
            return 0;
        }
        if (LOWORD(wParam) == SEARCH && HIWORD(wParam) == EN_CHANGE) {
            close_folder();
            refresh(TRUE);
        } else if (LOWORD(wParam) == VIEW)
            change_view();
        else if (LOWORD(wParam) == PINS_TOGGLE) {
            pinsExpanded = !pinsExpanded;
            SetWindowTextW(pinsToggle, pinsExpanded ? tr(L"Show less", L"Свернуть") : tr(L"Show more", L"Показать ещё"));
            refresh(FALSE);
        } else if (LOWORD(wParam) == FOLDER_BACK) {
            parent_folder();
        } else if (LOWORD(wParam) == FOLDER_CLOSE) {
            close_folder();
            SetFocus(content);
        } else if (LOWORD(wParam) == OPTIONS)
            show_options();
        return 0;
    case WM_NOTIFY: {
        const NMHDR *notification = (const NMHDR *)lParam;
        if (notification->hwndFrom == folderList) {
            if (notification->code == NM_CUSTOMDRAW)
                return paint_folder_recent((NMLVCUSTOMDRAW *)lParam);
            if (notification->code == LVN_ITEMACTIVATE)
                activate_folder_item(((const NMITEMACTIVATE *)lParam)->iItem);
            if (notification->code == LVN_GETINFOTIPW) {
                NMLVGETINFOTIPW *tip = (NMLVGETINFOTIPW *)lParam;
                int index = folder_item_index(tip->iItem);
                if (index >= 0 && tip->pszText && tip->cchTextMax > 0)
                    lstrcpynW(tip->pszText, items[index].name, tip->cchTextMax);
            }
        }
        return 0;
    }
    case WM_DESTROY:
        stop_shortcut_drag_image();
        stop_folder_slide();
        if (foregroundHook) UnhookWinEvent(foregroundHook);
        if (shellOrderHook) UnhookWinEvent(shellOrderHook);
        if (accountPicture) DeleteObject(accountPicture);
        if (lunaAvatarFrame) DeleteObject(lunaAvatarFrame);
        if (backIcon) DestroyIcon(backIcon);
        for (size_t i = 0; i < ARRAYSIZE(viewIcons); ++i)
            if (viewIcons[i]) DestroyIcon(viewIcons[i]);
        for (size_t i = 0; i < ARRAYSIZE(systemIcons); ++i)
            if (systemIcons[i]) DestroyIcon(systemIcons[i]);
        if (inputThread) {
            PostThreadMessageW(inputThreadId, WM_QUIT, 0, 0);
            WaitForSingleObject(inputThread, INFINITE);
            CloseHandle(inputThread);
        }
        UnregisterHotKey(hwnd, 1);
        close_theme();
        release_buffer(&windowBuffer);
        release_buffer(&contentBuffer);
        release_buffer(&actionBuffer);
        release_buffer(&footerBuffer);
        release_buffer(&folderBuffer);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command, int show)
{
    (void)previous;
    (void)show;
    BOOL startup = !lstrcmpiW(command, L"--startup");
    HANDLE singleton = CreateMutexW(NULL, FALSE, L"Local\\StartXP.Launcher");
    if (!singleton) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(L"StartXP.Launcher", NULL);
        if (existing && !startup) PostMessageW(existing, OPEN_MENU, 0, 0);
        CloseHandle(singleton);
        return 0;
    }

    WCHAR folder[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, SHGFP_TYPE_CURRENT, folder)) ||
        lstrlenW(folder) + 21 >= MAX_PATH) return 1;
    wsprintfW(settings, L"%s\\StartXP", folder);
    if (!CreateDirectoryW(settings, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return 1;
    lstrcatW(settings, L"\\settings.ini");
    HANDLE config = CreateFileW(settings, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (config != INVALID_HANDLE_VALUE) {
        const WCHAR bom = 0xfeff;
        DWORD written;
        BOOL initialized = WriteFile(config, &bom, sizeof(bom), &written, NULL);
        CloseHandle(config);
        if (!initialized || written != sizeof(bom)) return 1;
        seedDefaultPins = TRUE;
        WritePrivateProfileStringW(L"Layout", L"SeedDefaultPins", L"1", settings);
        WritePrivateProfileStringW(L"Layout", L"Width", L"640", settings);
        WritePrivateProfileStringW(L"Layout", L"Height", L"530", settings);
        WritePrivateProfileStringW(L"Layout", L"TileWidth", L"88", settings);
    }
    seedDefaultPins = seedDefaultPins || setting(L"SeedDefaultPins", 0, 0, 1);
    russian = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN;
    menuWidth = setting(L"Width", 640, 420, 1200);
    menuHeight = setting(L"Height", 530, 380, 1000);
    tileWidth = setting(L"TileWidth", 88, 64, 160);
    cornerRadius = setting(L"Radius", 5, 0, 20);
    showSystemLinks = setting(L"SystemLinks", 1, 0, 1) != 0;
    enabledSystemLinks = (unsigned)setting(L"EnabledSystemLinks", ALL_SYSTEM_LINKS,
                                           0, ALL_SYSTEM_LINKS);
    hideUninstallers = setting(L"HideUninstallers", 0, 0, 1) != 0;
    folderPage = setting(L"FolderPage", 0, 0, 1) != 0;
    pinnedHeight = setting(L"PinnedHeight", 0, 0, 190);
    viewMode = setting(L"View", setting(L"Grid", 1, 0, 1) ? GRID : LIST, GRID, CATEGORY);

    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) return 1;

    INITCOMMONCONTROLSEX init = {sizeof(init), ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&init);
    iconSize = setting(L"IconSize", 32, 16, 48);
    largeIcons = ImageList_Create(iconSize, iconSize, ILC_COLOR32 | ILC_MASK, 16, 16);
    smallIcons = ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, 16, 16);
    if (!largeIcons || !smallIcons) return 1;

    WNDCLASSW cls = {0};
    cls.lpfnWndProc = content_proc;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(NULL, IDC_ARROW);
    cls.lpszClassName = L"StartXP.Content";
    if (!RegisterClassW(&cls)) return 1;
    cls.lpfnWndProc = folder_proc;
    cls.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    cls.lpszClassName = L"StartXP.Folder";
    if (!RegisterClassW(&cls)) return 1;
    cls.lpfnWndProc = window_proc;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(NULL, IDC_ARROW);
    cls.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_STARTXP));
    cls.hbrBackground = NULL;
    cls.lpszClassName = L"StartXP.Launcher";
    if (!RegisterClassW(&cls)) return 1;
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, cls.lpszClassName, L"StartXP",
                               WS_POPUP,
                               0, 0, menuWidth, menuHeight, NULL, NULL, instance, NULL);
    if (!hwnd) return 1;
    if (!RegisterHotKey(hwnd, 1, MOD_CONTROL | MOD_SHIFT, VK_SPACE))
        MessageBoxW(hwnd, tr(L"Ctrl+Shift+Space is already in use.", L"Сочетание Ctrl+Shift+Space уже используется."), L"StartXP", MB_ICONWARNING);
    if (lstrcmpiW(command, L"--standalone")) {
        inputReady = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (inputReady) {
            inputThread = CreateThread(NULL, 0, run_input_hooks, instance, 0, &inputThreadId);
            if (inputThread) WaitForSingleObject(inputReady, INFINITE);
            CloseHandle(inputReady);
        }
        foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                                         NULL, observe_foreground, 0, 0,
                                         WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if ((!keyboard || !mouse) && !startup)
            MessageBoxW(hwnd, tr(L"Some Start inputs could not be hooked. Use Ctrl+Shift+Space.", L"Не удалось перехватить некоторые команды меню «Пуск». Используйте Ctrl+Shift+Space."),
                        L"StartXP", MB_ICONWARNING);
    }
    shellOrderHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_REORDER,
                                     NULL, observe_shell_order, 0, 0,
                                     WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    const int folders[] = {CSIDL_STARTMENU, CSIDL_COMMON_STARTMENU};
    for (size_t i = 0; i < ARRAYSIZE(folders); ++i) {
        if (SUCCEEDED(SHGetFolderPathW(NULL, folders[i], NULL, SHGFP_TYPE_CURRENT, roots[i])))
            watches[i] = FindFirstChangeNotificationW(roots[i], TRUE, FILE_NOTIFY_CHANGE_FILE_NAME |
                                                       FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
        else
            roots[i][0] = 0;
    }
    BOOL openAfterCatalog = !startup && seedDefaultPins;
    if (!startup) {
        load_user_assets();
        if (!openAfterCatalog) open_menu();
        UpdateWindow(hwnd);
        UpdateWindow(content);
    }
    BOOL firstCatalog = TRUE;
    MSG message;
    int exitCode = 0;
    for (;;) {
        if (!PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
            BOOL changed = catalog_changed();
            if (firstCatalog || changed) {
                if (firstCatalog && startup) load_user_assets();
                firstCatalog = FALSE;
                update_catalog();
                if (openAfterCatalog) {
                    openAfterCatalog = FALSE;
                    open_menu();
                }
                continue;
            }
            HANDLE active[ARRAYSIZE(watches)];
            DWORD activeCount = 0;
            for (size_t i = 0; i < ARRAYSIZE(watches); ++i)
                if (watches[i] != INVALID_HANDLE_VALUE) active[activeCount++] = watches[i];

            if (MsgWaitForMultipleObjects(activeCount, active, FALSE, INFINITE, QS_ALLINPUT) == WAIT_FAILED) {
                DestroyWindow(hwnd);
                exitCode = 1;
                break;
            }
            continue;
        }
        if (message.message == WM_QUIT) break;
        if (message.message == WM_MOUSEWHEEL && message.hwnd != folderList &&
            (message.hwnd == hwnd || IsChild(hwnd, message.hwnd))) {
            SendMessageW(hwnd, SCROLL_MENU, message.wParam, message.lParam);
            continue;
        }
        if (IsWindowVisible(folderCard) && IsChild(folderCard, message.hwnd) &&
            wcsrchr(openFolder, L'\\') &&
            ((message.message == WM_KEYDOWN && message.wParam == VK_BACK) ||
             (message.message == WM_SYSKEYDOWN && message.wParam == VK_LEFT &&
              (message.lParam & (1L << 29))))) {
            parent_folder();
            continue;
        }
        if (IsWindowVisible(hwnd) && message.message == WM_KEYDOWN &&
            (message.hwnd == hwnd || IsChild(hwnd, message.hwnd))) {
            if (message.wParam == VK_ESCAPE) {
                if (IsWindowVisible(folderCard)) {
                    close_folder();
                    SetFocus(content);
                } else {
                    hide_menu();
                }
                continue;
            }
            if (message.wParam == VK_RETURN && message.hwnd == folderList) {
                activate_folder_item(ListView_GetNextItem(folderList, -1, LVNI_SELECTED));
                continue;
            }
            if (message.wParam == VK_RETURN &&
                (message.hwnd == search || message.hwnd == content)) {
                if (selected >= 0) launch(entries[selected].item);
                continue;
            }
            if (message.hwnd == search && message.wParam == VK_DOWN) {
                BOOL searching = GetWindowTextLengthW(search) != 0;
                SetFocus(content);
                select_entry(searching && selected >= 0 ? selected : edge_entry(1));
                continue;
            }
        }
        if (!IsDialogMessageW(hwnd, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    for (size_t i = 0; i < ARRAYSIZE(watches); ++i)
        if (watches[i] != INVALID_HANDLE_VALUE) FindCloseChangeNotification(watches[i]);
    free(entries);
    ImageList_Destroy(largeIcons);
    ImageList_Destroy(smallIcons);
    free(items);
    CloseHandle(singleton);
    CoUninitialize();
    return exitCode;
}
