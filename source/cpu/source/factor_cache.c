#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "io_probe.h"

#pragma comment(lib, "Bcrypt.lib")

enum { MAX_FILES = 128, MIB = 1024 * 1024 };
typedef enum { DISABLED, PASS, SHADOW, ACTIVE } Mode;
typedef enum { NO_HIT, TAIL, MIRROR, LRU, WRITER } Hit;
typedef struct {
    HANDLE handle, direct_handle;
    DWORD direct_sector;
    uint32_t written_count;
    bool buffered_dirty;
    wchar_t path[MAX_PATH];
    uint64_t id, eof, generation;
    DWORD volume;
    bool parked, lnz, known_eof, tail_known, opaque;
    uint8_t tail;
} PrivateFile;
typedef struct {
    uint64_t reads, read_bytes, writes, write_bytes;
    uint64_t tail_hits, tail_bytes, mirror_hits, mirror_bytes, lru_hits, lru_bytes;
    uint64_t protected_opens, parked, recalled, bypass, mismatch, unknown;
    uint64_t direct_requests, direct_reads, direct_requested, direct_returned, direct_payload;
    uint64_t writer_hits, writer_bytes;
    uint64_t direct_flush, direct_eof, direct_declined;
} Counts;

static Mode mode;
static unsigned budget;
static int phase;
static uint64_t factor, mirror_bytes, mirror_known, next_generation;
static bool old_lru;
static unsigned char *mirror;
static PrivateFile files[MAX_FILES];
static PrivateFile *mirror_file;
static wchar_t private_prefix[MAX_PATH];
static SRWLOCK lock = SRWLOCK_INIT;
static IO_COUNTERS first;
static BOOL first_ok;
static Counts counts;
static wchar_t sample_path[MAX_PATH];
static DWORD sample_access, sample_share, sample_disposition, sample_flags;
static unsigned sample_kind, sample_security, sample_inherit, sample_sd, sample_templ;

typedef HANDLE (WINAPI *Open)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef BOOL (WINAPI *Read)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
typedef BOOL (WINAPI *Write)(HANDLE, LPCVOID, DWORD, LPDWORD, LPOVERLAPPED);
typedef BOOL (WINAPI *Seek)(HANDLE, LARGE_INTEGER, PLARGE_INTEGER, DWORD);
typedef BOOL (WINAPI *FileAction)(HANDLE);
typedef BOOL (WINAPI *Delete)(LPCWSTR);
static Open real_open;
static Read real_read;
static Write real_write;
static Seek real_seek;
static FileAction real_truncate, real_close, real_flush;
static Delete real_delete;

#include "verified_io_helpers.inc"
#include "factor_lru.inc"
#include "factor_writer.inc"

static int64_t position(HANDLE file);
static bool stable_file(PrivateFile *file);
static bool move(HANDLE file, uint64_t offset);
#include "factor_direct.inc"

static const wchar_t *normal_path(const wchar_t *path)
{
    return wcsncmp(path, L"\\\\?\\", 4) == 0 ? path + 4 : path;
}

static int eligible_path(const wchar_t *path)
{
    if (!path) return 0;
    path = normal_path(path);
    const size_t prefix_len = wcslen(private_prefix);
    if (_wcsnicmp(path, private_prefix, prefix_len)) return 0;
    const wchar_t *suffix = path + prefix_len;
    const wchar_t *ext = suffix;
    while (*ext >= L'0' && *ext <= L'9') ++ext;
    if (_wcsicmp(ext, L".lnz") == 0) return 2;
    if (ext != suffix) return 0;
    const wchar_t *const scratch[] = {L".jal", L".lup", L".sin", L".sle", L".ind", L".jau", L".uup", L".unz"};
    for (size_t i = 0; i < ARRAYSIZE(scratch); ++i)
        if (_wcsicmp(ext, scratch[i]) == 0) return 1;
    return 0;
}

