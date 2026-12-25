/*
 * probe.c — CM7a: what a process inside an MSIX package sees.
 *
 *   probe identity                 package of this process (or "none")
 *   probe write PATH               creates/overwrites PATH and prints where it really landed
 *   probe exists PATH              1 or 0, as this process sees it
 *   probe registry NAME            writes HKCU\Software\asmdbg-cm7a\NAME
 *   probe spawn [POLICY] COMMAND   runs COMMAND (rest of the line); POLICY is the desktop app
 *                                  policy bits of CreateProcess, 0 = attribute not set
 */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <appmodel.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#define DESKTOP_APP_POLICY 0x20012 /* PROC_THREAD_ATTRIBUTE_DESKTOP_APP_POLICY */

typedef LONG(WINAPI *PackageName)(UINT32 *, PWSTR);

static int identity(void) {
    wchar_t name[256] = L"none";
    UINT32 length = 256;
    PackageName get = (PackageName)(void *)GetProcAddress(GetModuleHandleW(L"kernel32"),
                                                          "GetCurrentPackageFullName");
    if (get == NULL || get(&length, name) != 0) {
        wcscpy(name, L"none");
    }
    printf("package=%ls\n", name);
    return 0;
}

static int write_file(const wchar_t *path) {
    HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        printf("write error=%lu\n", GetLastError());
        return 1;
    }
    DWORD written;
    WriteFile(file, "probe\n", 6, &written, NULL);
    wchar_t real[1024];
    GetFinalPathNameByHandleW(file, real, 1024, 0);
    CloseHandle(file);
    printf("real=%ls\n", real);
    return 0;
}

static int write_registry(const wchar_t *name) {
    LSTATUS status = RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\asmdbg-cm7a", name, REG_SZ,
                                     L"x", 4);
    printf("registry status=%ld\n", status);
    return status != 0;
}

static int spawn(DWORD policy, const wchar_t *command) {
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    LPPROC_THREAD_ATTRIBUTE_LIST list = malloc(size);
    STARTUPINFOEXW startup = { .StartupInfo.cb = sizeof startup };
    if (policy != 0) {
        if (!InitializeProcThreadAttributeList(list, 1, 0, &size)
            || !UpdateProcThreadAttribute(list, 0, DESKTOP_APP_POLICY, &policy, sizeof policy,
                                          NULL, NULL)) {
            printf("policy error=%lu\n", GetLastError());
            return 1;
        }
        startup.lpAttributeList = list;
    }
    wchar_t *line = _wcsdup(command);
    PROCESS_INFORMATION started;
    fflush(stdout);
    if (!CreateProcessW(NULL, line, NULL, NULL, TRUE,
                        policy != 0 ? EXTENDED_STARTUPINFO_PRESENT : 0, NULL, NULL,
                        &startup.StartupInfo, &started)) {
        printf("spawn error=%lu\n", GetLastError());
        return 1;
    }
    WaitForSingleObject(started.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(started.hProcess, &code);
    return (int)code;
}

int wmain(int count, wchar_t **args) {
    if (count >= 2 && wcscmp(args[1], L"identity") == 0) {
        return identity();
    }
    if (count == 3 && wcscmp(args[1], L"write") == 0) {
        return write_file(args[2]);
    }
    if (count == 3 && wcscmp(args[1], L"exists") == 0) {
        printf("%d\n", GetFileAttributesW(args[2]) != INVALID_FILE_ATTRIBUTES);
        return 0;
    }
    if (count == 3 && wcscmp(args[1], L"registry") == 0) {
        return write_registry(args[2]);
    }
    if (count == 4 && wcscmp(args[1], L"spawn") == 0) {
        return spawn(wcstoul(args[2], NULL, 0), args[3]);
    }
    puts("usage: see probe.c");
    return 2;
}
