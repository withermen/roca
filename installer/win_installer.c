#define _WIN32_WINNT 0x0601
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Dark theme palette */
#define CLR_BG          RGB(0x12, 0x14, 0x18)
#define CLR_CARD        RGB(0x1E, 0x22, 0x2A)
#define CLR_CARD_BORDER RGB(0x2D, 0x33, 0x3B)
#define CLR_TEXT        RGB(0xE6, 0xED, 0xF3)
#define CLR_TEXT_MUTED  RGB(0x8B, 0x94, 0x9E)
#define CLR_ACCENT      RGB(0x3B, 0x82, 0xF6)
#define CLR_ACCENT_HOV  RGB(0x25, 0x63, 0xEB)
#define CLR_ACCENT_DIS  RGB(0x2A, 0x35, 0x48)
#define CLR_SUCCESS     RGB(0x22, 0xC5, 0x5E)
#define CLR_ERROR       RGB(0xEF, 0x44, 0x44)
#define CLR_TRACK       RGB(0x12, 0x14, 0x18)

#define DWMWA_DARK_MODE_OLD 19
#define DWMWA_DARK_MODE_NEW 20

#define IDC_BTN_INSTALL 1001
#define WIN_WIDTH       520
#define WIN_HEIGHT      360

typedef HRESULT (WINAPI *PFN_DwmSetWindowAttribute)(
    HWND hwnd, DWORD dwAttribute, LPCVOID pvAttribute, DWORD cbAttribute);

typedef enum {
    STATE_READY = 0,
    STATE_INSTALLING,
    STATE_DONE,
    STATE_FAILED
} InstallState;

typedef struct {
    HWND hwnd;
    HWND hBtnInstall;
    HBRUSH hBrBg;
    HBRUSH hBrCard;
    HFONT hFontTitle;
    HFONT hFontSub;
    HFONT hFontBody;
    HFONT hFontMono;
    HFONT hFontBtn;
    char installDir[MAX_PATH];
    char statusText[512];
    int progress; /* 0..100 */
    InstallState state;
    BOOL btnHover;
} AppState;

static AppState g_app;

static int ascii_tolower(int c) {
    if (c >= 'A' && c <= 'Z') {
        return c + ('a' - 'A');
    }
    return c;
}

static int ascii_stricmp(const char *a, const char *b) {
    while (*a && *b) {
        int ca = ascii_tolower((unsigned char)*a);
        int cb = ascii_tolower((unsigned char)*b);
        if (ca != cb) {
            return ca - cb;
        }
        a++;
        b++;
    }
    return ascii_tolower((unsigned char)*a) - ascii_tolower((unsigned char)*b);
}

static void enable_dark_titlebar(HWND hwnd) {
    HMODULE hDwm = LoadLibraryA("dwmapi.dll");
    if (!hDwm) {
        return;
    }

    FARPROC proc = GetProcAddress(hDwm, "DwmSetWindowAttribute");
    if (proc) {
        PFN_DwmSetWindowAttribute fn = NULL;
        memcpy(&fn, &proc, sizeof(fn));
        BOOL dark = TRUE;
        if (FAILED(fn(hwnd, DWMWA_DARK_MODE_NEW, &dark, sizeof(dark)))) {
            fn(hwnd, DWMWA_DARK_MODE_OLD, &dark, sizeof(dark));
        }
    }
    FreeLibrary(hDwm);
}

#ifndef ROCA_EMBED_PAYLOAD
static BOOL file_exists(const char *path) {
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES) && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}
#endif

