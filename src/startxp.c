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
#include <vssym32.h>
#include <windowsx.h>
#include <limits.h>
#include <stdlib.h>
#include <wchar.h>

enum { SEARCH = 100, VIEW, OPTIONS, PINS_TOGGLE, FOLDER_BACK, TOGGLE = WM_APP + 1 };
#define REPLAY_MARK ((ULONG_PTR)0x53545850)

typedef struct {
    WCHAR path[MAX_PATH];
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
static HWND window, search, content, view, pinsToggle, account, options;
static HWND folderCard, folderTitle, folderList, folderBack;
static HHOOK keyboard, mouse;
static HIMAGELIST largeIcons, smallIcons;
static WCHAR settings[MAX_PATH];
enum { GRID, LIST, CATEGORY };
static int viewMode;
static BOOL pinsExpanded = TRUE;
static BOOL interceptedClick, winForwarded, contextMenuOpen;
static DWORD pendingWin;
static HWND depressedButton;
static UINT taskbarCreated;
static int menuWidth, menuHeight, tileWidth, iconSize, pinnedHeight;
static HTHEME theme, itemTheme, editTheme;
static HFONT menuFont, headingFont;
static BOOL ownsMenuFont;
static WCHAR roots[2][MAX_PATH];
static HANDLE watches[2] = {INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE};

static int setting(const WCHAR *name, int fallback, int low, int high)
{
    int value = (int)GetPrivateProfileIntW(L"Layout", name, fallback, settings);
    return max(low, min(high, value));
}

static void save_pin(const Item *item)
{
    WritePrivateProfileStringW(L"Pinned", item->path, item->pinned ? L"1" : NULL, settings);
}

static WCHAR group_letter(const WCHAR *name);
static int compare_items(const void *left, const void *right);

static int load_icon(const Item *item, const Item *cached, BOOL small)
{
    HIMAGELIST destination = small ? smallIcons : largeIcons;
    HICON icon = cached ? ImageList_GetIcon(small ? cachedSmall : cachedLarge,
                                          small ? cached->smallIcon : cached->icon,
                                          ILD_TRANSPARENT) : NULL;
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

static void add_item(const WCHAR *path, const WCHAR *filename, BOOL folder, BOOL topLevel, FILETIME lastWrite)
{
    const WCHAR *extension = wcsrchr(filename, L'.');
    if (!folder && (!extension || (_wcsicmp(extension, L".lnk") && _wcsicmp(extension, L".url") &&
                       _wcsicmp(extension, L".pif") && _wcsicmp(extension, L".appref-ms"))))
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
    item->folder = folder;
    item->topLevel = topLevel;
    if (folder)
        lstrcpyW(item->name, filename);
    else
        lstrcpynW(item->name, filename, (int)(extension - filename) + 1);
    item->pinned = GetPrivateProfileIntW(L"Pinned", path, 0, settings) != 0;

    item->lastWrite = lastWrite;
    item->previewCount = 0;
    const Item *cached = cachedCount ? bsearch(item, cachedItems, cachedCount,
                                               sizeof(*cachedItems), compare_items) : NULL;
    if (cached && (cached->folder != folder || CompareFileTime(&lastWrite, &cached->lastWrite)))
        cached = NULL;
    item->icon = load_icon(item, cached, FALSE);
    item->smallIcon = load_icon(item, cached, TRUE);
}

static void scan_folder(const WCHAR *folder, const WCHAR *programs, BOOL topLevel)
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
            scan_folder(path, NULL, TRUE);
        } else {
            add_item(path, entry.cFileName, directory, topLevel, entry.ftLastWriteTime);
            if (directory) scan_folder(path, NULL, FALSE);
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
    RECT rect;
    GetClientRect(hwnd, &rect);
    return rect;
}

static WCHAR openFolder[MAX_PATH];
static BOOL looseFolder;
static BOOL belongs_to_folder(const Item *item, const WCHAR *folder)
{
    const WCHAR *separator = wcsrchr(item->path, L'\\');
    int length = lstrlenW(folder);
    return separator && separator - item->path == length &&
           CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, item->path, length,
                          folder, length) == CSTR_EQUAL;
}

static void show_folder(int index);
static void close_folder(void);

