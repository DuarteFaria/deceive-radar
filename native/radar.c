/* DIRadar: sends the frames the Lua mod appends to Data/radar.jsonl to the spire-scrims live radar (a Convex
   mutation, over HTTPS). UE4SS loads this DLL, finds no start_mod, logs a warning and unloads it; the DLL pins
   itself first so its thread keeps running. It opens no port, never calls into the game, and reads only
   Data/config.json ({"key": ..., "url": ...}, copied from spire-scrims) and Data/radar.jsonl. Logs go to
   Data/radar.log. */
#include <windows.h>
#include <winhttp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma comment(lib, "winhttp.lib")

#define LINE_MAX 16384
#define MAX_READ (4 * LINE_MAX)
#define WATCHED_EVERY_MS 1000
#define UNWATCHED_EVERY_MS 30000
#define CONFIG_EVERY_MS 30000

static wchar_t data_dir[MAX_PATH];
static char key[128], url[256];
static wchar_t host[256];
static INTERNET_PORT port;
static int secure;

static FILE *open_data(const wchar_t *name, const wchar_t *mode)
{
    wchar_t path[MAX_PATH];
    swprintf_s(path, MAX_PATH, L"%s\\%s", data_dir, name);
    return _wfopen(path, mode);
}

static void log_line(const char *text)
{
    FILE *f = open_data(L"radar.log", L"a");
    if (!f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "%02d:%02d:%02d %s\n", t.wHour, t.wMinute, t.wSecond, text);
    fclose(f);
}

/* The value after "name": in a flat JSON object, or "" when the name is missing. */
static const char *value_of(const char *text, const char *name)
{
    const char *at = strstr(text, name);
    if (!at) return "";
    at += strlen(name);
    return at + strspn(at, " \t\r\n:");
}

static int copy_string(const char *value, char *out, size_t size)
{
    const char *end = *value == '"' ? strchr(value + 1, '"') : NULL;
    if (!end || (size_t)(end - value - 1) >= size) return 0;
    memcpy(out, value + 1, end - value - 1);
    out[end - value - 1] = 0;
    return 1;
}