static BOOL dir_exists(const char *path) {
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES) && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL ensure_dir_recursive(const char *path) {
    char tmp[MAX_PATH];
    size_t len = strlen(path);
    if (len == 0 || len >= MAX_PATH) {
        return FALSE;
    }
    memcpy(tmp, path, len + 1);

    for (size_t i = 0; i < len; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\\';
        }
    }
    if (len > 3 && tmp[len - 1] == '\\') {
        tmp[len - 1] = '\0';
    }

    for (size_t i = 1; tmp[i] != '\0'; i++) {
        if (tmp[i] == '\\') {
            if (i == 2 && tmp[1] == ':') {
                continue;
            }
            tmp[i] = '\0';
            if (!dir_exists(tmp)) {
                if (!CreateDirectoryA(tmp, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
                    return FALSE;
                }
            }
            tmp[i] = '\\';
        }
    }

    if (!dir_exists(tmp)) {
        if (!CreateDirectoryA(tmp, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
            return FALSE;
        }
    }
    return TRUE;
}

#ifndef ROCA_EMBED_PAYLOAD
static BOOL copy_dir_recursive(const char *srcDir, const char *dstDir) {
    if (!ensure_dir_recursive(dstDir)) {
        return FALSE;
    }

    char searchPath[MAX_PATH];
    int n = snprintf(searchPath, sizeof(searchPath), "%s\\*", srcDir);
    if (n < 0 || (size_t)n >= sizeof(searchPath)) {
        return FALSE;
    }

    WIN32_FIND_DATAA ffd;
    HANDLE hFind = FindFirstFileA(searchPath, &ffd);
    if (hFind == INVALID_HANDLE_VALUE) {
        return TRUE;
    }

    BOOL ok = TRUE;
    do {
        if (strcmp(ffd.cFileName, ".") == 0 || strcmp(ffd.cFileName, "..") == 0) {
            continue;
        }

        char srcItem[MAX_PATH];
        char dstItem[MAX_PATH];
        int ns = snprintf(srcItem, sizeof(srcItem), "%s\\%s", srcDir, ffd.cFileName);
        int nd = snprintf(dstItem, sizeof(dstItem), "%s\\%s", dstDir, ffd.cFileName);
        if (ns < 0 || (size_t)ns >= sizeof(srcItem) ||
            nd < 0 || (size_t)nd >= sizeof(dstItem)) {
            ok = FALSE;
            break;
        }

        if (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!copy_dir_recursive(srcItem, dstItem)) {
                ok = FALSE;
                break;
            }
        } else {
            if (!CopyFileA(srcItem, dstItem, FALSE)) {
                ok = FALSE;
                break;
            }
        }
    } while (FindNextFileA(hFind, &ffd));

    FindClose(hFind);
    return ok;
}

static void get_exe_dir(char *out, size_t outSize) {
    DWORD len = GetModuleFileNameA(NULL, out, (DWORD)outSize);
    if (len == 0 || len >= outSize) {
        out[0] = '.';
        out[1] = '\0';
        return;
    }
    for (size_t i = len; i > 0; i--) {
        if (out[i - 1] == '\\' || out[i - 1] == '/') {
            out[i - 1] = '\0';
            return;
        }
    }
    out[0] = '.';
    out[1] = '\0';
}

