/* SPDX-License-Identifier: GPL-2.0-only
 *
 * Native Win64 launcher for the CalculiX 2.24 Auto solver.
 * Copyright (C) 2026 CalculiX Auto launcher contributors
 *
 * This launcher is free software under version 2 of the GNU General
 * Public License. It is distributed WITHOUT ANY WARRANTY, including
 * the implied warranties of MERCHANTABILITY or FITNESS FOR A
 * PARTICULAR PURPOSE. See the accompanying GNU GPL version 2.
 *
 * Build (MSYS2 UCRT64, Windows 10 or later):
 * gcc -std=c11 -O2 -Wall -Wextra -Werror -municode -static -s \
 *     -Wl,--no-insert-timestamp -o ccx-auto-launch.exe ccx-auto-launch.c
 *
 * Put the solver and its runtime DLLs next to this executable.
 * All environment changes are local to this process and its child.
 */
#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#define CAP 32768
#define SMALL_LIMIT (4LL * 1024 * 1024)
static const wchar_t solver[] = L"ccx_2.24_auto.exe";
static wchar_t image[CAP], command[CAP], threads[CAP];

static int failure(const char *operation)
{
    DWORD error = GetLastError();
    fprintf(stderr, "ccx-auto-launch: %s failed (Win32 %lu)\n", operation, error);
    return 125;
}

/* Keep the raw Windows argument tail, including quotes, empty arguments,
 * repeated whitespace and backslashes. Only argv[0] changes. */
static BOOL make_command(void)
{
    DWORD n = GetModuleFileNameW(NULL, image, CAP);
    if (!n || n >= CAP) return FALSE;
    wchar_t *leaf = wcsrchr(image, L'\\');
    if (!leaf || (size_t)(leaf + 1 - image) + ARRAYSIZE(solver) > CAP) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }
    wcscpy(leaf + 1, solver);

    const wchar_t *tail = GetCommandLineW();
    BOOL quoted = FALSE;
    while (*tail) {
        if (*tail == L'"') quoted = !quoted;
        if (!quoted && (*tail == L' ' || *tail == L'\t')) break;
        ++tail;
    }
    /* The absolute application path still selects the binary if the
     * Windows command line limit requires a shorter argv[0]. */
    const wchar_t *program = image;
    if (wcslen(program) + 2 + wcslen(tail) >= 32767) program = solver;
    if (wcslen(program) + 2 + wcslen(tail) >= 32767) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }
    wcscpy(command, L"\"");
    wcscat(command, program);
    wcscat(command, L"\"");
    wcscat(command, tail);
    return TRUE;
}

/* The reader in CCX removes spaces and tabs before recognizing keywords.
 * A possible INCLUDE anywhere, even in a comment, favors normal startup.
 * Keep the match state across reads and reject binary or incomplete data. */
static BOOL small_deck(HANDLE file)
{
    LARGE_INTEGER size;
    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileSizeEx(file, &size)
        || size.QuadPart <= 0 || size.QuadPart > SMALL_LIMIT) return FALSE;

    static const char keyword[] = "*INCLUDE";
    unsigned char data[65536];
    DWORD left = (DWORD)size.QuadPart;
    size_t match = 0;
    while (left) {
        DWORD request = left < sizeof data ? left : (DWORD)sizeof data;
        DWORD got;
        if (!ReadFile(file, data, request, &got, NULL) || got != request) return FALSE;
        left -= got;
        for (DWORD i = 0; i < got; ++i) {
            unsigned char c = data[i];
            if (!c) return FALSE;
            if (c == ' ' || c == '\t') continue;
            if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
            match = c == keyword[match] ? match + 1 : (size_t)(c == '*');
            if (match == sizeof keyword - 1) return FALSE;
        }
    }
    return TRUE;
}