/* Data/config.json is the one file Briefcase keeps when it updates the mod. */
static void load_config(void)
{
    char text[4096] = "";
    FILE *f = open_data(L"config.json", L"rb");
    if (f) {
        text[fread(text, 1, sizeof text - 1, f)] = 0;
        fclose(f);
    }
    *key = 0;
    if (!copy_string(value_of(text, "\"key\""), key, sizeof key) || !copy_string(value_of(text, "\"url\""), url, sizeof url)
        || strspn(key, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") != strlen(key)
        || (strncmp(url, "https://", 8) && strncmp(url, "http://127.0.0.1:", 17))) {
        *key = 0;
        return;
    }
    wchar_t wide[256];
    MultiByteToWideChar(CP_UTF8, 0, url, -1, wide, 256);
    URL_COMPONENTS parts = {sizeof parts};
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    if (!WinHttpCrackUrl(wide, 0, 0, &parts)) {
        *key = 0;
        return;
    }
    port = parts.nPort;
    secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
}

/* The newest two complete frame lines, and how many arrived since the last send. */
static char frames[2][LINE_MAX];
static int fresh;
static long long offset;

static void read_frames(void)
{
    FILE *f = open_data(L"radar.jsonl", L"rb");
    if (!f) return;
    _fseeki64(f, 0, SEEK_END);
    long long size = _ftelli64(f);
    if (size < offset) offset = 0; /* the Lua mod restarted or started the file over */
    int skip_partial = 0;
    if (size - offset > MAX_READ) { /* after a stall only the newest frames matter */
        offset = size - MAX_READ;
        skip_partial = 1;
    }
    static char text[MAX_READ + 1];
    _fseeki64(f, offset, SEEK_SET);
    size_t length = fread(text, 1, (size_t)(size - offset), f);
    fclose(f);
    text[length] = 0;

    char *line = text;
    for (char *end; (end = strchr(line, '\n')); line = end + 1) {
        *end = 0;
        size_t n = end - line;
        if (n && line[n - 1] == '\r') line[--n] = 0;
        if (skip_partial) {
            skip_partial = 0;
            continue;
        }
        if (n == 0 || n >= LINE_MAX) continue;
        memcpy(frames[0], frames[1], LINE_MAX);
        memcpy(frames[1], line, n + 1);
        fresh++;
    }
    offset += line - text;
}

/* Map and phase lead every frame, up to ,"s": */
static size_t scene_length(const char *frame)
{
    const char *seq = strstr(frame, ",\"s\":");
    return seq ? (size_t)(seq - frame) : strlen(frame);
}

/* POSTs body to /api/mutation; returns the HTTP status (0 when unreachable) and the reply text. */
static DWORD post(HINTERNET session, const char *body, char *reply, DWORD reply_size)
{
    DWORD status = 0, size = sizeof status, got, total = 0;
    *reply = 0;
    HINTERNET connection = WinHttpConnect(session, host, port, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"POST", L"/api/mutation", NULL, WINHTTP_NO_REFERER,
                                                        WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0) : NULL;
    if (request && WinHttpSendRequest(request, L"Content-Type: application/json\r\n", (DWORD)-1, (LPVOID)body,
                                      (DWORD)strlen(body), (DWORD)strlen(body), 0)
        && WinHttpReceiveResponse(request, NULL)) {
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &size, WINHTTP_NO_HEADER_INDEX);
        while (total < reply_size - 1 && WinHttpReadData(request, reply + total, reply_size - 1 - total, &got) && got) total += got;
        reply[total] = 0;
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    return status;
}

static DWORD WINAPI run(LPVOID unused)
{
    HINTERNET session = WinHttpOpen(L"DIRadar", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);
    static char body[2 * LINE_MAX + 512], reply[4096], sent_scene[LINE_MAX], message[256];
    ULONGLONG config_at = 0, resume_at = 0, sent_at = 0;
    int watching = 0, failures = 0, warned_config = 0;

    log_line("radar: started");
    for (;; Sleep(100)) {
        ULONGLONG now = GetTickCount64();
        /* Read even while idle, so the offset never falls behind a file the Lua mod has started over and regrown. */
        read_frames();
        if (!*key) {
            if (now < config_at) continue;
            config_at = now + CONFIG_EVERY_MS;
            load_config();
            if (*key) log_line("radar: key loaded");
            else if (!warned_config++) log_line("radar: put {\"key\": ..., \"url\": ...} from spire-scrims in Data/config.json");
            continue;
        }
        if (!fresh || now < resume_at) continue;
        size_t scene = scene_length(frames[1]);
        int moved = scene != strlen(sent_scene) || strncmp(frames[1], sent_scene, scene);
        if (now - sent_at < (watching ? WATCHED_EVERY_MS : (moved ? 0 : UNWATCHED_EVERY_MS))) continue;

        if (watching && fresh >= 2)
            sprintf_s(body, sizeof body, "{\"path\":\"radar:push\",\"args\":{\"key\":\"%s\",\"frames\":[%s,%s]},\"format\":\"json\"}", key, frames[0], frames[1]);
        else
            sprintf_s(body, sizeof body, "{\"path\":\"radar:push\",\"args\":{\"key\":\"%s\",\"frames\":[%s]},\"format\":\"json\"}", key, frames[1]);
        DWORD status = post(session, body, reply, sizeof reply);

        const char *retry = value_of(reply, "\"retryAfter\"");
        if (status == 200 && !strncmp(value_of(reply, "\"ok\""), "true", 4)) {
            int now_watching = !strncmp(value_of(reply, "\"watching\""), "true", 4);
            if (now_watching != watching || failures || !sent_at) log_line(now_watching ? "radar: sending live, a caster is watching" : "radar: nobody watching, checking in every 30 s");
            watching = now_watching;
            failures = 0;
            fresh = 0;
            sent_at = now;
            memcpy(sent_scene, frames[1], scene);
            sent_scene[scene] = 0;
        } else if (status == 200 && *retry) {
            int seconds = atoi(retry);
            resume_at = now + seconds * 1000ULL;
            if (seconds >= 60) {
                sprintf_s(message, sizeof message, "radar: key not accepted (unknown, waiting for approval or revoked); trying again in %d s", seconds);
                log_line(message);
                *key = 0; /* re-read the config then, in case the host pasted a new key */
                config_at = resume_at;
                watching = 0;
            }
        } else {
            if (!failures++) {
                sprintf_s(message, sizeof message, "radar: send failed (HTTP %lu): %.160s", status, reply);
                log_line(message);
            }
            resume_at = now + min(60000, 1000ULL << min(failures, 6));
        }
    }
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    HMODULE pinned;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCWSTR)DllMain, &pinned);
    GetModuleFileNameW(instance, data_dir, MAX_PATH); /* <mod>\dlls\main.dll -> <mod>\Data */
    for (int i = 0; i < 2; i++) *wcsrchr(data_dir, L'\\') = 0;
    wcscat_s(data_dir, MAX_PATH, L"\\Data");
    CloseHandle(CreateThread(NULL, 0, run, NULL, 0, NULL));
    return TRUE;
}