static BOOL find_roca_exe(char *outPath, size_t outSize) {
    char exeDir[MAX_PATH];
    get_exe_dir(exeDir, sizeof(exeDir));

    const char *fmtCandidates[4] = {
        "%s\\roca.exe",
        "%s\\build\\roca.exe",
        "%s\\..\\roca.exe",
        "%s\\..\\build\\roca.exe"
    };

    for (int i = 0; i < 4; i++) {
        int n = snprintf(outPath, outSize, fmtCandidates[i], exeDir);
        if (n > 0 && (size_t)n < outSize && file_exists(outPath)) {
            return TRUE;
        }
    }

    const char *cwdCandidates[2] = {
        "roca.exe",
        "build\\roca.exe"
    };
    for (int i = 0; i < 2; i++) {
        if (file_exists(cwdCandidates[i])) {
            snprintf(outPath, outSize, "%s", cwdCandidates[i]);
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL find_std_dir(char *outPath, size_t outSize) {
    char exeDir[MAX_PATH];
    get_exe_dir(exeDir, sizeof(exeDir));

    const char *fmtCandidates[2] = {
        "%s\\std",
        "%s\\..\\std"
    };

    for (int i = 0; i < 2; i++) {
        int n = snprintf(outPath, outSize, fmtCandidates[i], exeDir);
        if (n > 0 && (size_t)n < outSize && dir_exists(outPath)) {
            return TRUE;
        }
    }

    if (dir_exists("std")) {
        snprintf(outPath, outSize, "%s", "std");
        return TRUE;
    }
    return FALSE;
}
#endif

static BOOL join_path(char *dst, size_t dstSize, const char *base, const char *sub) {
    size_t bLen = strlen(base);
    size_t sLen = strlen(sub);
    if (bLen + 1 + sLen + 1 > dstSize) {
        return FALSE;
    }
    memcpy(dst, base, bLen);
    dst[bLen] = '\\';
    memcpy(dst + bLen + 1, sub, sLen + 1);
    return TRUE;
}

static void resolve_default_install_dir(char *out, size_t outSize) {
    char localAppData[MAX_PATH];
    DWORD len = GetEnvironmentVariableA("LOCALAPPDATA", localAppData, sizeof(localAppData));
    if (len == 0 || len >= sizeof(localAppData)) {
        if (FAILED(SHGetFolderPathA(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, localAppData))) {
            snprintf(out, outSize, "C:\\Roca");
            return;
        }
    }
    if (!join_path(out, outSize, localAppData, "Roca")) {
        snprintf(out, outSize, "C:\\Roca");
    }
}

static BOOL path_contains_entry(const char *pathList, const char *target) {
    size_t targetLen = strlen(target);
    while (targetLen > 0 && (target[targetLen - 1] == '\\' || target[targetLen - 1] == '/')) {
        targetLen--;
    }

    const char *p = pathList;
    while (*p != '\0') {
        while (*p == ';' || *p == ' ' || *p == '\t') {
            p++;
        }
        if (*p == '\0') {
            break;
        }

        const char *start = p;
        while (*p != '\0' && *p != ';') {
            p++;
        }
        const char *end = p;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t' ||
                               end[-1] == '\\' || end[-1] == '/')) {
            end--;
        }

        size_t segLen = (size_t)(end - start);
        if (segLen == targetLen) {
            char segBuf[MAX_PATH];
            char tgtBuf[MAX_PATH];
            if (segLen < MAX_PATH) {
                memcpy(segBuf, start, segLen);
                segBuf[segLen] = '\0';
                memcpy(tgtBuf, target, targetLen);
                tgtBuf[targetLen] = '\0';
                if (ascii_stricmp(segBuf, tgtBuf) == 0) {
                    return TRUE;
                }
            }
        }
    }
    return FALSE;
}

static BOOL add_to_user_path(const char *binDir, BOOL *alreadyPresent) {
    *alreadyPresent = FALSE;

    HKEY hKey = NULL;
    LONG rc = RegCreateKeyExA(
        HKEY_CURRENT_USER,
        "Environment",
        0,
        NULL,
        REG_OPTION_NON_VOLATILE,
        KEY_READ | KEY_WRITE,
        NULL,
        &hKey,
        NULL
    );
    if (rc != ERROR_SUCCESS) {
        return FALSE;
    }

    DWORD regType = REG_EXPAND_SZ;
    DWORD dataSize = 0;
    rc = RegQueryValueExA(hKey, "Path", NULL, &regType, NULL, &dataSize);

    char *oldPath = NULL;
    if (rc == ERROR_SUCCESS && dataSize > 0) {
        oldPath = (char *)malloc((size_t)dataSize + 2);
        if (!oldPath) {
            RegCloseKey(hKey);
            return FALSE;
        }
        DWORD readSize = dataSize;
        rc = RegQueryValueExA(hKey, "Path", NULL, &regType, (LPBYTE)oldPath, &readSize);
        if (rc != ERROR_SUCCESS) {
            free(oldPath);
            RegCloseKey(hKey);
            return FALSE;
        }
        oldPath[readSize] = '\0';
    } else if (rc == ERROR_FILE_NOT_FOUND || dataSize == 0) {
        oldPath = (char *)malloc(1);
        if (!oldPath) {
            RegCloseKey(hKey);
            return FALSE;
        }
        oldPath[0] = '\0';
        regType = REG_EXPAND_SZ;
    } else {
        RegCloseKey(hKey);
        return FALSE;
    }

    if (path_contains_entry(oldPath, binDir)) {
        *alreadyPresent = TRUE;
        free(oldPath);
        RegCloseKey(hKey);
        return TRUE;
    }

    size_t oldLen = strlen(oldPath);
    size_t binLen = strlen(binDir);
    size_t newCap = oldLen + binLen + 4;
    char *newPath = (char *)malloc(newCap);
    if (!newPath) {
        free(oldPath);
        RegCloseKey(hKey);
        return FALSE;
    }

    if (oldLen == 0) {
        snprintf(newPath, newCap, "%s", binDir);
    } else if (oldPath[oldLen - 1] == ';') {
        snprintf(newPath, newCap, "%s%s", oldPath, binDir);
    } else {
        snprintf(newPath, newCap, "%s;%s", oldPath, binDir);
    }

    DWORD writeSize = (DWORD)(strlen(newPath) + 1);
    rc = RegSetValueExA(hKey, "Path", 0, regType, (const BYTE *)newPath, writeSize);

    free(newPath);
    free(oldPath);
    RegCloseKey(hKey);

    if (rc != ERROR_SUCCESS) {
        return FALSE;
    }

    DWORD_PTR dwResult = 0;
    SendMessageTimeoutA(
        HWND_BROADCAST,
        WM_SETTINGCHANGE,
        0,
        (LPARAM)"Environment",
        SMTO_ABORTIFHUNG,
        5000,
        &dwResult
    );
    return TRUE;
}

static void update_ui_status(const char *text, int progress) {
    snprintf(g_app.statusText, sizeof(g_app.statusText), "%s", text);
    g_app.progress = progress;
    if (g_app.hwnd) {
        InvalidateRect(g_app.hwnd, NULL, FALSE);
        UpdateWindow(g_app.hwnd);
    }
}

#ifdef ROCA_EMBED_PAYLOAD
#include "win_payload.h"

static BOOL write_blob_to_file(const char *path, const unsigned char *data, size_t len) {
    char parent[MAX_PATH];
    size_t plen = strlen(path);
    if (plen < sizeof(parent)) {
        memcpy(parent, path, plen + 1);
        for (size_t i = plen; i > 0; i--) {
            if (parent[i - 1] == '\\' || parent[i - 1] == '/') {
                parent[i - 1] = '\0';
                ensure_dir_recursive(parent);
                break;
            }
        }
    }
    HANDLE hFile = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        return FALSE;
    }
    size_t writtenTotal = 0;
    while (writtenTotal < len) {
        DWORD chunk = (len - writtenTotal > 65536) ? 65536 : (DWORD)(len - writtenTotal);
        DWORD written = 0;
        if (!WriteFile(hFile, data + writtenTotal, chunk, &written, NULL) || written == 0) {
            CloseHandle(hFile);
            return FALSE;
        }
        writtenTotal += written;
    }
    CloseHandle(hFile);
    return TRUE;
}
#endif

