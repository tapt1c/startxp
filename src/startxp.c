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
#include <stdlib.h>
#include <wchar.h>

enum { SEARCH = 100, VIEW, OPTIONS, PINS_TOGGLE, FOLDER_BACK, FOLDER_CLOSE, TOGGLE = WM_APP + 1, CHECK_FOREGROUND, NATIVE_SHOWN, OPEN_MENU, DISMISS_MENU, SYNC_START_BUTTON };
enum { XP_ACCOUNT_HEIGHT = 64, ACCOUNT_FRAME_SIZE = 62, ACCOUNT_PICTURE_SIZE = 48 };
enum { SEARCH_BAR_HEIGHT = 46, FOOTER_HEIGHT = 44, SIDEBAR_WIDTH = 155, CLASSIC_EDGE = 2, PROGRAM_BOTTOM = 1 };
enum { SYSTEM_FIRST = 300, SESSION_LOGOFF = 320, SESSION_SHUTDOWN };
typedef struct {
    const WCHAR *label;
    int csidl;
    const WCHAR *method;
} SystemLink;

static const SystemLink systemLinks[] = {
    {L"My Computer", CSIDL_DRIVES, NULL},
    {L"My Documents", CSIDL_PERSONAL, NULL},
    {L"Control Panel", CSIDL_CONTROLS, NULL},
    {L"Printers and Faxes", CSIDL_PRINTERS, NULL},
    {L"Network Connections", CSIDL_CONNECTIONS, NULL},
    {L"Search Files", 0, L"FindFiles"},
    {L"Run...", 0, L"FileRun"}
};
#define REPLAY_MARK ((ULONG_PTR)0x53545850)

typedef struct {
    WCHAR path[MAX_PATH];
    WCHAR relative[MAX_PATH];
    WCHAR name[MAX_PATH];
    int icon, smallIcon;
    BOOL pinned, folder, topLevel;
    FILETIME lastWrite;
    int preview[4], previewCount;
} Item;

static Item *items, *cachedItems;
static size_t cachedCount;
static HIMAGELIST cachedLarge, cachedSmall;
static int loosePreview[4], loosePreviewCount;
static size_t count, capacity;
static HWND window, search, content, view, pinsToggle, options;
static HWND systemButtons[ARRAYSIZE(systemLinks)], logoffButton, shutdownButton;
enum { SEARCH_LINK = 5, RUN_LINK = 6 };
static HICON systemIcons[ARRAYSIZE(systemLinks)];
static HBITMAP lunaSessionIcons, lunaAvatarFrame;
static COLORREF placesText, groupColor;
static HWND hoveredAction;
static BOOL showSystemLinks = TRUE, settingsOpen, folderPage;
static WCHAR accountName[257], accountDisplayName[257];
static HBITMAP accountPicture;
static HWND folderCard, folderList, folderBack, folderClose;
static WCHAR folderCaption[MAX_PATH];
static int folderIcon = -1;
static BOOL folderEmpty;
enum { FOLDER_SLIDE_TIMER = 2, FOLDER_SLIDE_MS = 165, PAGE_LIST_TOP = 77, CARD_LIST_TOP = 46 };
static DWORD folderSlideStarted;
static int folderSlideWidth, folderSlideFrom, folderSlideTo;
static BOOL folderSlideCloses;
static HHOOK keyboard, mouse;
static HANDLE inputThread, inputReady;
static DWORD inputThreadId;
static BOOL integrationEnabled;
static HWND explorerPressedButton;
static HANDLE buttonWatchEvent;
static BOOL buttonWatchAttempted;
static HWINEVENTHOOK foregroundHook, nativeShowHook;
static HWND nativeMenu, passiveForeground;
static BOOL openingMenu;
enum { NATIVE_RECOVERY_TIMER = 1, NATIVE_RECOVERY_TICK = 25,
       NATIVE_RETRY_DELAY = 125, NATIVE_QUIET_TIME = 250, NATIVE_RECOVERY_TIMEOUT = 1000 };
static DWORD nativeStarted, nativeDismissedAt, nativeQuietSince;
static BOOL nativeDismissRetried, nativeQuiet;
static HIMAGELIST largeIcons, smallIcons;
static WCHAR settings[MAX_PATH];
enum { GRID, LIST, CATEGORY };
static int viewMode;
static BOOL pinsExpanded = TRUE;
static BOOL interceptedClick, interceptedEscape, winForwarded, contextMenuOpen;
static DWORD pendingWin;
static UINT taskbarCreated;
static int menuWidth, menuHeight, tileWidth, iconSize, pinnedHeight, cornerRadius;
static HTHEME theme, explorerTheme;
static HICON viewIcons[3], backIcon;
enum { FOLD_GLYPH_SIZE = 11 };
static WORD foldGlyph[2][FOLD_GLYPH_SIZE];
static BOOL foldGlyphAvailable[2];
static unsigned themeRevision;
static int accountHeight = XP_ACCOUNT_HEIGHT;
static int programLeftEdge = CLASSIC_EDGE, programRightEdge = CLASSIC_EDGE;
static HFONT menuFont, headingFont, folderFont, accountFont;
static BOOL ownsMenuFont;
static void round_window(HWND hwnd, int radius);
static WCHAR roots[2][MAX_PATH];
static HANDLE watches[2] = {INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE};

static int setting(const WCHAR *name, int fallback, int low, int high)
{
    int value = (int)GetPrivateProfileIntW(L"Layout", name, fallback, settings);
    return max(low, min(high, value));
}

