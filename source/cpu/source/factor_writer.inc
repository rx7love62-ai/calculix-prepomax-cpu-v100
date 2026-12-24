/* Explicit bytes written to any proven private factor handle, under a shared cap. */
enum { WRITER_BUCKETS = 32768, WRITER_64_CAP = 64 * MIB };

typedef struct {
    uint64_t generation, number;
    uint32_t next;
    uint64_t known[PAGE_BYTES / 64];
    unsigned char bytes[PAGE_BYTES];
} WrittenPage;

static bool all_factor_writes;
static WrittenPage *written_pages;
static uint32_t written_buckets[WRITER_BUCKETS];
static uint32_t written_capacity, written_slots, written_free;

static uint32_t writer_bucket(uint64_t generation, uint64_t number)
{
    return bucket_for(generation, number) & (WRITER_BUCKETS - 1);
}

static uint32_t written_lookup(uint64_t generation, uint64_t number)
{
    for (uint32_t i = written_buckets[writer_bucket(generation, number)];
         i; i = written_pages[i].next) {
        if (written_pages[i].generation == generation && written_pages[i].number == number)
            return i;
    }
    return 0;
}

static WrittenPage *written_add(PrivateFile *file, uint64_t number)
{
    uint32_t slot = written_lookup(file->generation, number);
    if (slot) return &written_pages[slot];
    if (written_free) {
        slot = written_free;
        written_free = written_pages[slot].next;
    } else if (written_slots < written_capacity) {
        slot = ++written_slots;
    } else {
        return NULL;
    }
    WrittenPage *const page = &written_pages[slot];
    memset(page->known, 0, sizeof(page->known));
    page->generation = file->generation;
    page->number = number;
    const uint32_t bucket = writer_bucket(file->generation, number);
    page->next = written_buckets[bucket];
    written_buckets[bucket] = slot;
    ++file->written_count;
    return page;
}

typedef enum { MARK_BYTES, FORGET_BYTES, CHECK_BYTES } CoveredAction;

static bool covered_bytes(WrittenPage *page, uint32_t within, uint32_t left, CoveredAction action)
{
    while (left) {
        const uint32_t bit = within % 64;
        const uint32_t room = 64 - bit;
        const uint32_t width = left < room ? left : room;
        const uint64_t ones = width == 64 ? UINT64_MAX : (UINT64_C(1) << width) - 1;
        const uint64_t bits = ones << bit;
        uint64_t *const cell = &page->known[within / 64];
        if (action == MARK_BYTES) *cell |= bits;
        else if (action == FORGET_BYTES) *cell &= ~bits;
        else if ((*cell & bits) != bits) return false;
        within += width;
        left -= width;
    }
    return true;
}

static void remove_written(PrivateFile *file, uint32_t slot)
{
    WrittenPage *const page = &written_pages[slot];
    uint32_t *link = &written_buckets[writer_bucket(page->generation, page->number)];
    while (*link && *link != slot) link = &written_pages[*link].next;
    if (*link != slot) {
        ++counts.unknown;
        return;
    }
    *link = page->next;
    page->generation = 0;
    page->next = written_free;
    written_free = slot;
    --file->written_count;
}

static void forget_after(PrivateFile *file, uint64_t offset)
{
    if (!file->written_count) return;
    const uint64_t first_page = offset / PAGE_BYTES;
    const uint32_t within = (uint32_t)(offset % PAGE_BYTES);
    for (uint32_t slot = 1; slot <= written_slots; ++slot) {
        WrittenPage *const page = &written_pages[slot];
        if (page->generation != file->generation || page->number < first_page) continue;
        if (page->number == first_page && within) {
            (void)covered_bytes(page, within, PAGE_BYTES - within, FORGET_BYTES);
        } else {
            remove_written(file, slot);
        }
    }
}

static void keep_written(PrivateFile *file, uint64_t offset, const unsigned char *bytes, DWORD length)
{
    if (!written_pages) return;
    const uint64_t end = offset + length;
    for (uint64_t at = offset; at < end;) {
        const uint32_t within = (uint32_t)(at % PAGE_BYTES);
        const uint32_t room = PAGE_BYTES - within;
        const uint32_t n = end - at < room ? (uint32_t)(end - at) : room;
        WrittenPage *const page = written_add(file, at / PAGE_BYTES);
        if (page) {
            memcpy(page->bytes + within, bytes + (size_t)(at - offset), n);
            (void)covered_bytes(page, within, n, MARK_BYTES);
        }
        at += n;
    }
}

static bool written_range(const PrivateFile *file, uint64_t offset, DWORD bytes,
                          unsigned char *buffer, CacheAction action)
{
    if (!file->written_count) return false;
    const uint64_t end = offset + bytes;
    for (uint64_t at = offset; at < end;) {
        const uint32_t index = written_lookup(file->generation, at / PAGE_BYTES);
        const uint32_t within = (uint32_t)(at % PAGE_BYTES);
        const uint32_t room = PAGE_BYTES - within;
        const uint32_t n = end - at < room ? (uint32_t)(end - at) : room;
        if (!index || !covered_bytes(&written_pages[index], within, n, CHECK_BYTES))
            return false;
        if (action != ALL_KNOWN) {
            const unsigned char *const data = written_pages[index].bytes + within;
            unsigned char *const out = buffer + (size_t)(at - offset);
            if (action == COPY) memcpy(out, data, n);
            else if (memcmp(out, data, n)) return false;
        }
        at += n;
    }
    return true;
}

static bool setup_writer(void)
{
    // Count metadata for both the write cache and its 1 MiB read cache.
    const size_t read_meta = sizeof(pages) + sizeof(buckets);
    const size_t data_room = WRITER_64_CAP - MIB - sizeof(written_buckets) - read_meta;
    written_capacity = (uint32_t)(data_room / sizeof(WrittenPage)) - 1;
    written_pages = VirtualAlloc(NULL, (SIZE_T)(written_capacity + 1) * sizeof(WrittenPage),
                                 MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    return written_pages != NULL;
}