static PrivateFile *by_handle(HANDLE handle)
{
    for (size_t i = 0; i < ARRAYSIZE(files); ++i)
        if (files[i].handle == handle && !files[i].parked && handle) return &files[i];
    return NULL;
}

static PrivateFile *by_path(const wchar_t *path)
{
    for (size_t i = 0; i < ARRAYSIZE(files); ++i)
        if (files[i].handle && !_wcsicmp(files[i].path, normal_path(path))) return &files[i];
    return NULL;
}

static PrivateFile *available_slot(void)
{
    for (size_t i = 0; i < ARRAYSIZE(files); ++i)
        if (!files[i].handle) return &files[i];
    return NULL;
}

static void drop(PrivateFile *file)
{
    if (file->direct_handle && !real_close(file->direct_handle)) ++counts.unknown;
    forget_after(file, 0);
    if (file->generation) invalidate(file->generation, 0, INT64_MAX);
    if (mirror_file == file) {
        mirror_file = NULL;
        mirror_known = 0;
    }
    *file = (PrivateFile){0};
}

static void abandon(PrivateFile *file)
{
    forget_after(file, 0);
    invalidate(file->generation, 0, INT64_MAX);
    file->known_eof = false;
    file->tail_known = false;
    file->opaque = true;
    if (mirror_file == file) {
        mirror_file = NULL;
        mirror_known = 0;
    }
    ++counts.bypass;
}

static void release_parked(PrivateFile *file)
{
    if (!real_close(file->handle)) ++counts.unknown;
    drop(file);
}

static int64_t position(HANDLE file)
{
    LARGE_INTEGER zero = {0}, current;
    return real_seek(file, zero, &current, FILE_CURRENT) ? current.QuadPart : -1;
}

static bool move(HANDLE file, uint64_t offset)
{
    const LARGE_INTEGER target = {.QuadPart = (int64_t)offset};
    LARGE_INTEGER result;
    return real_seek(file, target, &result, FILE_BEGIN) && result.QuadPart == target.QuadPart;
}