static void save_pin(const Item *item)
{
    WritePrivateProfileStringW(L"PinnedItems", item->relative, item->pinned ? L"1" : L"0", settings);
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

static void add_item(const WCHAR *path, const WCHAR *relative, const WCHAR *filename,
                     BOOL folder, BOOL topLevel, FILETIME lastWrite)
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
    item->previewCount = 0;
    const Item *cached = cachedCount ? bsearch(item, cachedItems, cachedCount,
                                               sizeof(*cachedItems), compare_items) : NULL;
    if (cached && (cached->folder != folder || CompareFileTime(&lastWrite, &cached->lastWrite)))
        cached = NULL;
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
            add_item(path, relative, entry.cFileName, directory, !*prefix, entry.ftLastWriteTime);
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

static void show_folder(int index);
static void close_folder(void);

static void hide_menu(void)
{
    HWND captured = GetCapture();
    if (captured && (captured == content || captured == folderList))
        ReleaseCapture();
    passiveForeground = NULL;
    RECT exposed;
    if (IsWindowVisible(window) && GetWindowRect(window, &exposed)) {
        ShowWindow(window, SW_HIDE);
        RedrawWindow(GetDesktopWindow(), &exposed, NULL,
                     RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }
    close_folder();
}

static void launch(int index)
{
    if (index == (int)count) {
        show_folder(index);
        return;
    }
    if (index < 0 || (size_t)index >= count) return;
    Item *item = &items[index];
    if (item->folder) {
        show_folder(index);
        return;
    }
    hide_menu();
    if ((INT_PTR)ShellExecuteW(window, L"open", item->path, NULL, NULL, SW_SHOWNORMAL) <= 32)
        MessageBoxW(NULL, item->name, L"Could not open shortcut", MB_ICONERROR);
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
            MessageBoxW(NULL, shortcutDrag.item.name, L"Could not create Desktop shortcut", MB_ICONERROR);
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

typedef struct {
    RECT rect;
    int item;
    BOOL tile, preview;
    WCHAR letter;
} Entry;

static Entry *entries;
static size_t entryCount, entryCapacity;
static BOOL pinOverflow;
static int contentHeight, scrollY, selected = -1, hovered = -1, pressedEntry = -1, wheelDelta;

static void add_entry(RECT rect, int item, BOOL tile, BOOL preview, WCHAR letter)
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
    BOOL tile, preview;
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
    add_entry(band, item, FALSE, FALSE, letter);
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
    Flow flow = {width, 5, columns, 0, iconSize + 39, TRUE, TRUE};
    entryCount = 0;
    selected = -1;
    pressedEntry = -1;

    pinOverflow = FALSE;
    if (!searching) {
        add_band(&flow, PINS_HEADER, 30, 0);
        const int pinnedStart = flow.y;
        int pinCount = 0;
        for (size_t i = 0; i < count; ++i) {
            if (!items[i].pinned) continue;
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
    flow.preview = !searching && viewMode == CATEGORY;
    flow.columns = flow.tile ? columns : 1;
    flow.rowHeight = flow.tile ? iconSize + 39 : 28;

    WCHAR currentLetter = 0;
    size_t firstResult = entryCount;
    BOOL looseShortcuts = FALSE;
    for (size_t i = 0; i < count; ++i) {
        if (!matches(items[i].name, query) || (!searching && !items[i].topLevel)) continue;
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

static int program_top_edge(void)
{
    return theme && IsThemePartDefined(theme, SPP_PROGLIST, 0) ? 3 : 0;
}

static void layout(void)
{
    RECT rect = client(window);
    int width = rect.right, height = rect.bottom;
    int contentTop = accountHeight + SEARCH_BAR_HEIGHT;
    int contentLeft = showSystemLinks ? SIDEBAR_WIDTH + programLeftEdge : 0;
    int available = height - contentTop - FOOTER_HEIGHT - 20;
    int linkStep = max(17, min(29, available / (int)ARRAYSIZE(systemButtons)));
    int linkGap = linkStep >= 26 ? 10 : 4;
    int searchLeft = systemIcons[SEARCH_LINK] ? 43 : 15;
    MoveWindow(search, searchLeft, accountHeight + 12, max(1, width - searchLeft - 15), 22, TRUE);
    int programTop = contentTop + program_top_edge();
    MoveWindow(content, contentLeft, programTop, max(1, width - contentLeft - programRightEdge),
               max(1, height - programTop - FOOTER_HEIGHT - PROGRAM_BOTTOM), TRUE);
    int linkLeft = max(8, programLeftEdge + 4);
    for (size_t i = 0; i < ARRAYSIZE(systemButtons); ++i) {
        HWND button = systemButtons[i];
        MoveWindow(button, linkLeft, contentTop + 10 + (int)i * linkStep + (i >= 2 ? linkGap : 0),
                   SIDEBAR_WIDTH - linkLeft - 8, linkStep - 1, TRUE);
        ShowWindow(button, showSystemLinks ? SW_SHOWNA : SW_HIDE);
    }
    MoveWindow(options, 13, height - 35, 89, 26, TRUE);
    MoveWindow(logoffButton, width - 275, height - 35, 91, 26, TRUE);
    MoveWindow(shutdownButton, width - 177, height - 35, 163, 26, TRUE);
    round_window(window, cornerRadius);
    refresh(FALSE);
    if (folderCard && IsWindowVisible(folderCard)) show_folder(-1);
}

static BOOL draw_theme(HTHEME handle, HDC dc, int part, int state, const RECT *rect)
{
    return handle && IsThemePartDefined(handle, part, state) &&
           SUCCEEDED(DrawThemeBackground(handle, dc, part, state, rect, NULL));
}

static void draw_panel(HDC dc, RECT rect, int part, int fallback)
{
    FillRect(dc, &rect, GetSysColorBrush(fallback));
    draw_theme(theme, dc, part, 0, &rect);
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

static RECT menu_band(int part)
{
    RECT rect = client(window);
    if (part == SPP_LOGOFF)
        rect.top = rect.bottom - FOOTER_HEIGHT;
    else {
        rect.top = accountHeight + SEARCH_BAR_HEIGHT;
        /* Its outer edge stays outside the visible sidebar. The program pane owns the join. */
        rect.right = SIDEBAR_WIDTH + (theme ? programRightEdge : 0);
        rect.bottom -= FOOTER_HEIGHT;
    }
    return rect;
}

static void paint_outer_edge(HDC dc, RECT pane, BOOL left)
{
    RECT edge = pane;
    if (left)
        edge.right = min(edge.right, edge.left + programLeftEdge);
    else
        edge.left = max(edge.left, edge.right - programRightEdge);
    FillRect(dc, &edge, GetSysColorBrush(COLOR_3DSHADOW));

    int saved = SaveDC(dc);
    if (!saved) return;
    IntersectClipRect(dc, edge.left, edge.top, edge.right, edge.bottom);
    int part = left ? SPP_PROGLIST : SPP_PLACESLIST;
    if (!draw_theme(theme, dc, part, 0, &pane))
        DrawEdge(dc, &pane, EDGE_SUNKEN, left ? BF_LEFT : BF_RIGHT);
    RestoreDC(dc, saved);
}

static void paint_program_frame(HDC dc, RECT programs)
{
    if (showSystemLinks) {
        RECT divider = {programs.left, programs.top + program_top_edge(),
                        programs.left + programLeftEdge, programs.bottom - PROGRAM_BOTTOM};
        int saved = SaveDC(dc);
        if (saved) {
            IntersectClipRect(dc, divider.left, divider.top, divider.right, divider.bottom);
            RECT background = programs;
            background.right -= programRightEdge;
            background.bottom = divider.bottom;
            draw_panel(dc, background, SPP_PROGLIST, COLOR_WINDOW);
            if (!theme) DrawEdge(dc, &background, EDGE_SUNKEN, BF_LEFT);
            RestoreDC(dc, saved);
        }
    }
    paint_outer_edge(dc, programs, FALSE);
    RECT lower = {programs.left, programs.bottom - PROGRAM_BOTTOM,
                  programs.right - programRightEdge, programs.bottom};
    FillRect(dc, &lower, GetSysColorBrush(COLOR_3DSHADOW));
}

static void paint_program_separator(HDC dc, RECT band)
{
    int height = program_top_edge();
    if (!height) return;
    int saved = SaveDC(dc);
    if (!saved) return;
    IntersectClipRect(dc, band.left + programLeftEdge, band.top, band.right - programRightEdge,
                      band.top + height);
    int join = showSystemLinks ? SIDEBAR_WIDTH : (band.left + band.right) / 2;
    RECT left = {band.left, band.top, join, band.bottom};
    RECT right = {join, band.top, band.right, band.bottom};
    /* Luna's accent runs toward the join in ProgList and away from it in PlacesList. */
    draw_panel(dc, left, SPP_PROGLIST, COLOR_WINDOW);
    draw_panel(dc, right, SPP_PLACESLIST, COLOR_BTNFACE);
    RestoreDC(dc, saved);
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

static void paint_entry(HDC dc, int index, RECT rect)
{
    const Entry *entry = &entries[index];
    SetTextColor(dc, panel_text(SPP_PROGLIST, COLOR_WINDOWTEXT));
    if (entry->letter) {
        WCHAR label[] = {entry->letter, 0};
        InflateRect(&rect, 0, -2);
        fill_color(dc, &rect, groupColor);
        rect.left += 8;
        DrawTextW(dc, label, -1, &rect, DT_SINGLELINE | DT_VCENTER);
        return;
    }

    if (!is_shortcut(entry)) {
        const WCHAR *label;
        switch (entry->item) {
        case PINS_HEADER: label = L"Pinned"; break;
        case APPS_HEADER: label = L"All programs"; break;
        case RESULTS_HEADER: label = L"Search results"; break;
        case EMPTY_PINS: label = L"Right-click a shortcut to pin it here."; break;
        default: label = L"No shortcuts found."; break;
        }
        if (entry->item <= EMPTY_PINS)
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        HFONT previous = NULL;
        if (entry->item > EMPTY_PINS && headingFont)
            previous = SelectObject(dc, headingFont);
        DrawTextW(dc, label, -1, &rect, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        if (previous) SelectObject(dc, previous);
        return;
    }

    BOOL focused = GetFocus() == content && selected == index;
    if (hovered == index || focused) {
        FillRect(dc, &rect, GetSysColorBrush(COLOR_HIGHLIGHT));
        SetTextColor(dc, GetSysColor(COLOR_HIGHLIGHTTEXT));
    }

    const Item *item = (size_t)entry->item < count ? &items[entry->item] : NULL;
    const WCHAR *name = item ? item->name : L"Other shortcuts";
    if (entry->tile) {
        int left = (rect.left + rect.right - iconSize) / 2;
        int shown = !item ? loosePreviewCount : entry->preview ? item->previewCount : 0;
        const int *icons = item ? item->preview : loosePreview;
        for (int i = 0; i < shown; ++i)
            ImageList_Draw(smallIcons, icons[i], dc, left + (i % 2) * 16,
                           rect.top + 4 + (i / 2) * 16, ILD_TRANSPARENT);
        if (!shown && item)
            ImageList_Draw(largeIcons, item->icon, dc, left, rect.top + 4, ILD_TRANSPARENT);
        rect.top += iconSize + 7;
        rect.left += 3;
        rect.right -= 3;
        paint_tile_title(dc, name, rect);
    } else {
        ImageList_Draw(smallIcons, item->smallIcon, dc, rect.left + 7, rect.top + 6, ILD_TRANSPARENT);
        rect.left += 31;
        rect.right -= 6;
        DrawTextW(dc, name, -1, &rect, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
}

static RECT program_background(HWND hwnd)
{
    RECT background = client(hwnd);
    if (showSystemLinks) background.left -= programLeftEdge;
    background.top -= program_top_edge();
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
    HDC buffer = CreateCompatibleDC(dc);
    HBITMAP image = buffer ? CreateCompatibleBitmap(dc, rect.right, rect.bottom) : NULL;
    HBITMAP previous = image ? SelectObject(buffer, image) : NULL;
    HDC target = previous ? buffer : dc;
    draw_panel(target, program_background(hwnd), SPP_PROGLIST, COLOR_WINDOW);
    HFONT oldFont = SelectObject(target, menuFont);
    SetBkMode(target, TRANSPARENT);
    for (size_t i = 0; i < entryCount; ++i) {
        RECT row = entry_rect(&entries[i]);
        if (row.top >= rect.bottom) break;
        if (row.bottom > 0) paint_entry(target, (int)i, row);
    }
    SelectObject(target, oldFont);
    if (previous) {
        BitBlt(dc, 0, 0, rect.right, rect.bottom, buffer, 0, 0, SRCCOPY);
        SelectObject(buffer, previous);
    }
    if (image) DeleteObject(image);
    if (buffer) DeleteDC(buffer);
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
    selected = index;
    RECT rect = entries[index].rect;
    if (rect.top < scrollY)
        set_scroll(rect.top);
    else if (rect.bottom > scrollY + viewport_height())
        set_scroll(rect.bottom - viewport_height());
    else
        InvalidateRect(content, NULL, FALSE);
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
    AppendMenuW(menu, MF_STRING, PIN_COMMAND, item.pinned ? L"Unpin from StartXP" : L"Pin to StartXP");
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
        CMINVOKECOMMANDINFOEX invoke = {0};
        invoke.cbSize = sizeof(invoke);
        invoke.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
        invoke.lpVerb = MAKEINTRESOURCEA(choice - SHELL_FIRST);
        invoke.lpVerbW = MAKEINTRESOURCEW(choice - SHELL_FIRST);
        invoke.nShow = SW_SHOWNORMAL;
        invoke.ptInvoke = point;
        hide_menu();
        if (FAILED(IContextMenu_InvokeCommand(context, (CMINVOKECOMMANDINFO *)&invoke)))
            MessageBoxW(NULL, item.name, L"Windows could not run the selected command", MB_ICONERROR);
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
        InvalidateRect(hwnd, NULL, FALSE);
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
            hovered = index;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        TRACKMOUSEEVENT tracking = {sizeof(tracking), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tracking);
        return 0;
    }
    case WM_MOUSELEAVE:
        hovered = -1;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        if (IsWindowVisible(folderCard)) {
            close_folder();
            SetFocus(hwnd);
            return 0;
        }
        SetFocus(hwnd);
        pressedEntry = hit_entry(lParam);
        if (pressedEntry >= 0) {
            selected = pressedEntry;
            start_shortcut_drag(hwnd, entries[pressedEntry].item, lParam);
            if (GetCapture() != hwnd) SetCapture(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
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

static HWND visible_native_start(void);

static BOOL set_explorer_pressed(HWND button, BOOL pressed)
{
    DWORD_PTR result;
    return SendMessageTimeoutW(button, BM_SETSTATE, (WPARAM)pressed, 0,
                               SMTO_ABORTIFHUNG, 60, &result) != 0;
}

static int watch_explorer_button(const WCHAR *arguments)
{
    const WCHAR *prefix = L"--button-watch ";
    int prefixLength = lstrlenW(prefix);
    if (wcsncmp(arguments, prefix, prefixLength)) return -1;

    WCHAR *next;
    ULONG processValue = wcstoul(arguments + prefixLength, &next, 10);
    if (*next != L' ' || !processValue) return 1;
    ULONG eventValue = wcstoul(next + 1, &next, 10);
    if (*next || !eventValue) return 1;

    HANDLE process = (HANDLE)(ULONG_PTR)processValue;
    HANDLE event = (HANDLE)(ULONG_PTR)eventValue;
    if (WaitForSingleObject(process, INFINITE) == WAIT_OBJECT_0 &&
        WaitForSingleObject(event, 0) == WAIT_OBJECT_0 &&
        !visible_native_start()) {
        HWND button = start_button(FindWindowW(L"Shell_TrayWnd", NULL));
        if (button && !set_explorer_pressed(button, FALSE))
            SendNotifyMessageW(button, BM_SETSTATE, FALSE, 0);
    }
    CloseHandle(process);
    CloseHandle(event);
    return 0;
}

static void start_button_watch(void)
{
    if (buttonWatchEvent || buttonWatchAttempted) return;
    buttonWatchAttempted = TRUE;
    WCHAR path[MAX_PATH], command[MAX_PATH + 80];
    DWORD length = GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path)) return;
    HANDLE process;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &process,
                         SYNCHRONIZE, TRUE, 0))
        return;
    SECURITY_ATTRIBUTES security = {sizeof(security), NULL, TRUE};
    HANDLE event = CreateEventW(&security, TRUE, FALSE, NULL);
    if (event) {
        wsprintfW(command, L"\"%s\" --button-watch %lu %lu", path,
                  (ULONG)(ULONG_PTR)process, (ULONG)(ULONG_PTR)event);
        STARTUPINFOW startup = {0};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION child;
        if (CreateProcessW(path, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &child)) {
            SetHandleInformation(event, HANDLE_FLAG_INHERIT, 0);
            buttonWatchEvent = event;
            CloseHandle(child.hThread);
            CloseHandle(child.hProcess);
        } else {
            CloseHandle(event);
        }
    }
    CloseHandle(process);
}

static void sync_start_button(BOOL open)
{
    if (!integrationEnabled) return;
    HWND button = start_button(FindWindowW(L"Shell_TrayWnd", NULL));
    if (explorerPressedButton && (!open || button != explorerPressedButton)) {
        if (button != explorerPressedButton ||
            visible_native_start() ||
            set_explorer_pressed(explorerPressedButton, FALSE)) {
            if (buttonWatchEvent) ResetEvent(buttonWatchEvent);
        } else {
            SendNotifyMessageW(explorerPressedButton, BM_SETSTATE, FALSE, 0);
        }
        explorerPressedButton = NULL;
    }
    if (open && button) {
        start_button_watch();
        if (buttonWatchEvent) SetEvent(buttonWatchEvent);
        explorerPressedButton = button;
        if (!set_explorer_pressed(button, TRUE))
            SendNotifyMessageW(button, BM_SETSTATE, TRUE, 0);
    }
}

static void build_previews(void)
{
    loosePreviewCount = 0;
    for (size_t i = 0; i < count; ++i) {
        Item *item = &items[i];
        if (!item->folder) {
            if (item->topLevel && loosePreviewCount < 4)
                loosePreview[loosePreviewCount++] = item->smallIcon;
            continue;
        }
        for (size_t j = 0; j < count && item->previewCount < 4; ++j) {
            if (belongs_to_folder(&items[j], item->relative))
                item->preview[item->previewCount++] = items[j].smallIcon;
        }
    }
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
        if (found) show_folder(-1);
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
        lstrcmpiW(name, L"DV2ControlHost") || !IsWindowVisible(hwnd))
        return FALSE;
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!taskbar) return FALSE;
    DWORD shellPid = 0, windowPid = 0;
    GetWindowThreadProcessId(taskbar, &shellPid);
    GetWindowThreadProcessId(hwnd, &windowPid);
    return shellPid && shellPid == windowPid;
}

static HWND visible_native_start(void)
{
    HWND foreground = GetForegroundWindow();
    if (is_native_start(foreground)) return foreground;
    for (HWND hwnd = NULL; (hwnd = FindWindowExW(NULL, hwnd, L"DV2ControlHost", NULL));) {
        if (is_native_start(hwnd)) return hwnd;
    }
    return NULL;
}

static INPUT key_input(DWORD vk, DWORD scan, DWORD flags);

static void cancel_native_start(HWND hwnd)
{
    if (!is_native_start(hwnd)) return;
    PostMessageW(hwnd, WM_CANCELMODE, 0, 0);

    HWND foreground = GetForegroundWindow();
    if (foreground == hwnd || (foreground && GetAncestor(foreground, GA_ROOTOWNER) == hwnd)) {
        /* Let Explorer process Escape through its real input queue, including its menu loop. */
        INPUT escape[] = {
            key_input(VK_ESCAPE, 0, 0),
            key_input(VK_ESCAPE, 0, KEYEVENTF_KEYUP)
        };
        if (SendInput(ARRAYSIZE(escape), escape, sizeof(INPUT)) == ARRAYSIZE(escape)) return;
    }

    GUITHREADINFO state = {0};
    state.cbSize = sizeof(state);
    HWND focus = hwnd;
    if (GetGUIThreadInfo(GetWindowThreadProcessId(hwnd, NULL), &state) &&
        (state.hwndFocus == hwnd || IsChild(hwnd, state.hwndFocus)))
        focus = state.hwndFocus;
    PostMessageW(focus, WM_KEYDOWN, VK_ESCAPE, 1);
    PostMessageW(focus, WM_KEYUP, VK_ESCAPE, (LPARAM)0xc0000001);
}

static void replace_native_start(HWND hwnd)
{
    if (settingsOpen || !is_native_start(hwnd)) return;
    if (contextMenuOpen) EndMenu();
    if (IsWindowVisible(window)) hide_menu();
    nativeQuiet = FALSE;
    if (nativeMenu == hwnd) return;

    DWORD now = GetTickCount();
    if (!nativeMenu) {
        if (!SetTimer(window, NATIVE_RECOVERY_TIMER, NATIVE_RECOVERY_TICK, NULL)) return;
        nativeStarted = now;
    }
    nativeMenu = hwnd;
    nativeDismissedAt = now;
    nativeDismissRetried = FALSE;
    cancel_native_start(hwnd);
}

static void open_menu(void);

static void update_native_recovery(void)
{
    DWORD now = GetTickCount();
    HWND stock = visible_native_start();
    if (stock) {
        nativeQuiet = FALSE;
        if (now - nativeStarted >= NATIVE_RECOVERY_TIMEOUT) {
            nativeMenu = NULL;
            KillTimer(window, NATIVE_RECOVERY_TIMER);
            return;
        }
        if (stock != nativeMenu)
            replace_native_start(stock);
        else if (!nativeDismissRetried && now - nativeDismissedAt >= NATIVE_RETRY_DELAY) {
            nativeDismissRetried = TRUE;
            cancel_native_start(stock);
        }
        return;
    }
    if (!nativeQuiet) {
        nativeQuiet = TRUE;
        nativeQuietSince = now;
        return;
    }
    if (now - nativeQuietSince < NATIVE_QUIET_TIME) return;
    nativeMenu = NULL;
    KillTimer(window, NATIVE_RECOVERY_TIMER);
    open_menu();
}

static void CALLBACK observe_foreground(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                       LONG object, LONG child, DWORD thread, DWORD time)
{
    (void)hook;
    if (event == EVENT_OBJECT_SHOW) {
        if (object == OBJID_WINDOW && child == CHILDID_SELF && is_native_start(hwnd))
            PostMessageW(window, NATIVE_SHOWN, (WPARAM)hwnd, 0);
        return;
    }
    (void)thread;
    (void)time;
    if (hwnd && hwnd != window) PostMessageW(window, CHECK_FOREGROUND, (WPARAM)hwnd, 0);
}

static void open_menu(void)
{
    if (contextMenuOpen || nativeMenu || settingsOpen || IsWindowVisible(window)) return;
    HWND stock = integrationEnabled ? visible_native_start() : NULL;
    if (stock) {
        replace_native_start(stock);
        return;
    }
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", NULL);
    HWND button = start_button(taskbar);
    MONITORINFO monitor = {sizeof(monitor), {0}, {0}, 0};
    POINT origin = {0, 0};
    HMONITOR display = taskbar ? MonitorFromWindow(taskbar, MONITOR_DEFAULTTOPRIMARY) :
                                 MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    if (!GetMonitorInfoW(display, &monitor)) return;
    RECT work = monitor.rcWork, anchor;
    int width = min(menuWidth, work.right - work.left);
    int height = min(menuHeight, work.bottom - work.top);
    int x = work.left, y = work.bottom - height;
    if (GetWindowRect(button ? button : taskbar, &anchor)) {
        x = max(work.left, min(anchor.left, work.right - width));
        if (anchor.top < work.top || anchor.right <= work.left || anchor.left >= work.right)
            y = max(work.top, min(anchor.top, work.bottom - height));
    }
    openingMenu = TRUE;
    SetWindowPos(window, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE);
    if (GetWindowTextLengthW(search)) SetWindowTextW(search, L"");
    set_scroll(0);
    stock = integrationEnabled ? visible_native_start() : NULL;
    if (stock) {
        openingMenu = FALSE;
        replace_native_start(stock);
        return;
    }
    ShowWindow(window, SW_SHOWNOACTIVATE);
    RedrawWindow(window, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    SetForegroundWindow(window);
    HWND current = GetForegroundWindow();
    passiveForeground = current == window ? NULL : current;
    if (current == window) SetFocus(search);
    openingMenu = FALSE;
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
                    if (hit && PostMessageW(window, TOGGLE, 0, 0)) {
                        interceptedClick = TRUE;
                        return 1;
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

static LRESULT CALLBACK folder_proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_COMMAND || message == WM_NOTIFY || message == WM_DRAWITEM)
        return SendMessageW(window, message, wParam, lParam);
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(hwnd, &paint);
        RECT rect = client(hwnd);
        FillRect(dc, &rect, GetSysColorBrush(COLOR_WINDOW));
        int titleTop = folderPage ? 34 : 1;
        int titleBottom = folderPage ? 68 : 38;
        RECT titleBand = {1, titleTop, rect.right - 1, titleBottom};
        if (!folderPage) {
            draw_panel(dc, titleBand, SPP_USERPANE, COLOR_ACTIVECAPTION);
            FrameRect(dc, &rect, GetSysColorBrush(COLOR_3DSHADOW));
        }
        RECT rule = {folderPage ? 14 : 1, titleBottom, rect.right - (folderPage ? 14 : 1), titleBottom + 1};
        FillRect(dc, &rule, GetSysColorBrush(COLOR_3DSHADOW));
        if (folderIcon >= 0)
            ImageList_Draw(smallIcons, folderIcon, dc, 14, (titleTop + titleBottom - 16) / 2, ILD_TRANSPARENT);
        RECT title = {folderIcon >= 0 ? 37 : 14, titleTop, rect.right - (folderPage ? 14 : 67), titleBottom};
        HFONT oldFont = SelectObject(dc, folderFont ? folderFont : menuFont);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, folderPage ? GetSysColor(COLOR_WINDOWTEXT) : panel_text(SPP_USERPANE, COLOR_BTNTEXT));
        DrawTextW(dc, folderCaption, -1, &title,
                  DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (folderEmpty) {
            RECT empty = {14, titleBottom + 5, rect.right - 14, rect.bottom - 12};
            SelectObject(dc, menuFont);
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
            DrawTextW(dc, L"No shortcuts", -1, &empty, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        }
        SelectObject(dc, oldFont);
        EndPaint(hwnd, &paint);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static void close_folder(void)
{
    KillTimer(window, FOLDER_SLIDE_TIMER);
    folderSlideWidth = 0;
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
        SetWindowPos(folderCard, NULL, position, 0, 0, 0,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSIZE);
        return;
    }
    KillTimer(window, FOLDER_SLIDE_TIMER);
    folderSlideWidth = 0;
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

static void show_folder(int index)
{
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
    lstrcpyW(folderCaption, looseFolder ? L"Other shortcuts" : name ? name + 1 : openFolder);
    KillTimer(window, FOLDER_SLIDE_TIMER);
    folderSlideWidth = 0;
    if (folderPage) ShowScrollBar(content, SB_VERT, FALSE);
    RECT rect = client(content);
    int width = folderPage ? rect.right : min(442, max(1, rect.right - 28));
    int usableWidth = max(1, width - 28 - GetSystemMetrics(SM_CXVSCROLL));
    int columns = max(1, usableWidth / max(tileWidth, 76));
    int columnWidth = max(1, usableWidth / columns);
    ListView_SetIconSpacing(folderList, columnWidth, iconSize + 42);
    HDC labels = GetDC(folderList);
    HFONT previousFont = labels ? SelectObject(labels, menuFont) : NULL;
    SendMessageW(folderList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(folderList);
    for (size_t i = 0; i < count; ++i) {
        Item *item = &items[i];
        if (looseFolder ? !item->topLevel || item->folder : !belongs_to_folder(item, openFolder))
            continue;
        LVITEMW row = {0};
        row.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
        row.iItem = ListView_GetItemCount(folderList);
        WCHAR label[MAX_PATH];
        folder_tile_label(labels, item->name, max(1, columnWidth - 14), label);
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
    int height = min(max(1, rect.bottom - 24), 61 + min(4, rows) * (iconSize + 42));
    BOOL hasParent = name && !looseFolder;
    if (hasParent) height = min(max(1, rect.bottom - 24), height + 29);
    if (folderPage) {
        width = rect.right;
        height = rect.bottom;
    }
    BOOL animate = folderPage && index >= 0;
    int x = folderPage ? (animate ? width : 0) : (rect.right - width) / 2;
    int y = folderPage ? 0 : (rect.bottom - height) / 2;
    ShowWindow(view, SW_HIDE);
    ShowWindow(pinsToggle, SW_HIDE);
    SetWindowPos(folderCard, HWND_TOP, x, y, width, height, SWP_NOACTIVATE | SWP_NOREDRAW);
    MoveWindow(folderClose, width - 58, 7, 48, 24, TRUE);
    MoveWindow(folderBack, 12, folderPage ? 7 : height - 29, 72, 22, TRUE);

    ShowWindow(folderClose, folderPage ? SW_HIDE : SW_SHOWNA);
    ShowWindow(folderBack, folderPage || hasParent ? SW_SHOWNA : SW_HIDE);
    int listTop = folderPage ? PAGE_LIST_TOP : CARD_LIST_TOP;
    int listBottom = !folderPage && hasParent ? 33 : 11;
    MoveWindow(folderList, 12, listTop, max(1, width - 24), max(1, height - listTop - listBottom), TRUE);
    ListView_Arrange(folderList, LVA_DEFAULT);
    SendMessageW(folderList, WM_SETREDRAW, TRUE, 0);
    ShowWindow(folderList, folderEmpty ? SW_HIDE : SW_SHOWNA);
    ShowWindow(folderCard, SW_SHOWNOACTIVATE);
    InvalidateRect(content, NULL, FALSE);
    RedrawWindow(folderCard, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
    if (animate) start_folder_slide(width, 0, FALSE);
    SetFocus(folderPage ? folderBack : folderClose);
}

static void parent_folder(void)
{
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
    show_folder(-1);
    if (folderPage) start_folder_slide(-client(content).right, 0, FALSE);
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
    if (viewMode == CATEGORY) return L"View: Category";
    if (viewMode == LIST) return L"View: List";
    return L"View: Grid";
}

static void change_view(void)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING | (viewMode == CATEGORY ? MF_CHECKED : 0), 3, L"Category");
    AppendMenuW(menu, MF_STRING | (viewMode == GRID ? MF_CHECKED : 0), 1, L"Grid");
    AppendMenuW(menu, MF_STRING | (viewMode == LIST ? MF_CHECKED : 0), 2, L"List");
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

static void open_system_link(int index)
{
    const SystemLink *link = &systemLinks[index];
    hide_menu();
    BOOL opened = FALSE;
    if (link->method) {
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
    if (!opened) MessageBoxW(NULL, link->label, L"Could not open system shortcut", MB_ICONERROR);
}

static void session_action(BOOL logoff)
{
    hide_menu();
    if (!logoff) {
        if (FAILED(shell_dialog(L"ShutdownWindows")))
            MessageBoxW(NULL, L"Could not open the Windows power dialog.", L"StartXP", MB_ICONERROR);
        return;
    }
    if (MessageBoxW(NULL, L"Log off this Windows session?", L"Log Off Windows",
                    MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES &&
        !ExitWindowsEx(EWX_LOGOFF, 0))
        MessageBoxW(NULL, L"Windows could not log off this session.", L"StartXP", MB_ICONERROR);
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
        lstrcatW(path, L"\\shell32.dll");
        if (!systemIcons[SEARCH_LINK]) ExtractIconExW(path, -23, NULL, &systemIcons[SEARCH_LINK], 1);
        if (!systemIcons[RUN_LINK]) ExtractIconExW(path, -25, NULL, &systemIcons[RUN_LINK], 1);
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

static BOOL session_strip(SIZE strip, int *cell)
{
    if (strip.cx <= 0 || strip.cy <= 0 || strip.cx % 3 != 0 ||
        strip.cx / 3 > 40 || strip.cy > 26)
        return FALSE;
    *cell = strip.cx / 3;
    return TRUE;
}

static int paint_session_icon(HDC dc, int x, RECT row, BOOL logoff, BOOL active)
{
    int index = logoff ? 1 : 2;
    int state = active && theme && IsThemePartDefined(theme, SPP_LOGOFFBUTTONS, SPLS_HOT) ?
                SPLS_HOT : SPLS_NORMAL;
    SIZE strip;
    int cell;
    if (theme && SUCCEEDED(GetThemePartSize(theme, dc, SPP_LOGOFFBUTTONS, state, NULL, TS_TRUE, &strip)) &&
        session_strip(strip, &cell)) {
        int y = (row.top + row.bottom - strip.cy) / 2;
        RECT clip = {x, y, x + cell, y + strip.cy};
        RECT image = {x - cell * index, y, x - cell * index + strip.cx, y + strip.cy};
        if (SUCCEEDED(DrawThemeBackground(theme, dc, SPP_LOGOFFBUTTONS, state, &image, &clip)))
            return cell;
    }

    BITMAP bitmap;
    if (!lunaSessionIcons || !GetObjectW(lunaSessionIcons, sizeof(bitmap), &bitmap) ||
        !session_strip((SIZE){bitmap.bmWidth, bitmap.bmHeight}, &cell))
        return 0;

    HDC source = CreateCompatibleDC(dc);
    if (!source) return 0;
    HBITMAP previous = SelectObject(source, lunaSessionIcons);
    BOOL painted = FALSE;
    if (previous) {
        int y = (row.top + row.bottom - bitmap.bmHeight) / 2;
        COLORREF transparent = GetPixel(source, 0, 0);
        painted = TransparentBlt(dc, x, y, cell, bitmap.bmHeight,
                                 source, cell * index, 0, cell, bitmap.bmHeight, transparent);
        SelectObject(source, previous);
    }
    DeleteDC(source);
    return painted ? cell : 0;
}

static LRESULT CALLBACK action_hover(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                     UINT_PTR subclass, DWORD_PTR data)
{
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

static void paint_action(const DRAWITEMSTRUCT *draw)
{
    const BOOL power = draw->CtlID == SESSION_LOGOFF || draw->CtlID == SESSION_SHUTDOWN;
    const int link = power ? -1 : (int)draw->CtlID - SYSTEM_FIRST;
    BOOL hoveredButton = hoveredAction == draw->hwndItem;
    BOOL active = hoveredButton || (draw->itemState & (ODS_SELECTED | ODS_FOCUS));
    RECT bounds = draw->rcItem;
    HDC dc = draw->hDC;
    int part = power ? SPP_LOGOFF : SPP_PLACESLIST;
    COLORREF text = power ? panel_text(part, COLOR_BTNTEXT) : placesText;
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
    if (active && !power) {
        FillRect(dc, &bounds, GetSysColorBrush(COLOR_HIGHLIGHT));
        text = GetSysColor(COLOR_HIGHLIGHTTEXT);
    }
    int x = bounds.left + 7, y = (bounds.top + bounds.bottom - 16) / 2;
    int iconWidth = 19;
    if (power) {
        BOOL highlighted = hoveredButton || (draw->itemState & (ODS_HOTLIGHT | ODS_SELECTED));
        iconWidth = paint_session_icon(dc, x, bounds, draw->CtlID == SESSION_LOGOFF, highlighted);
    } else if (systemIcons[link]) {
        DrawIconEx(dc, x, y, systemIcons[link], 16, 16, 0, NULL, DI_NORMAL);
    } else if (link != SEARCH_LINK && link != RUN_LINK) {
        DrawIconEx(dc, x, y, LoadIconW(NULL, IDI_APPLICATION), 16, 16, 0, NULL, DI_NORMAL);
    }
    WCHAR label[64];
    GetWindowTextW(draw->hwndItem, label, ARRAYSIZE(label));
    HFONT previous = SelectObject(dc, !power && link < 2 && headingFont ? headingFont : menuFont);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, text);
    bounds.left += 10 + iconWidth;
    bounds.right -= 3;
    DrawTextW(dc, label, -1, &bounds, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (power && (draw->itemState & ODS_FOCUS) && !(draw->itemState & ODS_NOFOCUSRECT) &&
        !(SendMessageW(draw->hwndItem, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
        SIZE size;
        if (GetTextExtentPoint32W(dc, label, lstrlenW(label), &size)) {
            int top = (bounds.top + bounds.bottom - size.cy) / 2;
            RECT focus = {bounds.left - 1, top - 1, min(bounds.right, bounds.left + size.cx + 1),
                          top + size.cy + 1};
            DrawFocusRect(dc, &focus);
        }
    }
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
        const int indexes[] = {VIEW_LARGEICONS, VIEW_LIST, VIEW_VIEWMENU};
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

static void paint_utility(const DRAWITEMSTRUCT *draw)
{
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
    HICON icon = fold ? NULL : back ? backIcon : footer ? systemIcons[2] : viewIcons[viewMode];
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

static void close_theme(void)
{
    if (theme) CloseThemeData(theme);
    if (explorerTheme) CloseThemeData(explorerTheme);
    if (ownsMenuFont) DeleteObject(menuFont);
    if (headingFont) DeleteObject(headingFont);
    if (folderFont) DeleteObject(folderFont);
    if (accountFont) DeleteObject(accountFont);
}

static void load_theme(void)
{
    close_theme();
    ++themeRevision;
    theme = OpenThemeData(window, L"StartPanel");
    explorerTheme = OpenThemeData(content, L"ExplorerBar");
    load_fold_glyphs();
    accountHeight = XP_ACCOUNT_HEIGHT;
    RECT nativeHeader;
    if (theme && SUCCEEDED(GetThemeRect(theme, SPP_USERPANE, 0, TMT_DEFAULTPANESIZE, &nativeHeader))) {
        int height = nativeHeader.bottom - nativeHeader.top;
        if (height >= XP_ACCOUNT_HEIGHT && height <= 96)
            accountHeight = height;
    }
    programLeftEdge = CLASSIC_EDGE;
    programRightEdge = CLASSIC_EDGE;
    MARGINS sizing = {0};
    if (theme && SUCCEEDED(GetThemeMargins(theme, NULL, SPP_PROGLIST, 0,
                                           TMT_SIZINGMARGINS, NULL, &sizing)) &&
        sizing.cxLeftWidth > 0) {
        programLeftEdge = sizing.cxLeftWidth;
    }
    if (theme && SUCCEEDED(GetThemeMargins(theme, NULL, SPP_PLACESLIST, 0,
                                           TMT_SIZINGMARGINS, NULL, &sizing)) &&
        sizing.cxRightWidth > 0) {
        programRightEdge = sizing.cxRightWidth;
    }
    placesText = panel_text(SPP_PLACESLIST, COLOR_BTNTEXT);
    groupColor = mix_colors(theme_sample(SPP_PROGLIST, COLOR_WINDOW), GetSysColor(COLOR_HIGHLIGHT), 13);

    NONCLIENTMETRICSW metrics = {0};
    metrics.cbSize = sizeof(metrics);
    LOGFONTW font = {0};
    menuFont = NULL;
    ownsMenuFont = FALSE;
    headingFont = NULL;
    folderFont = NULL;
    accountFont = NULL;
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0)) {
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

static INT_PTR CALLBACK layout_dialog(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (message) {
    case WM_INITDIALOG:
        for (size_t i = 0; i < ARRAYSIZE(settingsFields); ++i) {
            NumberSetting *field = &settingsFields[i];
            SendDlgItemMessageW(dialog, field->control, EM_SETLIMITTEXT, 4, 0);
            SetDlgItemInt(dialog, field->control, (UINT)*field->value, FALSE);
        }
        SendDlgItemMessageW(dialog, IDC_VIEW_MODE, CB_ADDSTRING, 0, (LPARAM)L"Grid");
        SendDlgItemMessageW(dialog, IDC_VIEW_MODE, CB_ADDSTRING, 0, (LPARAM)L"List");
        SendDlgItemMessageW(dialog, IDC_VIEW_MODE, CB_ADDSTRING, 0, (LPARAM)L"Category");
        SendDlgItemMessageW(dialog, IDC_VIEW_MODE, CB_SETCURSEL, viewMode, 0);
        CheckDlgButton(dialog, IDC_SHOW_LINKS, showSystemLinks ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, IDC_FOLDER_PAGE, folderPage ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, IDC_START_WITH_WINDOWS, startup_enabled() ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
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
                    wsprintfW(messageText, L"%s must be between %u and %u.",
                              field->key, field->minimum, field->maximum);
                    MessageBoxW(dialog, messageText, L"StartXP Settings", MB_ICONINFORMATION);
                    SetFocus(GetDlgItem(dialog, field->control));
                    return TRUE;
                }
            }

            BOOL startup = IsDlgButtonChecked(dialog, IDC_START_WITH_WINDOWS) == BST_CHECKED;
            if (startup != startup_enabled() && !set_startup(startup)) {
                MessageBoxW(dialog, L"Could not change startup for this Windows account.",
                            L"StartXP Settings", MB_ICONWARNING);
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
            folderPage = IsDlgButtonChecked(dialog, IDC_FOLDER_PAGE) == BST_CHECKED;
            if (!WritePrivateProfileStringW(L"Layout", L"FolderPage", folderPage ? L"1" : L"0", settings))
                saved = FALSE;
            if (!WritePrivateProfileStringW(L"Layout", L"View", viewMode == CATEGORY ? L"2" :
                                            viewMode == LIST ? L"1" : L"0", settings))
                saved = FALSE;
            if (!WritePrivateProfileStringW(L"Layout", L"SystemLinks", showSystemLinks ? L"1" : L"0", settings))
                saved = FALSE;
            if (!saved) MessageBoxW(dialog, L"Some settings could not be saved to disk.",
                                    L"StartXP Settings", MB_ICONWARNING);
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
    INT_PTR result = DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDD_LAYOUT), NULL,
                                     layout_dialog, 0);
    settingsOpen = FALSE;
    if (result == IDC_EXIT_STARTXP) {
        DestroyWindow(window);
        return;
    }
    if (result == -1) MessageBoxW(NULL, L"Could not open StartXP Settings.", L"StartXP", MB_ICONERROR);
    if (result == IDOK) {
        if (previousIconSize != iconSize) update_catalog();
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
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
            RECT rect = client(hwnd);
            rect.left += 3;
            DrawTextW(dc, L"Search programs", -1, &rect, DT_SINGLELINE | DT_VCENTER);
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

static void load_user_assets(void)
{
    USER_INFO_10 *userInfo = NULL;
    if (NetUserGetInfo(NULL, accountName, 10, (LPBYTE *)&userInfo) == NERR_Success && userInfo) {
        if (userInfo->usri10_full_name && userInfo->usri10_full_name[0] &&
            lstrcmpiW(userInfo->usri10_full_name, L"%USERNAME_HEADER%"))
            lstrcpynW(accountDisplayName, userInfo->usri10_full_name, ARRAYSIZE(accountDisplayName));
        NetApiBufferFree(userInfo);
    }
    accountPicture = load_account_picture();
    load_system_icons();
    layout();
    InvalidateRect(window, NULL, FALSE);
}

static void paint_account(HDC dc, int width)
{
    RECT header = {0, 0, width, accountHeight};
    draw_panel(dc, header, SPP_USERPANE, COLOR_ACTIVECAPTION);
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
        FrameRect(dc, &flat, GetSysColorBrush(COLOR_3DSHADOW));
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
    if (message == taskbarCreated && taskbarCreated != 0) {
        sync_start_button(IsWindowVisible(hwnd));
        return 0;
    }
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
        if (!SendMessageW(search, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search programs"))
            SetWindowSubclass(search, search_cue, 1, 0);
        content = CreateWindowExW(WS_EX_CONTROLPARENT, L"StartXP.Content", NULL,
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_CLIPCHILDREN,
                                 0, 0, 0, 0, hwnd, NULL, GetModuleHandleW(NULL), NULL);
        view = control(L"BUTTON", view_label(), WS_TABSTOP | BS_OWNERDRAW, VIEW);
        SetParent(view, content);
        SetWindowSubclass(view, action_hover, 1, 1);
        pinsToggle = control(L"BUTTON", L"Show less", WS_TABSTOP | BS_OWNERDRAW, PINS_TOGGLE);
        SetParent(pinsToggle, content);
        SetWindowSubclass(pinsToggle, action_hover, 1, 1);
        folderCard = CreateWindowExW(WS_EX_CONTROLPARENT, L"StartXP.Folder", NULL,
                                    WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 0, 0,
                                    content, NULL, GetModuleHandleW(NULL), NULL);
        folderBack = control(L"BUTTON", L"Back", WS_TABSTOP | BS_OWNERDRAW, FOLDER_BACK);
        SetWindowSubclass(folderBack, action_hover, 1, 1);
        folderClose = control(L"BUTTON", L"Close", WS_TABSTOP, FOLDER_CLOSE);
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
        options = control(L"BUTTON", L"Settings", WS_TABSTOP | BS_OWNERDRAW, OPTIONS);
        SetWindowSubclass(options, action_hover, 1, 1);
        load_view_icons();
        for (size_t i = 0; i < ARRAYSIZE(systemButtons); ++i) {
            systemButtons[i] = control(L"BUTTON", systemLinks[i].label, WS_TABSTOP | BS_OWNERDRAW,
                                       SYSTEM_FIRST + (int)i);
            SetWindowSubclass(systemButtons[i], action_hover, 1, 0);
        }
        logoffButton = control(L"BUTTON", L"Log Off", WS_TABSTOP | BS_OWNERDRAW, SESSION_LOGOFF);
        shutdownButton = control(L"BUTTON", L"Turn Off Computer", WS_TABSTOP | BS_OWNERDRAW, SESSION_SHUTDOWN);
        SetWindowSubclass(logoffButton, action_hover, 1, 0);
        SetWindowSubclass(shutdownButton, action_hover, 1, 0);
        lunaSessionIcons = load_luna_bitmap(L"BLUE_STARTPANELLOGOFFBUTTONS_BMP");
        lunaAvatarFrame = load_luna_bitmap(L"BLUE_USERTILEBACKGROUND_BMP");
        load_theme();
        return content && search && view && pinsToggle && options &&
               folderCard && folderClose && folderBack && folderList ? 0 : -1;
    }
    case WM_SIZE:
        layout();
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(hwnd, &paint);
        RECT rect = client(hwnd);
        paint_account(dc, rect.right);
        RECT searchBar = {0, accountHeight, rect.right, accountHeight + SEARCH_BAR_HEIGHT};
        RECT footer = menu_band(SPP_LOGOFF);
        draw_panel(dc, searchBar, SPP_PLACESLIST, COLOR_BTNFACE);
        RECT programs = {showSystemLinks ? SIDEBAR_WIDTH : 0, searchBar.bottom,
                         rect.right, footer.top};
        if (showSystemLinks) {
            RECT sidebar = menu_band(SPP_PLACESLIST);
            RECT visible = {sidebar.left, sidebar.top, SIDEBAR_WIDTH, sidebar.bottom};
            int saved = SaveDC(dc);
            if (saved) {
                IntersectClipRect(dc, visible.left, visible.top, visible.right, visible.bottom);
                draw_panel(dc, sidebar, SPP_PLACESLIST, COLOR_BTNFACE);
                RestoreDC(dc, saved);
            } else {
                FillRect(dc, &visible, GetSysColorBrush(COLOR_BTNFACE));
            }
            RECT rule = {max(15, programLeftEdge + 8), sidebar.top + 73,
                         SIDEBAR_WIDTH - 15, sidebar.top + 74};
            FillRect(dc, &rule, GetSysColorBrush(COLOR_3DSHADOW));
        }
        paint_program_frame(dc, programs);
        RECT leftPane = {0, searchBar.top, showSystemLinks ? SIDEBAR_WIDTH : searchBar.right,
                         showSystemLinks ? programs.bottom : searchBar.bottom};
        paint_outer_edge(dc, leftPane, TRUE);
        paint_program_separator(dc, searchBar);
        paint_program_separator(dc, (RECT){0, programs.top, programs.right, programs.bottom});
        if (systemIcons[SEARCH_LINK])
            DrawIconEx(dc, 23, accountHeight + 14, systemIcons[SEARCH_LINK], 16, 16, 0, NULL, DI_NORMAL);
        draw_panel(dc, footer, SPP_LOGOFF, COLOR_BTNFACE);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
    case WM_SETTINGCHANGE:
        load_theme();
        layout();
        if (IsWindowVisible(hwnd)) sync_start_button(TRUE);
        break;
    case WM_SHOWWINDOW:
        if (integrationEnabled) PostMessageW(hwnd, SYNC_START_BUTTON, 0, 0);
        break;
    case SYNC_START_BUTTON:
        sync_start_button(IsWindowVisible(hwnd));
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) {
            if (!openingMenu && !contextMenuOpen && !IsChild(hwnd, (HWND)lParam))
                hide_menu();
            return 0;
        }
        passiveForeground = NULL;
        break;
    case WM_MOUSEWHEEL:
        scroll_wheel(wParam);
        return 0;
    case NATIVE_SHOWN:
        replace_native_start((HWND)wParam);
        return 0;
    case CHECK_FOREGROUND: {
        HWND foreground = GetForegroundWindow();
        if (foreground == (HWND)wParam && is_native_start(foreground))
            replace_native_start(foreground);
        else if (foreground_dismisses_menu(foreground, (HWND)wParam))
            hide_menu();
        return 0;
    }
    case WM_TIMER:
        if (wParam == FOLDER_SLIDE_TIMER) {
            update_folder_slide();
            return 0;
        }
        if (wParam == NATIVE_RECOVERY_TIMER) {
            if (nativeMenu) update_native_recovery();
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
        if (wParam == PINS_TOGGLE || wParam == VIEW || wParam == OPTIONS || wParam == FOLDER_BACK) {
            paint_utility((const DRAWITEMSTRUCT *)lParam);
            return TRUE;
        }
        if ((wParam >= SYSTEM_FIRST && wParam < SYSTEM_FIRST + ARRAYSIZE(systemButtons)) ||
            wParam == SESSION_LOGOFF || wParam == SESSION_SHUTDOWN) {
            paint_action((const DRAWITEMSTRUCT *)lParam);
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
            SetWindowTextW(pinsToggle, pinsExpanded ? L"Show less" : L"Show more");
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
        sync_start_button(FALSE);
        if (buttonWatchEvent) CloseHandle(buttonWatchEvent);
        KillTimer(hwnd, NATIVE_RECOVERY_TIMER);
        KillTimer(hwnd, FOLDER_SLIDE_TIMER);
        if (foregroundHook) UnhookWinEvent(foregroundHook);
        if (nativeShowHook) UnhookWinEvent(nativeShowHook);
        if (accountPicture) DeleteObject(accountPicture);
        if (lunaSessionIcons) DeleteObject(lunaSessionIcons);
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
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command, int show)
{
    (void)previous;
    (void)show;
    int watchResult = watch_explorer_button(command);
    if (watchResult >= 0) return watchResult;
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
        WritePrivateProfileStringW(L"Layout", L"Width", L"640", settings);
        WritePrivateProfileStringW(L"Layout", L"Height", L"530", settings);
        WritePrivateProfileStringW(L"Layout", L"TileWidth", L"88", settings);
    }
    menuWidth = setting(L"Width", 640, 420, 1200);
    menuHeight = setting(L"Height", 530, 380, 1000);
    tileWidth = setting(L"TileWidth", 88, 64, 160);
    cornerRadius = setting(L"Radius", 5, 0, 20);
    showSystemLinks = setting(L"SystemLinks", 1, 0, 1) != 0;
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
    cls.lpszClassName = L"StartXP.Launcher";
    if (!RegisterClassW(&cls)) return 1;
    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, cls.lpszClassName, L"StartXP",
                               WS_POPUP | WS_CLIPCHILDREN,
                               0, 0, menuWidth, menuHeight, NULL, NULL, instance, NULL);
    if (!hwnd) return 1;
    if (!RegisterHotKey(hwnd, 1, MOD_CONTROL | MOD_SHIFT, VK_SPACE))
        MessageBoxW(hwnd, L"Ctrl+Shift+Space is already in use.", L"StartXP", MB_ICONWARNING);
    if (lstrcmpiW(command, L"--standalone")) {
        integrationEnabled = TRUE;
        inputReady = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (inputReady) {
            inputThread = CreateThread(NULL, 0, run_input_hooks, instance, 0, &inputThreadId);
            if (inputThread) WaitForSingleObject(inputReady, INFINITE);
            CloseHandle(inputReady);
        }
        foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                                         NULL, observe_foreground, 0, 0,
                                         WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        nativeShowHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW,
                                         NULL, observe_foreground, 0, 0,
                                         WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        HWND stock = startup ? visible_native_start() : NULL;
        if (stock) replace_native_start(stock);
        if ((!keyboard || !mouse) && !startup)
            MessageBoxW(hwnd, L"Some Start inputs could not be hooked. Use Ctrl+Shift+Space.",
                        L"StartXP", MB_ICONWARNING);
    }
    const int folders[] = {CSIDL_STARTMENU, CSIDL_COMMON_STARTMENU};
    for (size_t i = 0; i < ARRAYSIZE(folders); ++i) {
        if (SUCCEEDED(SHGetFolderPathW(NULL, folders[i], NULL, SHGFP_TYPE_CURRENT, roots[i])))
            watches[i] = FindFirstChangeNotificationW(roots[i], TRUE, FILE_NOTIFY_CHANGE_FILE_NAME |
                                                       FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
        else
            roots[i][0] = 0;
    }
    if (!startup) {
        load_user_assets();
        open_menu();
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
        if (message.message == WM_MOUSEWHEEL && message.hwnd == search) {
            scroll_wheel(message.wParam);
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
                select_entry(searching ? selected : edge_entry(1));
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
