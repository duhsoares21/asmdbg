/*
 * base/http.c — http_download, http_post_json and http_get through WinHTTP.
 *
 * WinHTTP reports its failures with codes of its own (12002 = timeout, 12007 = name not
 * resolved...), whose text lives in winhttp.dll rather than in the system message table, so
 * the messages are looked up there.
 */
#include "base/http.h"

#include <windows.h>
#include <winhttp.h>

#include "base/file.h"
#include "base/sha256.h"
#include "base/win32.h"

constexpr int HTTP_TIMEOUT_MS = 60000;
constexpr size_t HTTP_READ_SIZE = 1 << 16;
constexpr size_t HTTP_ANSWER_LIMIT = 256 * 1024;

/* The message of the last WinHTTP failure. The URL is left out: callers already name it. */
static void set_winhttp_error(Error *error, Arena *arena) {
    DWORD code = GetLastError();

    wchar_t *text = nullptr;
    DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE
                  | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    DWORD length = FormatMessageW(flags, GetModuleHandleW(L"winhttp.dll"), code, 0,
                                  (wchar_t *)&text, 0, nullptr);
    if (length == 0) {
        error_set(error, "WinHTTP error %lu", (unsigned long)code);
        return;
    }
    Str message = str_trim(win32_str_from_wide(arena, text));
    LocalFree(text);
    error_set(error, "%.*s (WinHTTP error %lu)", STR_PRINT(message), (unsigned long)code);
}

/* The parts of a URL WinHTTP asks for separately. */
typedef struct {
    wchar_t *host;
    wchar_t *path;              /* path and query */
    INTERNET_PORT port;
    bool is_secure;
} UrlParts;

static bool split_url(Arena *arena, Str url, UrlParts *parts, Error *error) {
    URL_COMPONENTS components = { .dwStructSize = sizeof components };
    components.dwHostNameLength = (DWORD)-1;
    components.dwUrlPathLength = (DWORD)-1;
    components.dwExtraInfoLength = (DWORD)-1;
    wchar_t *wide = win32_wide_from_str(arena, url);
    if (!WinHttpCrackUrl(wide, 0, 0, &components)) {
        set_winhttp_error(error, arena);
        return false;
    }
    if (components.nScheme != INTERNET_SCHEME_HTTP && components.nScheme != INTERNET_SCHEME_HTTPS) {
        error_set(error, "only http and https URLs are supported");
        return false;
    }

    size_t host_length = components.dwHostNameLength;
    parts->host = arena_alloc(arena, (host_length + 1) * sizeof(wchar_t));
    wmemcpy(parts->host, components.lpszHostName, host_length);

    size_t path_length = components.dwUrlPathLength + components.dwExtraInfoLength;
    parts->path = arena_alloc(arena, (path_length + 1) * sizeof(wchar_t));
    wmemcpy(parts->path, components.lpszUrlPath, path_length);

    parts->port = components.nPort;
    parts->is_secure = components.nScheme == INTERNET_SCHEME_HTTPS;
    return true;
}

/* Sends the request, with `body` when it has one, and waits for the final answer's headers. */
static bool send_request(Arena *arena, HINTERNET request, const wchar_t *headers, Str body,
                         DWORD *status, Error *error) {
    DWORD length = (DWORD)body.length;
    DWORD size = sizeof *status;
    if (!WinHttpSendRequest(request, headers, headers != nullptr ? (DWORD)-1 : 0,
                            length > 0 ? (void *)body.data : WINHTTP_NO_REQUEST_DATA, length, length,
                            0)
        || !WinHttpReceiveResponse(request, nullptr)
        || !WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, status, &size,
                                WINHTTP_NO_HEADER_INDEX)) {
        set_winhttp_error(error, arena);
        return false;
    }
    return true;
}

/* Sends the GET of a download; the status must be 200. */
static bool start_request(Arena *arena, HINTERNET request, Error *error) {
    DWORD status = 0;
    if (!send_request(arena, request, WINHTTP_NO_ADDITIONAL_HEADERS, (Str){ 0 }, &status, error)) {
        return false;
    }
    if (status != 200) {
        error_set(error, "HTTP Error %lu", (unsigned long)status);
        return false;
    }
    return true;
}

/* The size the server announced; 0 when it sent no Content-Length. */
static uint64_t announced_size(HINTERNET request) {
    DWORD length = 0;
    DWORD size = sizeof length;
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &length, &size,
                             WINHTTP_NO_HEADER_INDEX)) {
        return 0;
    }
    return length;
}

typedef struct {
    HttpProgress *report;
    void *context;
} Progress;

/* Reads the body into `file`, hashing it on the way. */
static bool receive_body(Arena *arena, HINTERNET request, FileHandle file, Sha256 *sha,
                         Progress progress, Error *error) {
    char *buffer = arena_alloc(arena, HTTP_READ_SIZE);
    uint64_t total = announced_size(request);
    uint64_t done = 0;
    for (;;) {
        DWORD received = 0;
        if (!WinHttpReadData(request, buffer, (DWORD)HTTP_READ_SIZE, &received)) {
            set_winhttp_error(error, arena);
            return false;
        }
        if (received == 0) {
            return true;
        }
        if (!file_write(file, buffer, received)) {
            error_set(error, "cannot write the downloaded bytes");
            return false;
        }
        sha256_update(sha, buffer, received);
        done += received;
        if (progress.report != nullptr) {
            progress.report(progress.context, done, total);
        }
    }
}