static bool stable_file(PrivateFile *file)
{
    BY_HANDLE_FILE_INFORMATION info;
    return GetFileInformationByHandle(file->handle, &info) &&
           info.nNumberOfLinks == 1 &&
           info.dwVolumeSerialNumber == file->volume &&
           (((uint64_t)info.nFileIndexHigh << 32) | info.nFileIndexLow) == file->id &&
           (((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow) == file->eof;
}

static bool track(PrivateFile *slot, HANDLE handle, LPCWSTR path, int kind, bool fresh)
{
    wchar_t resolved[MAX_PATH];
    BY_HANDLE_FILE_INFORMATION info;
    const DWORD n = GetFinalPathNameByHandleW(handle, resolved, MAX_PATH,
                                              FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!n || n >= MAX_PATH || _wcsicmp(normal_path(resolved), normal_path(path)) ||
        !GetFileInformationByHandle(handle, &info) || info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        wcscpy_s(slot->path, MAX_PATH, normal_path(path))) {
        return false;
    }
    slot->handle = handle;
    slot->generation = ++next_generation;
    slot->buffered_dirty = direct_mode && !fresh;
    slot->lnz = kind == 2;
    slot->volume = info.dwVolumeSerialNumber;
    slot->id = ((uint64_t)info.nFileIndexHigh << 32) | info.nFileIndexLow;
    slot->eof = ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    slot->known_eof = !fresh || slot->eof == 0;
    return slot->known_eof;
}

static HANDLE WINAPI qa_open(LPCWSTR path, DWORD access, DWORD share,
                             LPSECURITY_ATTRIBUTES security, DWORD disposition,
                             DWORD flags, HANDLE templ)
{
    if (mode == PASS) return real_open(path, access, share, security, disposition, flags, templ);
    const DWORD saved = GetLastError();
    wchar_t absolute[MAX_PATH];
    const DWORD absolute_length = path ? GetFullPathNameW(path, MAX_PATH, absolute, NULL) : 0;
    const wchar_t *resolved = absolute_length && absolute_length < MAX_PATH ? absolute : path;
    const int kind = eligible_path(resolved);

    AcquireSRWLockExclusive(&lock);
    if (!sample_path[0] && resolved) {
        if (!wcsncpy_s(sample_path, MAX_PATH, resolved, _TRUNCATE)) {
            sample_access = access;
            sample_share = share;
            sample_disposition = disposition;
            sample_flags = flags;
            sample_kind = kind;
            sample_security = security ? security->nLength : 0;
            sample_inherit = security ? (unsigned)security->bInheritHandle : 0;
            sample_sd = security && security->lpSecurityDescriptor ? 1 : 0;
            sample_templ = templ ? 1 : 0;
        }
    }
    if (!kind) {
        ReleaseSRWLockExclusive(&lock);
        SetLastError(saved);
        return real_open(path, access, share, security, disposition, flags, templ);
    }
    PrivateFile *file = by_path(resolved);
    const bool supported = access == (GENERIC_READ | GENERIC_WRITE) &&
        share == (FILE_SHARE_READ | FILE_SHARE_WRITE) &&
        flags == FILE_ATTRIBUTE_NORMAL && !templ &&
        (!security || (security->nLength == sizeof(*security) &&
                       !security->lpSecurityDescriptor)) &&
        (disposition == CREATE_ALWAYS || disposition == OPEN_EXISTING);
    if (file && file->parked) {
        const bool phase_allowed = phase == 33 || (all_factor_writes && phase == 22);
        if (supported && disposition == OPEN_EXISTING && phase_allowed &&
            stable_file(file) && move(file->handle, 0)) {
            file->parked = false;
            const HANDLE reuse = file->handle;
            ++counts.recalled;
            ReleaseSRWLockExclusive(&lock);
            SetLastError(saved);
            return reuse;
        }
        release_parked(file);
        file = NULL;
    }
    PrivateFile *slot = !file && supported && (phase == 22 || phase == 33) ?
                        available_slot() : NULL;
    bool exclusive = slot != NULL;
    if (file) abandon(file);
    // The diagnostic owns the file object, including the phase-22/33 hand-off.
    // A private exclusive handle cannot be inheritable outside the solver.
    SECURITY_ATTRIBUTES owned_security = {sizeof(owned_security), NULL, FALSE};
    SetLastError(saved);
    const DWORD restricted_share = direct_mode ? FILE_SHARE_READ : 0;
    HANDLE handle = real_open(path, access, exclusive ? restricted_share : share,
                              exclusive ? &owned_security : security, disposition, flags, templ);
    DWORD error = GetLastError();
    if (exclusive && handle == INVALID_HANDLE_VALUE) {
        exclusive = false;
        ++counts.bypass;
        SetLastError(saved);
        handle = real_open(path, access, share, security, disposition, flags, templ);
        error = GetLastError();
    }
    if (exclusive && !track(slot, handle, resolved, kind, disposition == CREATE_ALWAYS)) {
        drop(slot);
        real_close(handle);
        ++counts.bypass;
        SetLastError(saved);
        const DWORD reopen = disposition == CREATE_ALWAYS ? OPEN_EXISTING : disposition;
        handle = real_open(path, access, share, security, reopen, flags, templ);
        if (handle == INVALID_HANDLE_VALUE) error = GetLastError();
    } else if (exclusive) {
        ++counts.protected_opens;
    }
    if (file && handle == INVALID_HANDLE_VALUE) ++counts.unknown;
    ReleaseSRWLockExclusive(&lock);
    SetLastError(error);
    return handle;
}

static BOOL WINAPI qa_seek(HANDLE handle, LARGE_INTEGER distance,
                            PLARGE_INTEGER result, DWORD method)
{
    if (mode == PASS) return real_seek(handle, distance, result, method);
    const DWORD saved = GetLastError();
    AcquireSRWLockExclusive(&lock);
    SetLastError(saved);
    const BOOL ok = real_seek(handle, distance, result, method);
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&lock);
    SetLastError(error);
    return ok;
}

static bool nonalias(const void *data, DWORD length, const DWORD *done)
{
    if (!data || !done || !length) return false;
    const uintptr_t d = (uintptr_t)data, n = (uintptr_t)done;
    if (d > UINTPTR_MAX - length || n > UINTPTR_MAX - sizeof(*done)) return false;
    return d + length <= n || n + sizeof(*done) <= d;
}

static void write_mirror(PrivateFile *file, uint64_t offset, const void *data, DWORD length)
{
    const uint64_t end = offset + length;
    const uint64_t old_size = file->eof;
    if (end > old_size) file->eof = end;
    invalidate(file->generation, offset, length);
    keep_written(file, offset, data, length);
    if (!old_lru && end == file->eof) {
        // A successful write of any length supplies the final byte when it ends at EOF.
        file->tail_known = true;
        file->tail = ((const uint8_t *)data)[length - 1];
    }
    if (!file->lnz || !mirror || offset >= mirror_bytes) return;
    if (!mirror_file) mirror_file = file;
    if (mirror_file != file || offset > mirror_known) return;

    const uint64_t copied_end = end < mirror_bytes ? end : mirror_bytes;
    memcpy(mirror + offset, data, (size_t)(copied_end - offset));
    if (copied_end > mirror_known) mirror_known = copied_end;
}

static BOOL WINAPI qa_write(HANDLE handle, LPCVOID buffer, DWORD bytes, LPDWORD done,
                             LPOVERLAPPED overlap)
{
    if (mode == PASS) return real_write(handle, buffer, bytes, done, overlap);
    const DWORD saved = GetLastError();
    AcquireSRWLockExclusive(&lock);
    PrivateFile *file = by_handle(handle);
    const bool supported = !overlap && nonalias(buffer, bytes, done);
    const int64_t at = file && supported ? position(handle) : -1;
    SetLastError(saved);
    const BOOL ok = real_write(handle, buffer, bytes, done, overlap);
    const DWORD error = GetLastError();
    ++counts.writes;
    if (ok && done && !overlap) counts.write_bytes += *done;
    if (file && bytes) {
        if (direct_mode) file->buffered_dirty = true;
        if (ok && at >= 0 && supported && *done <= bytes &&
            *done <= (uint64_t)(INT64_MAX - at) &&
            position(handle) == at + (int64_t)*done && file->known_eof) {
            if (*done) write_mirror(file, (uint64_t)at, buffer, *done);
        } else {
            abandon(file);
        }
    }
    ReleaseSRWLockExclusive(&lock);
    SetLastError(error);
    return ok;
}

static Hit candidate(PrivateFile *file, int64_t offset, DWORD request,
                      const unsigned char **source, DWORD *length)
{
    if (!file || !file->known_eof || offset < 0 || (uint64_t)offset >= file->eof)
        return NO_HIT;
    const uint64_t at = (uint64_t)offset;
    const uint64_t available = file->eof - at;
    *length = available < request ? (DWORD)available : request;
    if (request == 4096 && available == 1 && file->tail_known) {
        *source = &file->tail;
        return TAIL;
    }
    if (file == mirror_file && at + *length <= mirror_known) {
        *source = mirror + at;
        return MIRROR;
    }
    if (written_range(file, at, *length, NULL, ALL_KNOWN)) return WRITER;
    if (cached_range(file, at, *length, NULL, ALL_KNOWN)) return LRU;
    return NO_HIT;
}

static void count_hit(Hit hit, DWORD length)
{
    if (hit == TAIL) {
        ++counts.tail_hits;
        counts.tail_bytes += length;
    } else if (hit == MIRROR) {
        ++counts.mirror_hits;
        counts.mirror_bytes += length;
    } else if (hit == LRU) {
        ++counts.lru_hits;
        counts.lru_bytes += length;
    } else {
        ++counts.writer_hits;
        counts.writer_bytes += length;
    }
}

static BOOL WINAPI qa_read(HANDLE handle, LPVOID buffer, DWORD bytes, LPDWORD done,
                            LPOVERLAPPED overlap)
{
    if (mode == PASS) return real_read(handle, buffer, bytes, done, overlap);
    const DWORD saved = GetLastError();
    AcquireSRWLockExclusive(&lock);
    PrivateFile *file = by_handle(handle);
    const bool supported = !overlap && nonalias(buffer, bytes, done);
    const int64_t at = file && supported ? position(handle) : -1;
    const unsigned char *source = NULL;
    DWORD length = 0;
    Hit hit = candidate(file, at, bytes, &source, &length);
    if (hit != NO_HIT && (!stable_file(file) || (phase != 22 && phase != 33))) {
        abandon(file);
        hit = NO_HIT;
    }
    if (hit != NO_HIT && mode == ACTIVE && move(handle, (uint64_t)at + length)) {
        if (hit == LRU) {
            // The lock protects the pages confirmed by the ALL_KNOWN lookup.
            (void)cached_range(file, (uint64_t)at, length, buffer, COPY);
        } else if (hit == WRITER) {
            (void)written_range(file, (uint64_t)at, length, buffer, COPY);
        } else {
            memcpy(buffer, source, length);
        }
        *done = length;
        count_hit(hit, length);
        ReleaseSRWLockExclusive(&lock);
        SetLastError(saved);
        return TRUE;
    }

    BOOL ok = FALSE;
    DWORD error = ERROR_READ_FAULT;
    const bool cold = direct_mode && supported &&
                      cold_read(file, at, buffer, bytes, done, saved, &ok, &error);
    if (!cold) {
        if (direct_mode && !supported) ++counts.direct_declined;
        SetLastError(saved);
        ok = real_read(handle, buffer, bytes, done, overlap);
        error = GetLastError();
        ++counts.reads;
        if (ok && done && !overlap) counts.read_bytes += *done;
    }
    const bool measured = file && at >= 0 && ok && *done <= bytes &&
                          *done <= (uint64_t)(INT64_MAX - at) &&
                          position(handle) == at + (int64_t)*done;
    if (hit != NO_HIT && mode == SHADOW) {
        bool matches = false;
        if (measured && *done == length) {
            if (hit == LRU) matches = cached_range(file, (uint64_t)at, length, buffer, COMPARE);
            else if (hit == WRITER) matches = written_range(file, (uint64_t)at, length, buffer, COMPARE);
            else matches = memcmp(buffer, source, length) == 0;
        }
        if (matches) {
            count_hit(hit, length);
        } else {
            ++counts.mismatch;
            abandon(file);
        }
    }
    if (measured && *done) remember_read(file, (uint64_t)at, buffer, *done);
    ReleaseSRWLockExclusive(&lock);
    SetLastError(error);
    return ok;
}

static BOOL WINAPI qa_truncate(HANDLE handle)
{
    if (mode == PASS) return real_truncate(handle);
    const DWORD saved = GetLastError();
    AcquireSRWLockExclusive(&lock);
    PrivateFile *file = by_handle(handle);
    const int64_t at = file ? position(handle) : -1;
    SetLastError(saved);
    const BOOL ok = real_truncate(handle);
    const DWORD error = GetLastError();
    if (file && ok) {
        if (direct_mode) file->buffered_dirty = true;
        LARGE_INTEGER size;
        if (at >= 0 && GetFileSizeEx(handle, &size) && size.QuadPart == at) {
            invalidate(file->generation, (uint64_t)at, INT64_MAX - (uint64_t)at);
            forget_after(file, (uint64_t)at);
            file->eof = (uint64_t)at;
            file->known_eof = !file->opaque;
            file->tail_known = false;
            if (mirror_file == file && file->eof < mirror_known) mirror_known = file->eof;
        } else {
            abandon(file);
        }
    }
    ReleaseSRWLockExclusive(&lock);
    SetLastError(error);
    return ok;
}

static BOOL WINAPI qa_close(HANDLE handle)
{
    if (mode == PASS) return real_close(handle);
    const DWORD saved = GetLastError();
    AcquireSRWLockExclusive(&lock);
    PrivateFile *file = by_handle(handle);
    HANDLE keeper = NULL;
    const HANDLE process = GetCurrentProcess();
    const bool retain = file && ((file == mirror_file && mirror_known) || file->written_count);
    if (retain && phase == 22 && stable_file(file)) {
        if (!DuplicateHandle(process, handle, process, &keeper, 0, FALSE, DUPLICATE_SAME_ACCESS))
            keeper = NULL;
    }
    SetLastError(saved);
    const BOOL ok = real_close(handle);
    const DWORD error = GetLastError();
    if (ok && keeper) {
        file->handle = keeper;
        file->parked = true;
        ++counts.parked;
    } else {
        if (keeper) real_close(keeper);
        if (file && ok) drop(file);
    }
    ReleaseSRWLockExclusive(&lock);
    SetLastError(error);
    return ok;
}

static BOOL WINAPI qa_delete(LPCWSTR path)
{
    if (mode == PASS || !eligible_path(path)) return real_delete(path);
    const DWORD saved = GetLastError();
    AcquireSRWLockExclusive(&lock);
    PrivateFile *file = by_path(path);
    if (file && file->parked) release_parked(file);
    else if (file) abandon(file);
    SetLastError(saved);
    const BOOL ok = real_delete(path);
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&lock);
    SetLastError(error);
    return ok;
}

