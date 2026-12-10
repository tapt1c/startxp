#define _WIN32_WINNT 0x0501
#define WINVER 0x0501
#define _WIN32_IE 0x0600
#ifndef UNICODE
#define UNICODE
#endif
#define _UNICODE
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <stdlib.h>
#include <wchar.h>

enum { SEARCH = 100, PINNED, APPS, VIEW, QUIT, OPTIONS, TOGGLE = WM_APP + 1 };
#define REPLAY_MARK ((ULONG_PTR)0x53545850)

typedef struct {
    WCHAR path[MAX_PATH];
    WCHAR name[MAX_PATH];
    int icon;
    BOOL pinned;
} Item;

static Item *items;
static size_t count, capacity;
static HWND window, search, pins, apps, searchLabel, pinnedLabel, appsLabel, view, quit, options;
static HHOOK keyboard, mouse;
static HIMAGELIST largeIcons, smallIcons;
static WCHAR settings[MAX_PATH];
static BOOL grid, interceptedClick, winForwarded, contextMenuOpen;
static DWORD pendingWin;
static HWND pressedButton;
static int menuWidth, menuHeight, tileWidth;
static HTHEME theme;

static int setting(const WCHAR *name, int fallback, int low, int high)
{
    int value = (int)GetPrivateProfileIntW(L"Layout", name, fallback, settings);
    return max(low, min(high, value));
}

static void save_pin(const Item *item)
{
    WritePrivateProfileStringW(L"Pinned", item->path, item->pinned ? L"1" : NULL, settings);
}

static void add_item(const WCHAR *path, const WCHAR *filename)
{
    const WCHAR *extension = wcsrchr(filename, L'.');
    if (!extension || (_wcsicmp(extension, L".lnk") && _wcsicmp(extension, L".url") &&
                       _wcsicmp(extension, L".pif") && _wcsicmp(extension, L".appref-ms")))
        return;

    if (count == capacity) {
        size_t next = capacity ? capacity * 2 : 64;
        Item *grown = realloc(items, next * sizeof(*items));
        if (!grown) return;
        items = grown;
        capacity = next;
    }

    Item *item = &items[count++];
    lstrcpyW(item->path, path);
    lstrcpynW(item->name, filename, (int)(extension - filename) + 1);
    item->pinned = GetPrivateProfileIntW(L"Pinned", path, 0, settings) != 0;

    SHFILEINFOW info;
    HICON icon = NULL;
    if (SHGetFileInfoW(path, 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON))
        icon = info.hIcon;
    item->icon = ImageList_AddIcon(largeIcons, icon ? icon : LoadIconW(NULL, IDI_APPLICATION));
    if (icon) DestroyIcon(icon);
    icon = NULL;
    if (SHGetFileInfoW(path, 0, &info, sizeof(info), SHGFI_ICON | SHGFI_SMALLICON))
        icon = info.hIcon;
    ImageList_AddIcon(smallIcons, icon ? icon : LoadIconW(NULL, IDI_APPLICATION));
    if (icon) DestroyIcon(icon);
}

static void scan_folder(const WCHAR *folder)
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
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            scan_folder(path);
        else
            add_item(path, entry.cFileName);
    } while (FindNextFileW(scan, &entry));

    FindClose(scan);
}

