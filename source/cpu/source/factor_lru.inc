/* Bounded LRU of complete known pages, with a short valid last page at EOF. */
enum { PAGE_BYTES = 4096, CACHE_SLOTS = 32768, CACHE_BUCKETS = 65536 };

typedef struct {
    uint64_t generation, number;
    uint32_t older, newer, hash;
    uint32_t valid;
} CachePage;

static CachePage pages[CACHE_SLOTS + 1];
static uint32_t buckets[CACHE_BUCKETS];
static uint32_t newest, oldest, free_page, initialized_slots, capacity;
static unsigned char *data_pages;

static uint32_t bucket_for(uint64_t generation, uint64_t number)
{
    const uint64_t x = generation * UINT64_C(0x9e3779b97f4a7c15) ^
                       number * UINT64_C(0xbf58476d1ce4e5b9);
    return (uint32_t)((x ^ (x >> 32)) & (CACHE_BUCKETS - 1));
}

static uint32_t lookup(uint64_t generation, uint64_t number)
{
    for (uint32_t slot = buckets[bucket_for(generation, number)]; slot; slot = pages[slot].hash) {
        if (pages[slot].generation == generation && pages[slot].number == number) return slot;
    }
    return 0;
}

static unsigned char *page_data(uint32_t slot)
{
    return data_pages + ((size_t)slot - 1) * PAGE_BYTES;
}

static void detach_recency(uint32_t slot)
{
    CachePage *const page = &pages[slot];
    if (page->newer) pages[page->newer].older = page->older;
    else newest = page->older;
    if (page->older) pages[page->older].newer = page->newer;
    else oldest = page->newer;
}

static void mark_newest(uint32_t slot)
{
    CachePage *const page = &pages[slot];
    page->newer = 0;
    page->older = newest;
    if (newest) pages[newest].newer = slot;
    else oldest = slot;
    newest = slot;
}

static void remove_cache_page(uint32_t slot)
{
    CachePage *const page = &pages[slot];
    uint32_t *link = &buckets[bucket_for(page->generation, page->number)];
    while (*link != slot) link = &pages[*link].hash;
    *link = page->hash;
    detach_recency(slot);
    page->hash = free_page;
    free_page = slot;
}

static void invalidate(uint64_t generation, uint64_t offset, uint64_t length)
{
    if (!length || !capacity) return;
    const uint64_t begin = offset / PAGE_BYTES;
    const uint64_t end = (offset + length - 1) / PAGE_BYTES;
    if (end - begin >= capacity) {
        uint32_t slot = oldest;
        while (slot) {
            const uint32_t next = pages[slot].newer;
            if (pages[slot].generation == generation && pages[slot].number >= begin &&
                pages[slot].number <= end) remove_cache_page(slot);
            slot = next;
        }
        return;
    }
    for (uint64_t number = begin; number <= end; ++number) {
        const uint32_t slot = lookup(generation, number);
        if (slot) remove_cache_page(slot);
    }
}

static void remember_page(uint64_t generation, uint64_t number,
                          const unsigned char *bytes, uint32_t length)
{
    uint32_t slot = lookup(generation, number);
    if (slot) {
        detach_recency(slot);
    } else {
        if (!free_page && initialized_slots == capacity) remove_cache_page(oldest);
        if (free_page) {
            slot = free_page;
            free_page = pages[slot].hash;
        } else {
            slot = ++initialized_slots;
        }
        const uint32_t bucket = bucket_for(generation, number);
        pages[slot].generation = generation;
        pages[slot].number = number;
        pages[slot].hash = buckets[bucket];
        buckets[bucket] = slot;
    }
    memcpy(page_data(slot), bytes, length);
    pages[slot].valid = length;
    mark_newest(slot);
}

/* A native read may end at EOF. The first page is eligible only from its beginning. */
static void remember_read(const PrivateFile *file, uint64_t offset,
                          const unsigned char *bytes, DWORD actual)
{
    if (!capacity || !file->known_eof || file->opaque) return;
    const uint64_t end = offset + actual;
    uint64_t at = (offset + PAGE_BYTES - 1) / PAGE_BYTES * PAGE_BYTES;
    while (at < end) {
        const uint64_t remainder = end - at;
        const uint32_t n = remainder < PAGE_BYTES ? (uint32_t)remainder : PAGE_BYTES;
        if (n != PAGE_BYTES && end != file->eof) break;
        if (file != mirror_file || at + n > mirror_known)
            remember_page(file->generation, at / PAGE_BYTES, bytes + (size_t)(at - offset), n);
        at += n;
    }
}

typedef enum { ALL_KNOWN, COPY, COMPARE } CacheAction;

/* ALL_KNOWN does not alter recency. Only an actual full hit promotes its pages. */
static bool cached_range(const PrivateFile *file, uint64_t offset, DWORD bytes,
                         unsigned char *buffer, CacheAction action)
{
    if (!capacity) return false;
    const uint64_t end = offset + bytes;
    uint64_t at = offset;
    if (file == mirror_file && at < mirror_known) {
        const size_t n = (size_t)((end < mirror_known ? end : mirror_known) - at);
        if (action == COPY) memcpy(buffer, mirror + at, n);
        if (action == COMPARE && memcmp(buffer, mirror + at, n)) return false;
        at += n;
    }
    for (; at < end;) {
        const uint64_t number = at / PAGE_BYTES;
        const uint32_t slot = lookup(file->generation, number);
        const uint32_t within = (uint32_t)(at % PAGE_BYTES);
        const uint32_t amount = PAGE_BYTES - within;
        const uint32_t n = end - at < amount ? (uint32_t)(end - at) : amount;
        if (!slot || pages[slot].valid < within + n) return false;
        const unsigned char *const src = page_data(slot) + within;
        if (action == COPY) memcpy(buffer + (size_t)(at - offset), src, n);
        if (action == COMPARE && memcmp(buffer + (size_t)(at - offset), src, n)) return false;
        if (action != ALL_KNOWN) {
            detach_recency(slot);
            mark_newest(slot);
        }
        at += n;
    }
    return true;
}

static bool configure_cache(unsigned desired_pages, bool reset)
{
    if (capacity == desired_pages && !reset) return true;
    if (capacity && !VirtualFree(data_pages, (size_t)capacity * PAGE_BYTES, MEM_DECOMMIT))
        return false;
    capacity = 0;
    if (desired_pages && !VirtualAlloc(data_pages, (size_t)desired_pages * PAGE_BYTES,
                                      MEM_COMMIT, PAGE_READWRITE)) return false;
    memset(buckets, 0, sizeof(buckets));
    newest = oldest = free_page = initialized_slots = 0;
    capacity = desired_pages;
    return true;
}