static BOOL WINAPI qa_flush(HANDLE handle)
{
    if (!direct_mode) return real_flush(handle);
    const DWORD saved = GetLastError();
    AcquireSRWLockExclusive(&lock);
    SetLastError(saved);
    const BOOL ok = real_flush(handle);
    const DWORD error = GetLastError();
    PrivateFile *file = by_handle(handle);
    if (ok && file) file->buffered_dirty = false;
    ReleaseSRWLockExclusive(&lock);
    SetLastError(error);
    return ok;
}

static bool install(HMODULE image)
{
    Hook hooks[] = {
        {"CreateFileW", (FARPROC)qa_open, NULL, NULL},
        {"ReadFile", (FARPROC)qa_read, NULL, NULL},
        {"WriteFile", (FARPROC)qa_write, NULL, NULL},
        {"SetFilePointerEx", (FARPROC)qa_seek, NULL, NULL},
        {"SetEndOfFile", (FARPROC)qa_truncate, NULL, NULL},
        {"FlushFileBuffers", (FARPROC)qa_flush, NULL, NULL},
        {"CloseHandle", (FARPROC)qa_close, NULL, NULL},
        {"DeleteFileW", (FARPROC)qa_delete, NULL, NULL},
    };
    if (!locate_imports(image, hooks, ARRAYSIZE(hooks))) return false;
#pragma warning(push)
#pragma warning(disable: 4191)
    real_open = (Open)hooks[0].original;
    real_read = (Read)hooks[1].original;
    real_write = (Write)hooks[2].original;
    real_seek = (Seek)hooks[3].original;
    real_truncate = (FileAction)hooks[4].original;
    real_flush = (FileAction)hooks[5].original;
    real_close = (FileAction)hooks[6].original;
    real_delete = (Delete)hooks[7].original;
#pragma warning(pop)
    // Prepare every slot before changing any of them. These imports can share
    // a page, so restore saved page protection in reverse order.
    DWORD protection[ARRAYSIZE(hooks)], previous;
    size_t prepared = 0;
    for (; prepared < ARRAYSIZE(hooks); ++prepared) {
        if (!VirtualProtect(hooks[prepared].slot, sizeof(ULONG_PTR),
                            PAGE_READWRITE, &protection[prepared])) break;
    }
    const bool ready = prepared == ARRAYSIZE(hooks);
    if (ready) {
        for (size_t i = 0; i < ARRAYSIZE(hooks); ++i) {
            InterlockedExchangePointer((PVOID volatile *)hooks[i].slot, (PVOID)hooks[i].replacement);
        }
    }
    while (prepared) {
        --prepared;
        if (!VirtualProtect(hooks[prepared].slot, sizeof(ULONG_PTR), protection[prepared], &previous)) {
            fputs("CPU_PARDISO FAIL phase=11 could not restore SSD cache import protection\n", stderr);
            fflush(stderr);
            ExitProcess(90);
        }
    }
    return ready;
}