static bool transfer(Arena *arena, Str url, HINTERNET session, Str path, Str *sha256,
                     Progress progress, Error *error) {
    UrlParts parts;
    if (!split_url(arena, url, &parts, error)) {
        return false;
    }

    HINTERNET connection = WinHttpConnect(session, parts.host, parts.port, 0);
    if (connection == nullptr) {
        set_winhttp_error(error, arena);
        return false;
    }
    HINTERNET request = WinHttpOpenRequest(connection, L"GET", parts.path, nullptr,
                                           WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           parts.is_secure ? WINHTTP_FLAG_SECURE : 0);
    bool ok = request != nullptr;
    if (!ok) {
        set_winhttp_error(error, arena);
    }
    ok = ok && start_request(arena, request, error);

    FileHandle file = { nullptr };
    FileProblem problem;
    if (ok && !file_open(path, FILE_OPEN_CREATE, &file, &problem)) {
        error_set(error, "cannot create %.*s", STR_PRINT(path));
        ok = false;
    }
    Sha256 sha;
    if (ok && sha256_begin(&sha, error)) {
        ok = receive_body(arena, request, file, &sha, progress, error);
        *sha256 = sha256_finish(&sha, arena);
    } else {
        ok = false;
    }
    if (file.handle != nullptr) {
        file_close(file);
        if (!ok) {
            (void)file_delete(path, &problem);
        }
    }

    if (request != nullptr) {
        WinHttpCloseHandle(request);
    }
    WinHttpCloseHandle(connection);
    return ok;
}

bool http_download(Arena *arena, Str url, Str user_agent, Str path, Str *sha256,
                   HttpProgress *progress, void *context, Error *error) {
    HINTERNET session = WinHttpOpen(win32_wide_from_str(arena, user_agent),
                                    WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (session == nullptr) {
        set_winhttp_error(error, arena);
        return false;
    }
    WinHttpSetTimeouts(session, HTTP_TIMEOUT_MS, HTTP_TIMEOUT_MS, HTTP_TIMEOUT_MS, HTTP_TIMEOUT_MS);

    bool ok = transfer(arena, url, session, path, sha256, (Progress){ progress, context }, error);
    WinHttpCloseHandle(session);
    return ok;
}

/* ------------------------------------------------------------------ a question with a short answer */

static bool receive_answer(Arena *arena, HINTERNET request, Str *answer, Error *error) {
    char *text = arena_alloc(arena, HTTP_ANSWER_LIMIT);
    size_t length = 0;
    for (;;) {
        DWORD received = 0;
        if (!WinHttpReadData(request, text + length, (DWORD)(HTTP_ANSWER_LIMIT - length), &received)) {
            set_winhttp_error(error, arena);
            return false;
        }
        if (received == 0) {
            *answer = (Str){ text, length };
            return true;
        }
        length += received;
        if (length == HTTP_ANSWER_LIMIT) {
            error_set(error, "the answer is too long");
            return false;
        }
    }
}

/* By POST with a `body`, by GET with none. */
static bool ask(Arena *arena, Str url, HINTERNET session, Str body, int *status, Str *answer,
                Error *error) {
    UrlParts parts;
    if (!split_url(arena, url, &parts, error)) {
        return false;
    }
    HINTERNET connection = WinHttpConnect(session, parts.host, parts.port, 0);
    if (connection == nullptr) {
        set_winhttp_error(error, arena);
        return false;
    }
    bool is_post = body.length > 0;
    HINTERNET request = WinHttpOpenRequest(connection, is_post ? L"POST" : L"GET", parts.path, nullptr,
                                           WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           parts.is_secure ? WINHTTP_FLAG_SECURE : 0);
    bool ok = request != nullptr;
    if (!ok) {
        set_winhttp_error(error, arena);
    }
    DWORD code = 0;
    const wchar_t *headers = is_post ? L"Content-Type: application/json\r\n" : nullptr;
    ok = ok && send_request(arena, request, headers, body, &code, error)
         && receive_answer(arena, request, answer, error);
    *status = (int)code;
    if (request != nullptr) {
        WinHttpCloseHandle(request);
    }
    WinHttpCloseHandle(connection);
    return ok;
}

static bool open_and_ask(Arena *arena, Str url, Str user_agent, Str body, int timeout_ms,
                         int *status, Str *answer, Error *error) {
    HINTERNET session = WinHttpOpen(win32_wide_from_str(arena, user_agent),
                                    WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (session == nullptr) {
        set_winhttp_error(error, arena);
        return false;
    }
    WinHttpSetTimeouts(session, timeout_ms, timeout_ms, timeout_ms, timeout_ms);
    bool ok = ask(arena, url, session, body, status, answer, error);
    WinHttpCloseHandle(session);
    return ok;
}

bool http_post_json(Arena *arena, Str url, Str user_agent, Str body, int timeout_ms, int *status,
                    Str *answer, Error *error) {
    return open_and_ask(arena, url, user_agent, body, timeout_ms, status, answer, error);
}

bool http_get(Arena *arena, Str url, Str user_agent, int timeout_ms, int *status, Str *answer,
              Error *error) {
    return open_and_ask(arena, url, user_agent, (Str){ 0 }, timeout_ms, status, answer, error);
}