static int compare_items(const void *left, const void *right)
{
    const Item *a = left, *b = right;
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

static void layout(void)
{
    RECT rect;
    GetClientRect(window, &rect);
    int width = rect.right, height = rect.bottom;
    int padding = 18, top = 74;
    WCHAR query[2];
    BOOL searching = GetWindowTextW(search, query, 2) != 0;
    int pinnedHeight = setting(L"PinnedHeight", 132, 64, 190);

    MoveWindow(searchLabel, padding, 10, width - padding * 2, 17, TRUE);
    MoveWindow(search, padding, 30, width - padding * 2, 27, TRUE);
    ShowWindow(pins, searching ? SW_HIDE : SW_SHOW);
    ShowWindow(pinnedLabel, searching ? SW_HIDE : SW_SHOW);
    if (!searching) {
        MoveWindow(pinnedLabel, padding, top, width - 36, 20, TRUE);
        MoveWindow(pins, padding, top + 23, width - 36, pinnedHeight, TRUE);
        top += pinnedHeight + 35;
    }
    SetWindowTextW(appsLabel, searching ? L"Search results" : L"All programs");
    MoveWindow(appsLabel, padding, top + 4, width - 136, 22, TRUE);
    MoveWindow(view, width - padding - 92, top, 92, 24, TRUE);
    MoveWindow(apps, padding, top + 30, width - 36, max(0, height - top - 75), TRUE);
    MoveWindow(options, padding, height - 33, 92, 24, TRUE);
    MoveWindow(quit, width - padding - 92, height - 33, 92, 24, TRUE);
}

static void insert_item(HWND list, size_t index)
{
    LVITEMW row = {0};
    row.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
    row.iItem = ListView_GetItemCount(list);
    row.pszText = items[index].name;
    row.iImage = items[index].icon;
    row.lParam = (LPARAM)index;
    ListView_InsertItem(list, &row);
}

static void refresh(void)
{
    WCHAR query[MAX_PATH];
    GetWindowTextW(search, query, MAX_PATH);
    SendMessageW(pins, WM_SETREDRAW, FALSE, 0);
    SendMessageW(apps, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(pins);
    ListView_DeleteAllItems(apps);
    for (size_t i = 0; i < count; ++i) {
        if (!query[0] && items[i].pinned) insert_item(pins, i);
        if (matches(items[i].name, query)) insert_item(apps, i);
    }
    ListView_Arrange(pins, LVA_DEFAULT);
    if (grid) ListView_Arrange(apps, LVA_DEFAULT);
    if (ListView_GetItemCount(apps))
        ListView_SetItemState(apps, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    SendMessageW(pins, WM_SETREDRAW, TRUE, 0);
    SendMessageW(apps, WM_SETREDRAW, TRUE, 0);
    layout();
    InvalidateRect(pins, NULL, TRUE);
    InvalidateRect(apps, NULL, TRUE);
}

static Item *get_item(HWND list, int index)
{
    LVITEMW row = {0};
    row.mask = LVIF_PARAM;
    row.iItem = index;
    if (index < 0 || !ListView_GetItem(list, &row) || (size_t)row.lParam >= count)
        return NULL;
    return &items[row.lParam];
}

static void launch(HWND list)
{
    Item *item = get_item(list, ListView_GetNextItem(list, -1, LVNI_SELECTED));
    if (!item) return;
    if ((INT_PTR)ShellExecuteW(window, L"open", item->path, NULL, NULL, SW_SHOWNORMAL) <= 32)
        MessageBoxW(window, item->name, L"Could not open shortcut", MB_ICONERROR);
    else
        ShowWindow(window, SW_HIDE);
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

static void toggle_menu(void)
{
    if (contextMenuOpen) return;
    if (IsWindowVisible(window)) {
        ShowWindow(window, SW_HIDE);
        return;
    }
    ListView_DeleteAllItems(pins);
    ListView_DeleteAllItems(apps);
    ImageList_RemoveAll(largeIcons);
    ImageList_RemoveAll(smallIcons);
    count = 0;
    WCHAR folder[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_STARTMENU, NULL, SHGFP_TYPE_CURRENT, folder)))
        scan_folder(folder);
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_COMMON_STARTMENU, NULL, SHGFP_TYPE_CURRENT, folder)))
        scan_folder(folder);
    if (count) qsort(items, count, sizeof(*items), compare_items);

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
    SetWindowPos(window, HWND_TOPMOST, x, y, width, height, 0);
    SetWindowTextW(search, L"");
    refresh();
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    SetFocus(search);
}