bool probe_start_mkl(const wchar_t *runtime, const wchar_t *prefix)
{
    wchar_t volume[MAX_PATH], filesystem[32];
    if (!GetVolumePathNameW(prefix, volume, ARRAYSIZE(volume)) ||
        GetDriveTypeW(volume) != DRIVE_FIXED ||
        !GetVolumeInformationW(volume, NULL, 0, NULL, NULL, NULL, filesystem, ARRAYSIZE(filesystem)) ||
        _wcsicmp(filesystem, L"NTFS")) return false;
    mode = ACTIVE;
    budget = 64;
    all_factor_writes = true;

    static const unsigned char digest[] = {
        0x83, 0xd1, 0x74, 0xac, 0x50, 0xac, 0xca, 0x47,
        0xd5, 0x5c, 0x8e, 0xf4, 0xeb, 0x02, 0x0c, 0x0a,
        0x0f, 0x07, 0xdb, 0x91, 0x3e, 0x8a, 0xc7, 0x7b,
        0xd6, 0xae, 0x1a, 0xc6, 0xcd, 0xde, 0xca, 0xd7
    };
    wchar_t module[MAX_PATH], loaded[MAX_PATH];
    if (wcscpy_s(module, MAX_PATH, runtime) || wcscpy_s(private_prefix, MAX_PATH, prefix))
        return false;
    wchar_t *filename = wcsrchr(module, L'\\');
    if (!filename || wcscpy_s(filename + 1, MAX_PATH - (size_t)(filename + 1 - module),
                             L"mkl_core.2.dll")) return false;
    HANDLE file = CreateFileW(module, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) return false;
    HMODULE image = verify_digest(file, digest) ?
        LoadLibraryExW(module, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32) :
        NULL;
    const BOOL closed = CloseHandle(file);
    const DWORD loaded_length = image ? GetModuleFileNameW(image, loaded, MAX_PATH) : 0;
    if (!closed || !loaded_length || loaded_length >= MAX_PATH || _wcsicmp(module, loaded)) {
        if (image) FreeLibrary(image);
        return false;
    }

    data_pages = VirtualAlloc(NULL, (SIZE_T)MIB, MEM_RESERVE, PAGE_READWRITE);
    if (data_pages && setup_writer() && install(image)) return true;

    if (written_pages) VirtualFree(written_pages, 0, MEM_RELEASE);
    if (data_pages) VirtualFree(data_pages, 0, MEM_RELEASE);
    written_pages = NULL;
    data_pages = NULL;
    FreeLibrary(image);
    return false;
}