static BOOL perform_installation(void) {
    char binDir[MAX_PATH];
    char stdDstDir[MAX_PATH];
    char stdCoreDir[MAX_PATH];
    char dstExe[MAX_PATH];
#ifndef ROCA_EMBED_PAYLOAD
    char srcExe[MAX_PATH];
    char srcStd[MAX_PATH];
#endif

    g_app.state = STATE_INSTALLING;
    if (g_app.hBtnInstall) {
        EnableWindow(g_app.hBtnInstall, FALSE);
    }

    if (!join_path(binDir, sizeof(binDir), g_app.installDir, "bin") ||
        !join_path(stdDstDir, sizeof(stdDstDir), g_app.installDir, "std") ||
        !join_path(stdCoreDir, sizeof(stdCoreDir), g_app.installDir, "std\\core") ||
        !join_path(dstExe, sizeof(dstExe), binDir, "roca.exe")) {
        g_app.state = STATE_FAILED;
        update_ui_status("Error: Installation path is too long.", 0);
        if (g_app.hBtnInstall) {
            EnableWindow(g_app.hBtnInstall, TRUE);
        }
        return FALSE;
    }

#ifndef ROCA_EMBED_PAYLOAD
    update_ui_status("Locating compiler files...", 15);
    if (!find_roca_exe(srcExe, sizeof(srcExe))) {
        g_app.state = STATE_FAILED;
        update_ui_status("Error: roca.exe not found (must be next to setup or under build\\).", 0);
        if (g_app.hBtnInstall) {
            EnableWindow(g_app.hBtnInstall, TRUE);
        }
        return FALSE;
    }
#else
    update_ui_status("Preparing embedded Roca v0.2.2 payload...", 15);
#endif

    update_ui_status("Creating installation directories...", 35);
    if (!ensure_dir_recursive(binDir) || !ensure_dir_recursive(stdCoreDir)) {
        g_app.state = STATE_FAILED;
        update_ui_status("Error: Failed to create installation directories.", 0);
        if (g_app.hBtnInstall) {
            EnableWindow(g_app.hBtnInstall, TRUE);
        }
        return FALSE;
    }

    update_ui_status("Installing roca.exe (v0.2.2)...", 55);
#ifdef ROCA_EMBED_PAYLOAD
    if (!write_blob_to_file(dstExe, ROCA_EXE_BYTES, ROCA_EXE_LEN)) {
#else
    if (!CopyFileA(srcExe, dstExe, FALSE)) {
#endif
        g_app.state = STATE_FAILED;
        update_ui_status("Error: Failed to write roca.exe.", 0);
        if (g_app.hBtnInstall) {
            EnableWindow(g_app.hBtnInstall, TRUE);
        }
        return FALSE;
    }

    update_ui_status("Installing standard library (std\\)...", 75);
#ifdef ROCA_EMBED_PAYLOAD
    for (size_t i = 0; i < ROCA_STD_FILE_COUNT; i++) {
        char dstFile[MAX_PATH];
        if (!join_path(dstFile, sizeof(dstFile), g_app.installDir, ROCA_STD_FILES[i].rel_path) ||
            !write_blob_to_file(dstFile, ROCA_STD_FILES[i].data, ROCA_STD_FILES[i].len)) {
            g_app.state = STATE_FAILED;
            update_ui_status("Error: Failed to write std\\ files.", 0);
            if (g_app.hBtnInstall) {
                EnableWindow(g_app.hBtnInstall, TRUE);
            }
            return FALSE;
        }
    }
#else
    if (find_std_dir(srcStd, sizeof(srcStd))) {
        if (!copy_dir_recursive(srcStd, stdDstDir)) {
            g_app.state = STATE_FAILED;
            update_ui_status("Error: Failed to copy std\\ files.", 0);
            if (g_app.hBtnInstall) {
                EnableWindow(g_app.hBtnInstall, TRUE);
            }
            return FALSE;
        }
    }
#endif

    update_ui_status("Updating user PATH environment variable...", 90);
    BOOL alreadyInPath = FALSE;
    if (!add_to_user_path(binDir, &alreadyInPath)) {
        g_app.state = STATE_FAILED;
        update_ui_status("Error: Failed to update HKCU\\Environment Path.", 0);
        if (g_app.hBtnInstall) {
            EnableWindow(g_app.hBtnInstall, TRUE);
        }
        return FALSE;
    }

    g_app.state = STATE_DONE;
    if (alreadyInPath) {
        update_ui_status("Installation complete! PATH was already configured.", 100);
    } else {
        update_ui_status("Installation complete! Open a new terminal and run 'roca'.", 100);
    }

    if (g_app.hBtnInstall) {
        SetWindowTextA(g_app.hBtnInstall, "Close");
        EnableWindow(g_app.hBtnInstall, TRUE);
        InvalidateRect(g_app.hBtnInstall, NULL, TRUE);
    }
    return TRUE;
}

static void draw_rounded_rect(HDC hdc, RECT rc, int radius, COLORREF fill, COLORREF border) {
    HBRUSH hBrush = CreateSolidBrush(fill);
    HPEN hPen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldBrush = SelectObject(hdc, hBrush);
    HGDIOBJ oldPen = SelectObject(hdc, hPen);

    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);

    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(hPen);
    DeleteObject(hBrush);
}

