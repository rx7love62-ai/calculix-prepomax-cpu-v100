/* Private cold-read comparison. Buffered writes remain the authoritative file. */
enum { DIRECT_MAX = 64 * MIB, DIRECT_ALIGN_MAX = 65536 };
static bool direct_mode;
static unsigned char *direct_reservation;
static SIZE_T direct_committed;

static bool open_reader(PrivateFile *file)
{
    if (file->direct_handle) return true;

    FILE_STORAGE_INFO storage;
    if (!GetFileInformationByHandleEx(file->handle, FileStorageInfo, &storage, sizeof(storage)))
        return false;
    DWORD sector = storage.LogicalBytesPerSector;
    if (storage.PhysicalBytesPerSectorForAtomicity > sector)
        sector = storage.PhysicalBytesPerSectorForAtomicity;
    if (storage.PhysicalBytesPerSectorForPerformance > sector)
        sector = storage.PhysicalBytesPerSectorForPerformance;
    if (sector < 512 || sector > DIRECT_ALIGN_MAX || (sector & (sector - 1))) return false;

    // The primary read/write handle shares reads only. This alias shares the
    // existing primary's read/write access but gains no write access of its own.
    const HANDLE alias = ReOpenFile(file->handle, GENERIC_READ,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_FLAG_NO_BUFFERING);
    if (alias == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(alias, &info) || info.dwVolumeSerialNumber != file->volume ||
        (((uint64_t)info.nFileIndexHigh << 32) | info.nFileIndexLow) != file->id) {
        real_close(alias);
        return false;
    }
    file->direct_handle = alias;
    file->direct_sector = sector;
    return true;
}

static unsigned char *bounce_buffer(DWORD length, DWORD sector)
{
    // VirtualAlloc's reservation alignment on Windows is at least 64 KiB.
    if (!direct_reservation) {
        direct_reservation = VirtualAlloc(NULL, DIRECT_MAX, MEM_RESERVE, PAGE_READWRITE);
    }
    if (!direct_reservation || (uintptr_t)direct_reservation % sector) return NULL;
    if (length > direct_committed) {
        if (!VirtualAlloc(direct_reservation, length, MEM_COMMIT, PAGE_READWRITE)) return NULL;
        direct_committed = length;
    }
    return direct_reservation;
}

/* A false return before the native ReadFile requests the ordinary path. Once
 * attempted, direct failures are terminal for this diagnostic request. */
static bool cold_read(PrivateFile *file, int64_t offset, LPVOID buffer, DWORD request,
                      LPDWORD done, DWORD saved, BOOL *ok, DWORD *error)
{
    if (!file || !file->known_eof || offset < 0 || (uint64_t)offset >= file->eof) {
        if (file && offset >= 0 && file->known_eof && (uint64_t)offset >= file->eof)
            ++counts.direct_eof;
        else
            ++counts.direct_declined;
        return false;
    }
    if (!stable_file(file) || !open_reader(file)) {
        ++counts.direct_declined;
        return false;
    }

    const uint64_t at = (uint64_t)offset;
    const uint64_t available = file->eof - at;
    const DWORD value_bytes = available < request ? (DWORD)available : request;
    const uint64_t sector = file->direct_sector;
    const uint64_t mask = sector - 1;
    const uint64_t aligned = at & ~mask;
    const uint64_t span = ((at + value_bytes + mask) & ~mask) - aligned;
    if (!span) {
        ++counts.direct_declined;
        return false;
    }
    const DWORD staging_size = span > DIRECT_MAX ? DIRECT_MAX : (DWORD)span;
    unsigned char *const staging = bounce_buffer(staging_size, (DWORD)sector);
    if (!staging || !move(file->direct_handle, aligned)) {
        ++counts.direct_declined;
        return false;
    }
    if (file->buffered_dirty) {
        ++counts.direct_flush;
        if (!real_flush(file->handle)) {
            ++counts.unknown;
            *done = 0;
            *ok = FALSE;
            *error = GetLastError();
            return true;
        }
        file->buffered_dirty = false;
    }

    const uint64_t payload_end = at + value_bytes;
    const uint64_t aligned_end = aligned + span;
    DWORD kernel_error = saved;
    ++counts.direct_requests;
    for (uint64_t chunk_at = aligned; chunk_at < aligned_end;) {
        const uint64_t remaining = aligned_end - chunk_at;
        const DWORD chunk = remaining > DIRECT_MAX ? DIRECT_MAX : (DWORD)remaining;
        if (chunk_at != aligned && !move(file->direct_handle, chunk_at)) {
            ++counts.unknown;
            *done = 0;
            *ok = FALSE;
            *error = GetLastError();
            return true;
        }
        SetLastError(saved);
        DWORD device_bytes = 0;
        const BOOL success = real_read(file->direct_handle, staging, chunk, &device_bytes, NULL);
        kernel_error = GetLastError();
        ++counts.reads;
        ++counts.direct_reads;
        counts.direct_requested += chunk;
        if (success) {
            counts.read_bytes += device_bytes;
            counts.direct_returned += device_bytes;
        }
        const uint64_t chunk_end = chunk_at + chunk;
        const uint64_t copy_start = chunk_at > at ? chunk_at : at;
        const uint64_t copy_end = chunk_end < payload_end ? chunk_end : payload_end;
        if (!success || copy_end > chunk_at + device_bytes) {
            ++counts.unknown;
            *done = 0;
            *ok = FALSE;
            *error = success ? ERROR_READ_FAULT : kernel_error;
            return true;
        }
        if (copy_end > copy_start) {
            memcpy((unsigned char *)buffer + (size_t)(copy_start - at),
                   staging + (size_t)(copy_start - chunk_at), (size_t)(copy_end - copy_start));
        }
        chunk_at = chunk_end;
    }
    if (!move(file->handle, payload_end)) {
        ++counts.unknown;
        *done = 0;
        *ok = FALSE;
        *error = ERROR_READ_FAULT;
        return true;
    }
    *done = value_bytes;
    *ok = TRUE;
    *error = kernel_error;
    counts.direct_payload += value_bytes;
    return true;
}
