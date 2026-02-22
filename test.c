#include <windows.h>
#include <winhttp.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#pragma comment(lib, "winhttp.lib")

HHOOK g_hook = NULL;
wchar_t g_output[1024] = {0};
int g_output_len = 0;
int g_char_index = 0;
BOOL g_active = FALSE;

void url_encode(const char *src, char *dst, int dst_size) {
    int j = 0;
    for (int i = 0; src[i] && j < dst_size - 4; i++) {
        unsigned char c = src[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            dst[j++] = c;
        } else {
            j += sprintf(dst + j, "%%%02X", c);
        }
    }
    dst[j] = '\0';
}

int parse_translation(const char *json, wchar_t *out, int out_size) {
    const char *key = "\"translation\":\"";
    const char *p = strstr(json, key);
    if (!p) return 0;
    p += strlen(key);

    char buf[2048] = {0};
    int i = 0;
    while (*p && *p != '"' && i < (int)sizeof(buf) - 1) {
        if (*p == '\\' && *(p+1) == 'u') {
            unsigned int code = 0;
            sscanf(p + 2, "%4x", &code);
            if (code < 0x80) {
                buf[i++] = (char)code;
            } else if (code < 0x800) {
                buf[i++] = (char)(0xC0 | (code >> 6));
                buf[i++] = (char)(0x80 | (code & 0x3F));
            } else {
                buf[i++] = (char)(0xE0 | (code >> 12));
                buf[i++] = (char)(0x80 | ((code >> 6) & 0x3F));
                buf[i++] = (char)(0x80 | (code & 0x3F));
            }
            p += 6;
        } else if (*p == '\\' && *(p+1) == 'n') {
            buf[i++] = '\n';
            p += 2;
        } else if (*p == '\\') {
            p++;
            buf[i++] = *p++;
        } else {
            buf[i++] = *p++;
        }
    }
    buf[i] = '\0';

    return MultiByteToWideChar(CP_UTF8, 0, buf, -1, out, out_size);
}

int fetch_translation(const char *text, const char *target_lang, wchar_t *out, int out_size) {
    char encoded[2048];
    url_encode(text, encoded, sizeof(encoded));

    wchar_t path[4096];
    swprintf(path, 4096, L"/api/v1/en/%hs/%hs", target_lang, encoded);

    HINTERNET session = WinHttpOpen(L"translate/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return 0;

    HINTERNET connect = WinHttpConnect(session, L"lingva.ml", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!connect) { WinHttpCloseHandle(session); return 0; }

    HINTERNET request = WinHttpOpenRequest(connect, L"GET", path,
        NULL, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE);
    if (!request) { WinHttpCloseHandle(connect); WinHttpCloseHandle(session); return 0; }

    BOOL sent = WinHttpSendRequest(request,
        WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0);

    if (!sent || !WinHttpReceiveResponse(request, NULL)) {
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return 0;
    }

    char response[8192] = {0};
    DWORD total = 0, read = 0;
    while (total < sizeof(response) - 1) {
        DWORD available = 0;
        WinHttpQueryDataAvailable(request, &available);
        if (!available) break;
        if (available > sizeof(response) - 1 - total)
            available = sizeof(response) - 1 - total;
        WinHttpReadData(request, response + total, available, &read);
        total += read;
    }
    response[total] = '\0';

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);

    return parse_translation(response, out, out_size);
}

void send_unicode_char(wchar_t ch) {
    INPUT inputs[2];
    ZeroMemory(inputs, sizeof(inputs));

    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wScan = ch;
    inputs[0].ki.dwFlags = KEYEVENTF_UNICODE;

    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wScan = ch;
    inputs[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;

    SendInput(2, inputs, sizeof(INPUT));
}

LRESULT CALLBACK keyboard_hook(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode < 0 || !g_active)
        return CallNextHookEx(g_hook, nCode, wParam, lParam);

    KBDLLHOOKSTRUCT *kb = (KBDLLHOOKSTRUCT *)lParam;

    if (kb->flags & LLKHF_INJECTED)
        return CallNextHookEx(g_hook, nCode, wParam, lParam);

    if (wParam == WM_KEYDOWN) {
        if (kb->vkCode == VK_ESCAPE) {
            g_active = FALSE;
            return 1;
        }

        if (g_char_index < g_output_len) {
            send_unicode_char(g_output[g_char_index]);
            g_char_index++;
            if (g_char_index >= g_output_len)
                g_active = FALSE;
            return 1;
        }
    }

    return CallNextHookEx(g_hook, nCode, wParam, lParam);
}

int main() {
    SetConsoleOutputCP(CP_UTF8);

    int lang;
    printf("language (1 = russian, 2 = spanish, 3 = french, 4 = japanese, 5 = arabic): ");
    scanf("%d", &lang);
    getchar();

    const char *lang_code;
    switch (lang) {
        case 1: lang_code = "ru"; break;
        case 2: lang_code = "es"; break;
        case 3: lang_code = "fr"; break;
        case 4: lang_code = "ja"; break;
        case 5: lang_code = "ar"; break;
        default: lang_code = "ru"; break;
    }

    char text[512];
    printf("text: ");
    fgets(text, sizeof(text), stdin);
    int len = strlen(text);
    if (len > 0 && text[len-1] == '\n') text[len-1] = '\0';

    printf("translating...\n");

    if (!fetch_translation(text, lang_code, g_output, 1024)) {
        printf("translation failed\n");
        return 1;
    }

    g_output_len = wcslen(g_output);
    g_char_index = 0;
    g_active = TRUE;

    printf("ready, press enter then start typing anywhere (esc to stop)\n");
    getchar();

    g_hook = SetWindowsHookEx(WH_KEYBOARD_LL, keyboard_hook, NULL, 0);
    if (!g_hook) {
        printf("failed to hook keyboard\n");
        return 1;
    }

    MSG msg;
    while (g_active) {
        if (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(1);
    }

    UnhookWindowsHookEx(g_hook);
    return 0;
}