static void draw_install_button(const DRAWITEMSTRUCT *dis) {
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;

    COLORREF bg = CLR_ACCENT;
    if (dis->itemState & ODS_DISABLED) {
        bg = CLR_ACCENT_DIS;
    } else if (dis->itemState & ODS_SELECTED) {
        bg = CLR_ACCENT_HOV;
    } else if (g_app.btnHover) {
        bg = CLR_ACCENT_HOV;
    }

    HBRUSH hParent = CreateSolidBrush(CLR_CARD);
    FillRect(hdc, &rc, hParent);
    DeleteObject(hParent);

    draw_rounded_rect(hdc, rc, 8, bg, bg);

    char label[64];
    GetWindowTextA(dis->hwndItem, label, sizeof(label));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, (dis->itemState & ODS_DISABLED) ? CLR_TEXT_MUTED : RGB(255, 255, 255));
    HGDIOBJ oldFont = SelectObject(hdc, g_app.hFontBtn);
    DrawTextA(hdc, label, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldFont);
}

static void paint_window(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);

    RECT client;
    GetClientRect(hwnd, &client);

    /* Double-buffered paint */
    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, client.right, client.bottom);
    HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

    FillRect(memDC, &client, g_app.hBrBg);
    SetBkMode(memDC, TRANSPARENT);

    /* Main card */
    RECT card = { 24, 22, client.right - 24, client.bottom - 24 };
    draw_rounded_rect(memDC, card, 12, CLR_CARD, CLR_CARD_BORDER);

    /* Accent bar at top of card */
    RECT accentBar = { card.left + 20, card.top + 18, card.left + 24, card.top + 56 };
    HBRUSH hAcc = CreateSolidBrush(CLR_ACCENT);
    FillRect(memDC, &accentBar, hAcc);
    DeleteObject(hAcc);

    /* Title */
    HGDIOBJ oldFont = SelectObject(memDC, g_app.hFontTitle);
    SetTextColor(memDC, CLR_TEXT);
    RECT rcTitle = { card.left + 36, card.top + 16, card.right - 20, card.top + 42 };
    DrawTextA(memDC, "Roca Compiler Setup (v0.2.2)", -1, &rcTitle, DT_LEFT | DT_SINGLELINE);

    /* Subtitle */
    SelectObject(memDC, g_app.hFontSub);
    SetTextColor(memDC, CLR_TEXT_MUTED);
    RECT rcSub = { card.left + 36, card.top + 42, card.right - 20, card.top + 62 };
    DrawTextA(memDC, "x86_64 & ARM64 Systems Programming Compiler (Apache-2.0)", -1, &rcSub, DT_LEFT | DT_SINGLELINE);

    /* Install path label */
    SelectObject(memDC, g_app.hFontBody);
    SetTextColor(memDC, CLR_TEXT_MUTED);
    RECT rcPathLbl = { card.left + 20, card.top + 82, card.right - 20, card.top + 102 };
    DrawTextA(memDC, "Install Directory", -1, &rcPathLbl, DT_LEFT | DT_SINGLELINE);

    /* Install path box */
    RECT pathBox = { card.left + 20, card.top + 106, card.right - 20, card.top + 142 };
    draw_rounded_rect(memDC, pathBox, 6, CLR_BG, CLR_CARD_BORDER);

    SelectObject(memDC, g_app.hFontMono);
    SetTextColor(memDC, CLR_TEXT);
    RECT rcPathVal = { pathBox.left + 12, pathBox.top, pathBox.right - 12, pathBox.bottom };
    DrawTextA(memDC, g_app.installDir, -1, &rcPathVal,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS);

    /* Info line */
    SelectObject(memDC, g_app.hFontSub);
    SetTextColor(memDC, CLR_TEXT_MUTED);
    RECT rcInfo = { card.left + 20, card.top + 152, card.right - 20, card.top + 172 };
    DrawTextA(memDC, "Installs bin\\roca.exe + std\\ and adds bin\\ to your user PATH.",
              -1, &rcInfo, DT_LEFT | DT_SINGLELINE);

    /* Progress bar track */
    RECT track = { card.left + 20, card.top + 188, card.right - 20, card.top + 196 };
    draw_rounded_rect(memDC, track, 4, CLR_TRACK, CLR_CARD_BORDER);

    if (g_app.progress > 0) {
        int totalW = track.right - track.left;
        int fillW = (totalW * g_app.progress) / 100;
        if (fillW < 8) {
            fillW = 8;
        }
        RECT fill = { track.left, track.top, track.left + fillW, track.bottom };
        COLORREF fillClr = (g_app.state == STATE_DONE) ? CLR_SUCCESS : CLR_ACCENT;
        draw_rounded_rect(memDC, fill, 4, fillClr, fillClr);
    }

    /* Status text */
    SelectObject(memDC, g_app.hFontBody);
    if (g_app.state == STATE_DONE) {
        SetTextColor(memDC, CLR_SUCCESS);
    } else if (g_app.state == STATE_FAILED) {
        SetTextColor(memDC, CLR_ERROR);
    } else {
        SetTextColor(memDC, CLR_TEXT);
    }
    RECT rcStatus = { card.left + 20, card.top + 208, card.right - 160, card.top + 252 };
    DrawTextA(memDC, g_app.statusText, -1, &rcStatus, DT_LEFT | DT_WORDBREAK);

    SelectObject(memDC, oldFont);

    BitBlt(hdc, 0, 0, client.right, client.bottom, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);

    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_app.hBrBg = CreateSolidBrush(CLR_BG);
        g_app.hBrCard = CreateSolidBrush(CLR_CARD);
        g_app.hFontTitle = CreateFontA(20, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, "Segoe UI");
        g_app.hFontSub = CreateFontA(13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, "Segoe UI");
        g_app.hFontBody = CreateFontA(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, "Segoe UI");
        g_app.hFontMono = CreateFontA(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            FIXED_PITCH | FF_MODERN, "Consolas");
        g_app.hFontBtn = CreateFontA(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, "Segoe UI");

        g_app.hBtnInstall = CreateWindowExA(
            0, "BUTTON", "Install",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            WIN_WIDTH - 24 - 20 - 120,
            WIN_HEIGHT - 24 - 20 - 38,
            120, 38,
            hwnd, (HMENU)(UINT_PTR)IDC_BTN_INSTALL,
            GetModuleHandleA(NULL), NULL
        );

        enable_dark_titlebar(hwnd);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        paint_window(hwnd);
        return 0;

    case WM_DRAWITEM: {
        const DRAWITEMSTRUCT *dis = (const DRAWITEMSTRUCT *)lParam;
        if (dis && dis->CtlID == IDC_BTN_INSTALL) {
            draw_install_button(dis);
            return TRUE;
        }
        break;
    }

    case WM_COMMAND:
        if (LOWORD(wParam) == IDC_BTN_INSTALL && HIWORD(wParam) == BN_CLICKED) {
            if (g_app.state == STATE_DONE) {
                DestroyWindow(hwnd);
            } else if (g_app.state != STATE_INSTALLING) {
                perform_installation();
            }
            return 0;
        }
        break;

    case WM_DESTROY:
        if (g_app.hBrBg) DeleteObject(g_app.hBrBg);
        if (g_app.hBrCard) DeleteObject(g_app.hBrCard);
        if (g_app.hFontTitle) DeleteObject(g_app.hFontTitle);
        if (g_app.hFontSub) DeleteObject(g_app.hFontSub);
        if (g_app.hFontBody) DeleteObject(g_app.hFontBody);
        if (g_app.hFontMono) DeleteObject(g_app.hFontMono);
        if (g_app.hFontBtn) DeleteObject(g_app.hFontBtn);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;

    memset(&g_app, 0, sizeof(g_app));
    resolve_default_install_dir(g_app.installDir, sizeof(g_app.installDir));
    snprintf(g_app.statusText, sizeof(g_app.statusText), "Ready to install.");

    if (lpCmdLine && strstr(lpCmdLine, "--silent") != NULL) {
        return perform_installation() ? 0 : 1;
    }

    const char *clsName = "RocaInstallerWindowClass";
    WNDCLASSEXA wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.hIcon = LoadIconA(NULL, IDI_APPLICATION);
    wc.hIconSm = LoadIconA(NULL, IDI_APPLICATION);
    wc.lpszClassName = clsName;

    if (!RegisterClassExA(&wc)) {
        return 1;
    }

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc = { 0, 0, WIN_WIDTH, WIN_HEIGHT };
    AdjustWindowRect(&rc, style, FALSE);

    int winW = rc.right - rc.left;
    int winH = rc.bottom - rc.top;
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    int posX = (screenW - winW) / 2;
    int posY = (screenH - winH) / 2;

    g_app.hwnd = CreateWindowExA(
        0, clsName, "Roca Compiler Setup",
        style,
        posX, posY, winW, winH,
        NULL, NULL, hInstance, NULL
    );

    if (!g_app.hwnd) {
        return 1;
    }

    ShowWindow(g_app.hwnd, nCmdShow);
    UpdateWindow(g_app.hwnd);

    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }

    return (int)msg.wParam;
}