static void hide_menu(void)
{
    ShowWindow(window, SW_HIDE);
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
    SetScrollInfo(content, SB_VERT, &info, TRUE);
    hovered = -1;
    BOOL showView = FALSE;
    for (size_t i = 0; i < entryCount; ++i) {
        if (entries[i].item != APPS_HEADER) continue;
        RECT rect = entries[i].rect;
        if (rect.top >= scrollY && rect.bottom <= scrollY + viewport_height()) {
            MoveWindow(view, rect.right - 91, rect.top - scrollY + 3, 91, 24, TRUE);
            showView = TRUE;
        }
        break;
    }
    ShowWindow(view, showView ? SW_SHOWNA : SW_HIDE);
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
    ShowWindow(pinsToggle, showPins ? SW_SHOWNA : SW_HIDE);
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

static void layout(void)
{
    RECT rect = client(window);
    int width = rect.right, height = rect.bottom;
    MoveWindow(search, 22, 16, max(1, width - 44), 18, TRUE);
    MoveWindow(content, 0, 48, max(1, width), max(1, height - 90), TRUE);
    MoveWindow(account, 18, height - 29, max(1, width - 125), 18, TRUE);
    MoveWindow(options, width - 104, height - 34, 86, 24, TRUE);
    refresh(FALSE);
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

static void paint_entry(HDC dc, int index, RECT rect)
{
    const Entry *entry = &entries[index];
    SetTextColor(dc, panel_text(SPP_PROGLIST, COLOR_WINDOWTEXT));
    if (entry->letter) {
        WCHAR label[] = {entry->letter, 0};
        draw_panel(dc, rect, SPP_PLACESLIST, COLOR_BTNFACE);
        SetTextColor(dc, panel_text(SPP_PLACESLIST, COLOR_BTNTEXT));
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
        int state = focused ? LISS_SELECTED : LISS_HOT;
        if (draw_theme(itemTheme, dc, LVP_LISTITEM, state, &rect)) {
            COLORREF color;
            if (SUCCEEDED(GetThemeColor(itemTheme, LVP_LISTITEM, state, TMT_TEXTCOLOR, &color)))
                SetTextColor(dc, color);
        } else {
            FillRect(dc, &rect, GetSysColorBrush(COLOR_HIGHLIGHT));
            SetTextColor(dc, GetSysColor(COLOR_HIGHLIGHTTEXT));
        }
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
        DrawTextW(dc, name, -1, &rect,
                  DT_CENTER | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);
    } else {
        ImageList_Draw(smallIcons, item->smallIcon, dc, rect.left + 7, rect.top + 6, ILD_TRANSPARENT);
        rect.left += 31;
        rect.right -= 6;
        DrawTextW(dc, name, -1, &rect, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
}

static void paint_content(HWND hwnd)
{
    PAINTSTRUCT paint;
    HDC dc = BeginPaint(hwnd, &paint);
    RECT rect = client(hwnd);
    HDC buffer = CreateCompatibleDC(dc);
    HBITMAP image = buffer ? CreateCompatibleBitmap(dc, rect.right, rect.bottom) : NULL;
    HBITMAP previous = image ? SelectObject(buffer, image) : NULL;
    HDC target = previous ? buffer : dc;
    draw_panel(target, rect, SPP_PROGLIST, COLOR_WINDOW);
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

static void item_menu(int index, POINT point)
{
    if (index < 0 || (size_t)entries[index].item >= count) return;
    Item *item = &items[entries[index].item];
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, 1, item->pinned ? L"Unpin from StartXP" : L"Pin to StartXP");
    if (popup(menu, point) == 1) {
        item->pinned = !item->pinned;
        save_pin(item);
        refresh(FALSE);
    }
}

static LRESULT CALLBACK content_proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_COMMAND:
    case WM_NOTIFY:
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
        int index = hit_entry(lParam);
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
            SetCapture(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        int pressed = pressedEntry;
        pressedEntry = -1;
        if (GetCapture() == hwnd) ReleaseCapture();
        if (pressed >= 0 && pressed == hit_entry(lParam)) launch(entries[pressed].item);
        return 0;
    }
    case WM_CAPTURECHANGED:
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

static void sync_start_button(BOOL open)
{
    HWND button = open && (mouse || keyboard) ?
                  start_button(FindWindowW(L"Shell_TrayWnd", NULL)) : NULL;
    if (depressedButton && depressedButton != button && IsWindow(depressedButton))
        SendNotifyMessageW(depressedButton, BM_SETSTATE, FALSE, 0);
    depressedButton = button;
    if (button)
        SendNotifyMessageW(button, BM_SETSTATE, TRUE, 0);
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
            if (belongs_to_folder(&items[j], item->path))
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
        scan_folder(roots[i], programs, TRUE);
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
            found = items[i].folder && !lstrcmpiW(items[i].path, openFolder);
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

static void toggle_menu(void)
{
    if (contextMenuOpen) return;
    if (IsWindowVisible(window)) {
        hide_menu();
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
    SetWindowPos(window, HWND_TOPMOST, x, y, width, height, 0);
    if (GetWindowTextLengthW(search)) SetWindowTextW(search, L"");
    set_scroll(0);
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
            PostMessageW(window, TOGGLE, 0, 0);
            return 1;
        }
        if (message == WM_LBUTTONUP && interceptedClick) {
            interceptedClick = FALSE;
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
    SendMessageW(child, WM_SETFONT, (WPARAM)menuFont, TRUE);
    return child;
}

static LRESULT CALLBACK folder_proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_COMMAND || message == WM_NOTIFY)
        return SendMessageW(window, message, wParam, lParam);
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static void close_folder(void)
{
    if (folderCard) ShowWindow(folderCard, SW_HIDE);
    openFolder[0] = 0;
    looseFolder = FALSE;
}

static void show_folder(int index)
{
    if (index >= 0) {
        looseFolder = (size_t)index == count;
        if (!looseFolder) lstrcpyW(openFolder, items[index].path);
    }
    const WCHAR *name = looseFolder ? L"Other shortcuts" : wcsrchr(openFolder, L'\\');
    SetWindowTextW(folderTitle, !name ? L"Folder" : looseFolder ? name : name + 1);
    ListView_DeleteAllItems(folderList);
    for (size_t i = 0; i < count; ++i) {
        Item *item = &items[i];
        if (looseFolder ? !item->topLevel || item->folder : !belongs_to_folder(item, openFolder))
            continue;
        LVITEMW row = {0};
        row.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
        row.iItem = ListView_GetItemCount(folderList);
        row.pszText = item->name;
        row.iImage = item->icon;
        row.lParam = (LPARAM)i;
        ListView_InsertItem(folderList, &row);
    }
    if (!ListView_GetItemCount(folderList)) {
        LVITEMW empty = {0};
        empty.mask = LVIF_TEXT | LVIF_PARAM;
        empty.pszText = L"No shortcuts";
        empty.lParam = -1;
        ListView_InsertItem(folderList, &empty);
    } else {
        ListView_SetItemState(folderList, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
    RECT rect = client(content);
    int width = min(360, rect.right - 20);
    int height = min(242, rect.bottom - 20);
    SetWindowPos(folderCard, HWND_TOP, (rect.right - width) / 2, (rect.bottom - height) / 2,
                 width, height, SWP_SHOWWINDOW);
    MoveWindow(folderTitle, 10, 8, max(1, width - 88), 22, TRUE);
    MoveWindow(folderBack, width - 74, 5, 65, 24, TRUE);
    MoveWindow(folderList, 8, 34, width - 18, height - 44, TRUE);
    ListView_Arrange(folderList, LVA_DEFAULT);
    SetFocus(folderList);
}

static void activate_folder_item(int index)
{
    LVITEMW row = {0};
    row.mask = LVIF_PARAM;
    row.iItem = index;
    if (index >= 0 && ListView_GetItem(folderList, &row) && row.lParam >= 0)
        launch((int)row.lParam);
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

static void close_theme(void)
{
    if (theme) CloseThemeData(theme);
    if (itemTheme) CloseThemeData(itemTheme);
    if (editTheme) CloseThemeData(editTheme);
    if (ownsMenuFont) DeleteObject(menuFont);
    if (headingFont) DeleteObject(headingFont);
}

static void load_theme(void)
{
    close_theme();
    theme = OpenThemeData(window, L"StartPanel");
    itemTheme = OpenThemeData(content, L"ListView");
    editTheme = OpenThemeData(search, L"Edit");

    NONCLIENTMETRICSW metrics = {0};
    metrics.cbSize = sizeof(metrics);
    LOGFONTW font = {0};
    menuFont = NULL;
    ownsMenuFont = FALSE;
    headingFont = NULL;
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0)) {
        font = metrics.lfMenuFont;
        menuFont = CreateFontIndirectW(&font);
        ownsMenuFont = menuFont != NULL;
        font.lfWeight = FW_BOLD;
        headingFont = CreateFontIndirectW(&font);
    }
    if (!menuFont) menuFont = GetStockObject(DEFAULT_GUI_FONT);
    HWND controls[] = {search, view, pinsToggle, account, options, folderTitle, folderBack, folderList};
    ListView_SetBkColor(folderList, GetSysColor(COLOR_WINDOW));
    ListView_SetTextBkColor(folderList, GetSysColor(COLOR_WINDOW));
    ListView_SetTextColor(folderList, GetSysColor(COLOR_WINDOWTEXT));
    for (size_t i = 0; i < ARRAYSIZE(controls); ++i)
        if (controls[i]) SendMessageW(controls[i], WM_SETFONT, (WPARAM)menuFont, TRUE);
    RedrawWindow(window, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

static void show_options(void)
{
    RECT rect;
    GetWindowRect(options, &rect);
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, 1, L"Layout settings");
    AppendMenuW(menu, MF_STRING, 2, L"Exit StartXP");
    switch (popup(menu, (POINT){rect.left, rect.top})) {
    case 1: {
        WCHAR argument[MAX_PATH + 2];
        wsprintfW(argument, L"\"%s\"", settings);
        hide_menu();
        if ((INT_PTR)ShellExecuteW(window, L"open", L"notepad.exe", argument, NULL, SW_SHOWNORMAL) <= 32)
            MessageBoxW(NULL, settings, L"Could not open layout file", MB_ICONERROR);
        break;
    }
    case 2:
        DestroyWindow(window);
        break;
    }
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
            rect.left += 9;
            DrawTextW(dc, L"Search Start menu", -1, &rect, DT_SINGLELINE | DT_VCENTER);
            SelectObject(dc, oldFont);
            ReleaseDC(hwnd, dc);
        }
    }
    return result;
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == taskbarCreated && taskbarCreated != 0) {
        sync_start_button(IsWindowVisible(hwnd));
        return 0;
    }
    switch (message) {
    case WM_CREATE: {
        window = hwnd;
        menuFont = GetStockObject(DEFAULT_GUI_FONT);
        search = control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, SEARCH);
        SendMessageW(search, EM_SETLIMITTEXT, MAX_PATH - 1, 0);
        SendMessageW(search, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(7, 7));
        if (!SendMessageW(search, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search Start menu"))
            SetWindowSubclass(search, search_cue, 1, 0);
        content = CreateWindowExW(WS_EX_CONTROLPARENT, L"StartXP.Content", NULL,
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_CLIPCHILDREN,
                                 0, 0, 0, 0, hwnd, NULL, GetModuleHandleW(NULL), NULL);
        view = control(L"BUTTON", view_label(), WS_TABSTOP, VIEW);
        SetParent(view, content);
        pinsToggle = control(L"BUTTON", L"Show less", WS_TABSTOP, PINS_TOGGLE);
        SetParent(pinsToggle, content);
        folderCard = CreateWindowExW(WS_EX_CONTROLPARENT, L"StartXP.Folder", NULL,
                                    WS_CHILD | WS_BORDER | WS_CLIPCHILDREN, 0, 0, 0, 0,
                                    content, NULL, GetModuleHandleW(NULL), NULL);
        folderTitle = control(L"STATIC", L"", SS_NOPREFIX | SS_ENDELLIPSIS, 0);
        folderBack = control(L"BUTTON", L"Close", WS_TABSTOP, FOLDER_BACK);
        folderList = control(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_ICON | LVS_SINGLESEL |
                             LVS_AUTOARRANGE | LVS_SHAREIMAGELISTS, 0);
        SetParent(folderTitle, folderCard);
        SetParent(folderBack, folderCard);
        SetParent(folderList, folderCard);
        ListView_SetImageList(folderList, largeIcons, LVSIL_NORMAL);
        ListView_SetIconSpacing(folderList, tileWidth, iconSize + 39);
        WCHAR username[257];
        DWORD length = ARRAYSIZE(username);
        if (!GetUserNameW(username, &length)) lstrcpyW(username, L"StartXP");
        account = control(L"STATIC", username, SS_NOPREFIX | SS_ENDELLIPSIS, 0);
        options = control(L"BUTTON", L"Settings", WS_TABSTOP, OPTIONS);
        load_theme();
        return content && search && view && pinsToggle && account && options &&
               folderCard && folderTitle && folderBack && folderList ? 0 : -1;
    }
    case WM_SIZE:
        layout();
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(hwnd, &paint);
        RECT rect = client(hwnd);
        RECT header = {0, 0, rect.right, 48};
        RECT footer = {0, rect.bottom - 42, rect.right, rect.bottom};
        draw_panel(dc, header, SPP_USERPANE, COLOR_BTNFACE);
        RECT field = {18, 12, rect.right - 18, 36};
        int state = GetFocus() == search ? ETS_FOCUSED : ETS_NORMAL;
        FillRect(dc, &field, GetSysColorBrush(COLOR_WINDOW));
        if (!draw_theme(editTheme, dc, EP_EDITTEXT, state, &field))
            DrawEdge(dc, &field, EDGE_SUNKEN, BF_RECT);
        draw_panel(dc, footer, SPP_LOGOFF, COLOR_BTNFACE);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        if ((HWND)lParam == account) {
            SetBkMode((HDC)wParam, TRANSPARENT);
            SetTextColor((HDC)wParam, panel_text(SPP_LOGOFF, COLOR_BTNTEXT));
            return (LRESULT)GetStockObject(NULL_BRUSH);
        }
        break;
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
    case WM_SETTINGCHANGE:
        load_theme();
        layout();
        break;
    case WM_SHOWWINDOW:
        sync_start_button(wParam != 0);
        break;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE && !contextMenuOpen && !IsChild(hwnd, (HWND)lParam))
            hide_menu();
        return 0;
    case WM_MOUSEWHEEL:
        scroll_wheel(wParam);
        return 0;
    case TOGGLE:
    case WM_HOTKEY:
        toggle_menu();
        return 0;
    case WM_COMMAND:
        if (LOWORD(wParam) == SEARCH && HIWORD(wParam) == EN_CHANGE) {
            close_folder();
            refresh(TRUE);
        } else if (LOWORD(wParam) == SEARCH) {
            if (HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS)
                InvalidateRect(hwnd, NULL, FALSE);
        } else if (LOWORD(wParam) == VIEW)
            change_view();
        else if (LOWORD(wParam) == PINS_TOGGLE) {
            pinsExpanded = !pinsExpanded;
            SetWindowTextW(pinsToggle, pinsExpanded ? L"Show less" : L"Show more");
            refresh(FALSE);
        } else if (LOWORD(wParam) == FOLDER_BACK) {
            close_folder();
            SetFocus(content);
        } else if (LOWORD(wParam) == OPTIONS)
            show_options();
        return 0;
    case WM_NOTIFY: {
        const NMHDR *notification = (const NMHDR *)lParam;
        if (notification->hwndFrom == folderList && notification->code == NM_CLICK)
            activate_folder_item(((const NMITEMACTIVATE *)lParam)->iItem);
        return 0;
    }
    case WM_DESTROY:
        sync_start_button(FALSE);
        if (mouse) UnhookWindowsHookEx(mouse);
        if (keyboard) UnhookWindowsHookEx(keyboard);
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
    }
    menuWidth = setting(L"Width", 580, 360, 1000);
    menuHeight = setting(L"Height", 530, 380, 1000);
    tileWidth = setting(L"TileWidth", 88, 52, 200);
    pinnedHeight = setting(L"PinnedHeight", 0, 0, 190);
    viewMode = setting(L"View", setting(L"Grid", 1, 0, 1) ? GRID : LIST, GRID, CATEGORY);

    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) return 1;

    INITCOMMONCONTROLSEX init = {sizeof(init), ICC_LISTVIEW_CLASSES};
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
    const int folders[] = {CSIDL_STARTMENU, CSIDL_COMMON_STARTMENU};
    for (size_t i = 0; i < ARRAYSIZE(folders); ++i) {
        if (SUCCEEDED(SHGetFolderPathW(NULL, folders[i], NULL, SHGFP_TYPE_CURRENT, roots[i])))
            watches[i] = FindFirstChangeNotificationW(roots[i], TRUE, FILE_NOTIFY_CHANGE_FILE_NAME |
                                                       FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
        else
            roots[i][0] = 0;
    }
    toggle_menu();
    UpdateWindow(hwnd);
    UpdateWindow(content);
    update_catalog();

    MSG message;
    int exitCode = 0;
    for (;;) {
        if (!PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
            if (catalog_changed()) {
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
