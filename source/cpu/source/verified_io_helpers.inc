typedef struct {
    const char *name;
    FARPROC replacement, original;
    ULONG_PTR *slot;
} Hook;

static bool locate_imports(HMODULE image, Hook *hooks, size_t count)
{
    const unsigned char *base = (const unsigned char *)image;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        return false;
    }
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        !nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress) {
        return false;
    }
    const IMAGE_IMPORT_DESCRIPTOR *desc = (const IMAGE_IMPORT_DESCRIPTOR *)(base +
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    const HMODULE kernel = GetModuleHandleW(L"KERNEL32.dll");
    for (; desc->Name; ++desc) {
        if (_stricmp((const char *)(base + desc->Name), "KERNEL32.dll") != 0 ||
            !desc->OriginalFirstThunk || !desc->FirstThunk) {
            continue;
        }
        const IMAGE_THUNK_DATA64 *name = (const IMAGE_THUNK_DATA64 *)(base +
            desc->OriginalFirstThunk);
        IMAGE_THUNK_DATA64 *iat = (IMAGE_THUNK_DATA64 *)(base + desc->FirstThunk);
        for (; name->u1.AddressOfData; ++name, ++iat) {
            if (IMAGE_SNAP_BY_ORDINAL64(name->u1.Ordinal)) {
                continue;
            }
            const IMAGE_IMPORT_BY_NAME *entry = (const IMAGE_IMPORT_BY_NAME *)(base +
                name->u1.AddressOfData);
            for (size_t i = 0; i < count; ++i) {
                Hook *hook = &hooks[i];
                if (strcmp(entry->Name, hook->name) == 0) {
                    hook->original = GetProcAddress(kernel, hook->name);
                    if (hook->slot || !hook->original ||
                        iat->u1.Function != (ULONG_PTR)hook->original) {
                        return false;
                    }
                    hook->slot = &iat->u1.Function;
                }
            }
        }
    }
    for (size_t i = 0; i < count; ++i) {
        if (!hooks[i].slot) {
            return false;
        }
    }
    return true;
}

static bool verify_digest(HANDLE file, const unsigned char expected[32])
{
    BCRYPT_ALG_HANDLE algorithm = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    unsigned char buffer[65536], actual[32];
    bool match = false;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0) {
        return false;
    }
    if (BCryptCreateHash(algorithm, &hash, NULL, 0, NULL, 0, 0) >= 0) {
        DWORD read;
        while (ReadFile(file, buffer, sizeof(buffer), &read, NULL)) {
            if (!read) {
                match = BCryptFinishHash(hash, actual, sizeof(actual), 0) >= 0 &&
                        memcmp(actual, expected, sizeof(actual)) == 0;
                break;
            }
            if (BCryptHashData(hash, buffer, read, 0) < 0) {
                break;
            }
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return match;
}