static LRESULT CALLBACK mouse_hook(int code, WPARAM message, LPARAM data)
{
    if (code == HC_ACTION && (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP)) {
        POINT point = ((const MSLLHOOKSTRUCT *)data)->pt;
        HWND button = start_button(FindWindowW(L"Shell_TrayWnd", NULL));
        RECT rect;
        BOOL hit = button && GetWindowRect(button, &rect) && PtInRect(&rect, point) &&
                   WindowFromPoint(point) == button;
        if (message == WM_LBUTTONDOWN && hit) {
            interceptedClick = TRUE;
            pressedButton = button;
            return 1;
        }
        if (message == WM_LBUTTONUP && interceptedClick) {
            interceptedClick = FALSE;
            if (hit && pressedButton == button) PostMessageW(window, TOGGLE, 0, 0);
            return 1;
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
        if (!(key->flags & LLKHF_INJECTED) && key->dwExtraInfo != REPLAY_MARK) {
            BOOL down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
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

static HWND control(const WCHAR *type, const WCHAR *title, DWORD style, int id)
{
    HWND child = CreateWindowExW(0, type, title, WS_CHILD | WS_VISIBLE | style,
                                0, 0, 0, 0, window, (HMENU)(INT_PTR)id,
                                GetModuleHandleW(NULL), NULL);
    SendMessageW(child, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    return child;
}

static void load_theme(void)
{
    if (theme) CloseThemeData(theme);
    theme = OpenThemeData(window, L"Window");
    COLORREF background = GetSysColor(COLOR_WINDOW), foreground = GetSysColor(COLOR_WINDOWTEXT);
    if (theme) {
        background = GetThemeSysColor(theme, COLOR_WINDOW);
        foreground = GetThemeSysColor(theme, COLOR_WINDOWTEXT);
    }
    HWND lists[] = {pins, apps};
    for (size_t i = 0; i < ARRAYSIZE(lists); ++i) {
        ListView_SetBkColor(lists[i], background);
        ListView_SetTextBkColor(lists[i], background);
        ListView_SetTextColor(lists[i], foreground);
    }
    InvalidateRect(window, NULL, TRUE);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_CREATE:
        window = hwnd;
        searchLabel = control(L"STATIC", L"&Search Start menu", 0, 0);
        search = control(L"EDIT", L"", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, SEARCH);
        SendMessageW(search, EM_SETLIMITTEXT, MAX_PATH - 1, 0);
        pinnedLabel = control(L"STATIC", L"Pinned shortcuts", 0, 0);
        appsLabel = control(L"STATIC", L"All programs", 0, 0);
        pins = control(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_ICON | LVS_SINGLESEL | LVS_AUTOARRANGE, PINNED);
        apps = control(WC_LISTVIEWW, L"", WS_TABSTOP | (grid ? LVS_ICON : LVS_LIST) |
                       LVS_SINGLESEL | LVS_AUTOARRANGE, APPS);
        view = control(L"BUTTON", grid ? L"List view" : L"Grid view", WS_TABSTOP, VIEW);
        options = control(L"BUTTON", L"Layout file", WS_TABSTOP, OPTIONS);
        quit = control(L"BUTTON", L"Exit StartXP", WS_TABSTOP, QUIT);
        ListView_SetImageList(pins, largeIcons, LVSIL_NORMAL);
        ListView_SetImageList(apps, largeIcons, LVSIL_NORMAL);
        ListView_SetImageList(apps, smallIcons, LVSIL_SMALL);
        ListView_SetIconSpacing(pins, tileWidth, 67);
        ListView_SetIconSpacing(apps, tileWidth, 67);
        load_theme();
        return 0;
    case WM_SIZE:
        layout();
        return 0;
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
        load_theme();
        break;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE && !contextMenuOpen && !IsChild(hwnd, (HWND)lParam))
            ShowWindow(hwnd, SW_HIDE);
        return 0;
    case TOGGLE:
    case WM_HOTKEY:
        toggle_menu();
        return 0;
    case WM_COMMAND:
        if (LOWORD(wParam) == SEARCH && HIWORD(wParam) == EN_CHANGE)
            refresh();
        else if (LOWORD(wParam) == VIEW) {
            grid = !grid;
            WritePrivateProfileStringW(L"Layout", L"Grid", grid ? L"1" : L"0", settings);
            DWORD style = (DWORD)GetWindowLongW(apps, GWL_STYLE);
            SetWindowLongW(apps, GWL_STYLE, (style & ~LVS_TYPEMASK) | (grid ? LVS_ICON : LVS_LIST));
            SetWindowTextW(view, grid ? L"List view" : L"Grid view");
            refresh();
        } else if (LOWORD(wParam) == OPTIONS) {
            WCHAR argument[MAX_PATH + 2];
            wsprintfW(argument, L"\"%s\"", settings);
            if ((INT_PTR)ShellExecuteW(hwnd, L"open", L"notepad.exe", argument, NULL, SW_SHOWNORMAL) <= 32)
                MessageBoxW(hwnd, settings, L"Could not open layout file", MB_ICONERROR);
        } else if (LOWORD(wParam) == QUIT) {
            DestroyWindow(hwnd);
        }
        return 0;
    case WM_NOTIFY: {
        const NMHDR *notification = (const NMHDR *)lParam;
        HWND list = notification->hwndFrom;
        if (list != pins && list != apps) break;
        if (notification->code == NM_DBLCLK && ((const NMITEMACTIVATE *)lParam)->iItem >= 0) launch(list);
        if (notification->code == NM_RCLICK) {
            const NMITEMACTIVATE *click = (const NMITEMACTIVATE *)lParam;
            Item *item = get_item(list, click->iItem);
            if (!item) break;
            POINT point;
            GetCursorPos(&point);
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, 1, item->pinned ? L"Unpin" : L"Pin to StartXP");
            contextMenuOpen = TRUE;
            int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                        point.x, point.y, 0, hwnd, NULL);
            contextMenuOpen = FALSE;
            DestroyMenu(menu);
            if (choice == 1) {
                item->pinned = !item->pinned;
                save_pin(item);
                refresh();
            }
        }
        return 0;
    }
    case WM_DESTROY:
        if (mouse) UnhookWindowsHookEx(mouse);
        if (keyboard) UnhookWindowsHookEx(keyboard);
        UnregisterHotKey(hwnd, 1);
        if (theme) CloseThemeData(theme);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command, int show)
{
    (void)previous;
    (void)show;
    HANDLE singleton = CreateMutexW(NULL, FALSE, L"Local\\StartXP.Launcher");
    if (!singleton) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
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
        WritePrivateProfileStringW(L"Layout", L"Width", L"580", settings);
        WritePrivateProfileStringW(L"Layout", L"Height", L"530", settings);
        WritePrivateProfileStringW(L"Layout", L"TileWidth", L"88", settings);
        WritePrivateProfileStringW(L"Layout", L"PinnedHeight", L"132", settings);
    }
    menuWidth = setting(L"Width", 580, 360, 1000);
    menuHeight = setting(L"Height", 530, 380, 1000);
    tileWidth = setting(L"TileWidth", 88, 52, 200);
    grid = setting(L"Grid", 1, 0, 1) != 0;

    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) return 1;

    INITCOMMONCONTROLSEX init = {sizeof(init), ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&init);
    int iconSize = setting(L"IconSize", 32, 16, 48);
    largeIcons = ImageList_Create(iconSize, iconSize, ILC_COLOR32 | ILC_MASK, 16, 16);
    smallIcons = ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, 16, 16);
    if (!largeIcons || !smallIcons) return 1;

    WNDCLASSW cls = {0};
    cls.lpfnWndProc = window_proc;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(NULL, IDC_ARROW);
    cls.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    cls.lpszClassName = L"StartXP.Launcher";
    if (!RegisterClassW(&cls)) return 1;
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, cls.lpszClassName, L"StartXP",
                               WS_POPUP | WS_BORDER | WS_CLIPCHILDREN,
                               0, 0, menuWidth, menuHeight, NULL, NULL, instance, NULL);
    if (!hwnd) return 1;
    if (!RegisterHotKey(hwnd, 1, MOD_CONTROL | MOD_SHIFT, VK_SPACE))
        MessageBoxW(hwnd, L"Ctrl+Shift+Space is already in use.", L"StartXP", MB_ICONWARNING);
    if (lstrcmpiW(command, L"--standalone")) {
        keyboard = SetWindowsHookExW(WH_KEYBOARD_LL, keyboard_hook, instance, 0);
        mouse = SetWindowsHookExW(WH_MOUSE_LL, mouse_hook, instance, 0);
        if (!keyboard || !mouse)
            MessageBoxW(hwnd, L"Some Start inputs could not be hooked. Use Ctrl+Shift+Space.",
                        L"StartXP", MB_ICONWARNING);
    }
    toggle_menu();

    MSG message;
    BOOL result;
    while ((result = GetMessageW(&message, NULL, 0, 0)) > 0) {
        if (IsWindowVisible(hwnd) && message.message == WM_KEYDOWN &&
            (message.hwnd == hwnd || IsChild(hwnd, message.hwnd))) {
            if (message.wParam == VK_ESCAPE) {
                ShowWindow(hwnd, SW_HIDE);
                continue;
            }
            if (message.wParam == VK_RETURN &&
                (message.hwnd == search || message.hwnd == apps || message.hwnd == pins)) {
                launch(message.hwnd == pins ? pins : apps);
                continue;
            }
            if (message.hwnd == search && message.wParam == VK_DOWN) {
                SetFocus(apps);
                continue;
            }
        }
        if (!IsDialogMessageW(hwnd, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    ImageList_Destroy(largeIcons);
    ImageList_Destroy(smallIcons);
    free(items);
    CloseHandle(singleton);
    CoUninitialize();
    return result < 0 ? 1 : 0;
}