static BOOL automatic_low(int argc, wchar_t **argv)
{
    if (argc < 2) return FALSE;
    const wchar_t *job = argv[1];
    if (wcscmp(job, L"-i") == 0) {
        if (argc < 3) return FALSE;
        job = argv[2];
    } else {
        if (*job == L'-') return FALSE;
        /* A later -i can change which file the solver actually opens. */
        for (int i = 2; i < argc; ++i)
            if (wcsncmp(argv[i], L"-i", 2) == 0) return FALSE;
    }
    /* The solver uses a narrow main() and a 127-byte job name limit.
     * Inspect a job only if that name survives conversion unambiguously. */
    char narrow[128];
    wchar_t name[132];
    if (!*job || !WideCharToMultiByte(CP_ACP, 0, job, -1, narrow, sizeof narrow, NULL, NULL)
        || !MultiByteToWideChar(CP_ACP, 0, narrow, -1, name, ARRAYSIZE(name))
        || wcscmp(name, job) != 0) return FALSE;
    wcscat(name, L".inp");
    HANDLE f = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    BOOL result = small_deck(f);
    CloseHandle(f);
    return result;
}

static BOOL prepare_threads(int argc, wchar_t **argv)
{
    const wchar_t host[] = L"CCX_AUTO_HOST_THREADS";
    const wchar_t omp[] = L"OMP_NUM_THREADS";
    const wchar_t mkl[] = L"MKL_NUM_THREADS";
    if (!SetEnvironmentVariableW(host, NULL) && GetLastError() != ERROR_ENVVAR_NOT_FOUND)
        return FALSE;

    DWORD length = GetEnvironmentVariableW(omp, threads, CAP);
    if (length >= CAP) return FALSE;
    if (!length) {
        wcscpy(threads, L"16");
        if (!SetEnvironmentVariableW(omp, threads)) return FALSE;
    }
    /* Preserve custom OpenMP lists and invalid settings. The solver's
     * restoration code accepts only a scalar in [1, INT_MAX]. */
    int value = 0;
    for (const wchar_t *p = threads; *p; ++p) {
        if (*p < L'0' || *p > L'9') return TRUE;
        int digit = *p - L'0';
        if (value > (INT_MAX - digit) / 10) return TRUE;
        value = value * 10 + digit;
    }
    if (value == 0) return TRUE;
    wchar_t setting[2];
    if (!GetEnvironmentVariableW(mkl, setting, ARRAYSIZE(setting))
        && !SetEnvironmentVariableW(mkl, threads)) return FALSE;
    DWORD n = GetEnvironmentVariableW(L"CCX_AUTO_LOW_STARTUP", setting, ARRAYSIZE(setting));
    if (n == 1 && setting[0] == L'0') return TRUE;
    if (!(n == 1 && setting[0] == L'1') && !automatic_low(argc, argv)) return TRUE;
    return SetEnvironmentVariableW(host, threads) && SetEnvironmentVariableW(omp, L"1");
}

int wmain(int argc, wchar_t **argv)
{
    if (!make_command()) return failure("locating ccx_2.24_auto.exe");
    if (!prepare_threads(argc, argv)) return failure("setting thread environment");

    /* Assign CCX to the job as it is created. If a GUI stops the wrapper
     * even during launch, the solver cannot outlive the wrapper's handle. */
    HANDLE job = CreateJobObjectW(NULL, NULL);
    if (!job) return failure("CreateJobObject");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits))
        return failure("SetInformationJobObject");

    STARTUPINFOEXW si = {0};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);
    si.StartupInfo.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.StartupInfo.hStdError  = GetStdHandle(STD_ERROR_HANDLE);
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &bytes);
    si.lpAttributeList = malloc(bytes);
    if (!si.lpAttributeList) return failure("allocating process attributes");
    if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &bytes)
        || !UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                     &job, sizeof job, NULL, NULL))
        return failure("setting process attributes");

    PROCESS_INFORMATION pi;
    DWORD flags = EXTENDED_STARTUPINFO_PRESENT;
    if (!GetConsoleCP()) flags |= CREATE_NO_WINDOW;
    if (!CreateProcessW(image, command, NULL, NULL, TRUE, flags, NULL, NULL,
                        &si.StartupInfo, &pi))
        return failure("CreateProcessW for ccx_2.24_auto.exe");
    DeleteProcThreadAttributeList(si.lpAttributeList);
    free(si.lpAttributeList);
    CloseHandle(pi.hThread);

    DWORD code;
    if (WaitForSingleObject(pi.hProcess, INFINITE) != WAIT_OBJECT_0
        || !GetExitCodeProcess(pi.hProcess, &code)) return failure("waiting for solver");
    CloseHandle(pi.hProcess);
    CloseHandle(job);
    ExitProcess(code);
}
