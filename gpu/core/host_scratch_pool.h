/* Private to each translation unit. Only storage is reused, never numeric state.
 * Callers reset the cursor between batches and overwrite every live input/output.
 * Records with counters must be explicitly cleared. Lifetime: solver process. */
static struct { void *data; size_t bytes; } scratch_slots[24];
static unsigned scratch_cursor;
static void *alloc(size_t n,size_t width) {
 size_t bytes;unsigned slot;void *next;
 if(n&&width>SIZE_MAX/n)fail("scratch allocation size overflow");
 bytes=n*width;slot=scratch_cursor++;
 if(slot>=24)fail("scratch allocation slot overflow");
 if(bytes>scratch_slots[slot].bytes) {
  next=malloc(bytes);
  if(!next)fail("scratch allocation failed");
  free(scratch_slots[slot].data);
  scratch_slots[slot].data=next;scratch_slots[slot].bytes=bytes;
 }
 return scratch_slots[slot].data;
}