void probe_begin(uint64_t next_factor, int next_phase)
{
    AcquireSRWLockExclusive(&lock);
    counts = (Counts){0};
    sample_path[0] = L'\0';
    if (factor != next_factor || next_phase != 33) {
        for (size_t i = 0; i < ARRAYSIZE(files); ++i)
            if (files[i].parked) release_parked(&files[i]);
    }
    factor = next_factor;
    phase = next_phase;
    if (budget) {
        const unsigned desired = phase == 33 && old_lru ? CACHE_SLOTS :
                                 (phase == 22 || phase == 33 ? MIB / PAGE_BYTES : 0);
        if (!configure_cache(desired, true)) ++counts.unknown;
    }
    first_ok = GetProcessIoCounters(GetCurrentProcess(), &first);
    ReleaseSRWLockExclusive(&lock);
}

bool probe_finish(int provider_error)
{
    AcquireSRWLockExclusive(&lock);
    IO_COUNTERS last = {0};
    const BOOL measure = first_ok && GetProcessIoCounters(GetCurrentProcess(), &last);
    const uint64_t ro = measure ? last.ReadOperationCount - first.ReadOperationCount : 0;
    const uint64_t rb = measure ? last.ReadTransferCount - first.ReadTransferCount : 0;
    const uint64_t wo = measure ? last.WriteOperationCount - first.WriteOperationCount : 0;
    const uint64_t wb = measure ? last.WriteTransferCount - first.WriteTransferCount : 0;
    const bool covered = measure && ro == counts.reads && rb == counts.read_bytes &&
                         wo == counts.writes && wb == counts.write_bytes;
    bool live = false;
    for (size_t i = 0; i < ARRAYSIZE(files); ++i)
        if (files[i].handle && !files[i].parked) live = true;
    const bool safe = mode == PASS ||
        (!live && !counts.mismatch && !counts.unknown &&
         ((phase != 22 && phase != 33) || covered));
    const int written = printf("QA_FACTOR mode=%d budget=%u factor=%" PRIu64
        " phase=%d error=%d covered=%d safe=%d native_ro=%" PRIu64 " native_rb=%" PRIu64
        " native_wo=%" PRIu64 " native_wb=%" PRIu64 " process_ro=%" PRIu64
        " process_rb=%" PRIu64 " process_wo=%" PRIu64 " process_wb=%" PRIu64
        " tail_hits=%" PRIu64 " tail_bytes=%" PRIu64 " mirror_hits=%" PRIu64
        " mirror_bytes=%" PRIu64 " lru_hits=%" PRIu64 " lru_bytes=%" PRIu64
        " protected=%" PRIu64 " parked=%" PRIu64
        " recalled=%" PRIu64 " bypass=%" PRIu64 " mismatch=%" PRIu64 " unknown=%" PRIu64
        " writer_hits=%" PRIu64 " writer_bytes=%" PRIu64
        " direct_requests=%" PRIu64 " direct_reads=%" PRIu64
        " direct_requested=%" PRIu64 " direct_returned=%" PRIu64
        " direct_payload=%" PRIu64 " direct_flush=%" PRIu64 " direct_eof=%" PRIu64
        " direct_declined=%" PRIu64 "\n",
        mode, budget, factor, phase, provider_error, covered, safe, counts.reads,
        counts.read_bytes, counts.writes, counts.write_bytes, ro, rb, wo, wb,
        counts.tail_hits, counts.tail_bytes, counts.mirror_hits, counts.mirror_bytes,
        counts.lru_hits, counts.lru_bytes,
        counts.protected_opens, counts.parked, counts.recalled, counts.bypass,
        counts.mismatch, counts.unknown, counts.writer_hits, counts.writer_bytes,
        counts.direct_requests, counts.direct_reads, counts.direct_requested,
        counts.direct_returned, counts.direct_payload, counts.direct_flush, counts.direct_eof,
        counts.direct_declined);
    if (sample_path[0] && !counts.protected_opens) {
        printf("QA_OPEN_SAMPLE path=%ls prefix=%ls access=%lu share=%lu disp=%lu flags=%lu kind=%u security=%u inherit=%u sd=%u templ=%u\n",
               sample_path, private_prefix, sample_access, sample_share, sample_disposition,
               sample_flags, sample_kind, sample_security, sample_inherit, sample_sd, sample_templ);
    }
    phase = 0;
    ReleaseSRWLockExclusive(&lock);
    return written >= 0 && safe;
}
