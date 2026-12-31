/* The object cache's pack file (Utilities/object_pack.c), one file of
 * compiled objects a directory:
 *
 * - records written one after another are all found again, each with its
 *   name, its place and its length, and each object lies at a multiple of
 *   16 bytes;
 * - a record cut short anywhere - its end mark missing, its lengths running
 *   past the end of the file - ends the file there: everything before it
 *   counts, nothing after it, and the length returned is where the next
 *   record is to be written;
 * - a file that does not start as a pack holds nothing;
 * - in the index, a name added twice finds the one added last;
 * - threads adding to the index while others look names up: every name
 *   added is found, with its own entry. (Built a second time with
 *   ThreadSanitizer.)
 * - a pack is opened from its file's mapping where there is one, reading
 *   nothing, and lends its objects from it; the mapping ends once, with the
 *   image's last hold; without one the file is read whole, as before.
 *
 * Usage: test_object_pack */

#include "../../../Utilities/object_pack.h"
#include "test_common.h"

#include <pthread.h>

#define OBJECTS 300

static uint8_t file[4 << 20];

static size_t object_len(int i) { return (size_t)(i * 37 % 5000) + 1; }

static int object_name(char *name, int i)
{
   return sprintf(name, "v8-kusa-%d-of-the-module.obj", i * 7919);
}

/* Appends a record as the cache does: the start, the object, the end */
static uint64_t put(uint64_t at, int i)
{
   char name[64];
   uint32_t name_len = (uint32_t)object_name(name, i);
   size_t len        = object_len(i);
   uint64_t off      = object_pack_record_begin(file + at, name, name_len, len);
   size_t k;
   for (k = 0; k < len; k++)
      file[at + off + k] = (uint8_t)(i + k);
   object_pack_record_end(file + at + off + len, name_len, len);
   return at + object_pack_record_size(name_len, len);
}

static uint64_t fill(void)
{
   uint64_t at = OBJECT_PACK_FILE_HEADER;
   int i;
   memset(file, 0xEE, sizeof(file));
   object_pack_file_header(file);
   for (i = 0; i < OBJECTS; i++)
      at = put(at, i);
   return at;
}

static void records(void)
{
   static struct object_pack_entry entries[OBJECTS];
   size_t count   = 0;
   uint64_t end   = fill();
   uint64_t valid = object_pack_scan(file, end, NULL, 0, &count);
   int i;

   TEST_CHECK(valid == end);
   TEST_CHECK(count == OBJECTS);

   valid = object_pack_scan(file, end, entries, OBJECTS, &count);
   TEST_CHECK(valid == end && count == OBJECTS);
   for (i = 0; i < OBJECTS; i++)
   {
      char name[64];
      uint32_t name_len = (uint32_t)object_name(name, i);
      size_t k, bad = 0;
      TEST_CHECK(entries[i].name_len == name_len);
      TEST_CHECK(memcmp(entries[i].name, name, name_len) == 0);
      TEST_CHECK(entries[i].size == object_len(i));
      TEST_CHECK(entries[i].offset % 16 == 0);
      for (k = 0; k < entries[i].size; k++)
         bad += file[entries[i].offset + k] != (uint8_t)(i + k);
      TEST_CHECK(bad == 0);
   }

   /* Past what was written: the fill, not a record */
   valid = object_pack_scan(file, sizeof(file), NULL, 0, &count);
   TEST_CHECK(valid == end && count == OBJECTS);
}

static void cut_short(void)
{
   uint64_t end = fill();
   uint64_t starts[OBJECTS + 1];
   uint64_t at  = OBJECT_PACK_FILE_HEADER;
   size_t count = 0;
   uint64_t valid, len;
   int i;

   for (i = 0; i < OBJECTS; i++)
   {
      char name[64];
      starts[i] = at;
      at += object_pack_record_size((uint32_t)object_name(name, i), object_len(i));
   }
   starts[OBJECTS] = at;
   TEST_CHECK(at == end);

   /* The file ending anywhere inside record 200 */
   for (len = starts[200] + 1; len < starts[201]; len += 7)
   {
      valid = object_pack_scan(file, len, NULL, 0, &count);
      if (valid != starts[200] || count != 200)
      {
         TEST_CHECK(valid == starts[200] && count == 200);
         break;
      }
   }

   /* Record 100 never written (its place reserved, then the write failed):
    * the records after it do not count, and the next goes where it was */
   memset(file + starts[100], 0, (size_t)(starts[101] - starts[100]));
   valid = object_pack_scan(file, end, NULL, 0, &count);
   TEST_CHECK(valid == starts[100] && count == 100);

   /* Its start written but not its end mark */
   fill();
   memset(file + starts[101] - 16, 0, 16);
   valid = object_pack_scan(file, end, NULL, 0, &count);
   TEST_CHECK(valid == starts[100] && count == 100);

   /* Its end mark's lengths right but not the mark itself */
   fill();
   file[starts[101] - 16] ^= 0x40;
   valid = object_pack_scan(file, end, NULL, 0, &count);
   TEST_CHECK(valid == starts[100] && count == 100);

   /* A length that runs past the end of the file, or wraps round */
   fill();
   {
      uint64_t huge = ~(uint64_t)0 - 20;
      memcpy(file + starts[50] + 8, &huge, sizeof(huge));
      valid = object_pack_scan(file, end, NULL, 0, &count);
      TEST_CHECK(valid == starts[50] && count == 50);
      huge = end;
      memcpy(file + starts[50] + 8, &huge, sizeof(huge));
      valid = object_pack_scan(file, end, NULL, 0, &count);
      TEST_CHECK(valid == starts[50] && count == 50);
   }

   /* Not a pack */
   fill();
   file[3] ^= 1;
   valid = object_pack_scan(file, end, NULL, 0, &count);
   TEST_CHECK(valid == 0 && count == 0);
   TEST_CHECK(!object_pack_file_valid(file, end));
   fill();
   TEST_CHECK(object_pack_file_valid(file, end));
   TEST_CHECK(!object_pack_file_valid(file, 15));
   valid = object_pack_scan(file, 0, NULL, 0, &count);
   TEST_CHECK(valid == 0 && count == 0);
}

/* The index, from several threads */
#define ADDERS   4
#define PER_ADDER 5000

static struct object_pack_index index_;
static struct object_pack_entry added[ADDERS][PER_ADDER];
static char names[ADDERS][PER_ADDER][24];
static retro_atomic_int_t done[ADDERS];
static retro_atomic_int_t wrong;

static void *adder(void *arg)
{
   int t = (int)(size_t)arg;
   int i;
   for (i = 0; i < PER_ADDER; i++)
   {
      struct object_pack_entry *e = &added[t][i];
      e->name     = names[t][i];
      e->name_len = (uint32_t)sprintf(names[t][i], "obj-%d-%d", t, i);
      e->offset   = (uint64_t)t * PER_ADDER + i;
      e->size     = 1;
      object_pack_index_add(&index_, e);
      retro_atomic_store_release_int(&done[t], i + 1);
   }
   return NULL;
}

static void *finder(void *arg)
{
   int rounds;
   (void)arg;
   for (rounds = 0; rounds < 40; rounds++)
   {
      int t;
      for (t = 0; t < ADDERS; t++)
      {
         /* Everything this adder had added when asked is there */
         int n = retro_atomic_load_acquire_int(&done[t]);
         int i;
         for (i = 0; i < n; i += 13)
         {
            char name[24];
            uint32_t len = (uint32_t)sprintf(name, "obj-%d-%d", t, i);
            const struct object_pack_entry *e =
               object_pack_index_find(&index_, name, len);
            if (!e || e != &added[t][i])
               retro_atomic_fetch_add_int(&wrong, 1);
         }
      }
   }
   return NULL;
}

static void index_threads(void)
{
   pthread_t add[ADDERS], find[2];
   struct object_pack_entry again;
   int t, i, missing = 0;

   object_pack_index_init(&index_);
   TEST_CHECK(object_pack_index_find(&index_, "obj-0-0", 7) == NULL);

   for (t = 0; t < ADDERS; t++)
      pthread_create(&add[t], NULL, adder, (void*)(size_t)t);
   for (t = 0; t < 2; t++)
      pthread_create(&find[t], NULL, finder, NULL);
   for (t = 0; t < ADDERS; t++)
      pthread_join(add[t], NULL);
   for (t = 0; t < 2; t++)
      pthread_join(find[t], NULL);

   TEST_CHECK(retro_atomic_load_acquire_int(&wrong) == 0);
   for (t = 0; t < ADDERS; t++)
      for (i = 0; i < PER_ADDER; i++)
         missing += object_pack_index_find(&index_, names[t][i],
               added[t][i].name_len) != &added[t][i];
   TEST_CHECK(missing == 0);
   TEST_CHECK(object_pack_index_find(&index_, "obj-0-0x", 8) == NULL);
   TEST_CHECK(object_pack_index_find(&index_, "obj-0-", 6) == NULL);

   /* The same name again: the later one */
   again.name     = "obj-2-77";
   again.name_len = 8;
   again.offset   = 123456;
   again.size     = 9;
   object_pack_index_add(&index_, &again);
   TEST_CHECK(object_pack_index_find(&index_, "obj-2-77", 8) == &again);
}

/* A pack's file in memory: what is read, what is written, and a mapping */
struct mem_file
{
   uint8_t *bytes;
   uint64_t size;
   unsigned reads;    /* read_at calls */
   unsigned maps;
   unsigned unmaps;
   int can_map;
};

static uint64_t mem_size(void *f) { return ((struct mem_file*)f)->size; }

static uint64_t mem_read_at(void *f, uint64_t offset, void *buf, uint64_t len)
{
   struct mem_file *m = (struct mem_file*)f;
   m->reads++;
   if (offset > m->size)
      return 0;
   if (len > m->size - offset)
      len = m->size - offset;
   memcpy(buf, m->bytes + offset, (size_t)len);
   return len;
}

static uint64_t mem_write_at(void *f, uint64_t offset, const void *buf, uint64_t len)
{
   struct mem_file *m = (struct mem_file*)f;
   memcpy(m->bytes + offset, buf, (size_t)len);
   if (offset + len > m->size)
      m->size = offset + len;
   return len;
}

static const uint8_t *mem_map(void *f, uint64_t *len)
{
   struct mem_file *m = (struct mem_file*)f;
   m->maps++;
   *len = m->can_map ? m->size : 0;
   return m->can_map ? m->bytes : NULL;
}

static void mem_unmap(void *f) { ((struct mem_file*)f)->unmaps++; }

static void mem_io(struct object_pack_io *io, struct mem_file *m, int with_map)
{
   memset(io, 0, sizeof(*io));
   io->file     = m;
   io->size     = mem_size;
   io->read_at  = mem_read_at;
   io->write_at = mem_write_at;
   if (with_map)
   {
      io->map_file = m;
      io->map      = mem_map;
      io->unmap    = mem_unmap;
   }
}

/* Every object of the filled file is found and lent from the image */
static void check_lent(const struct object_pack *pack, const uint8_t *base)
{
   int i;
   for (i = 0; i < OBJECTS; i++)
   {
      char name[64];
      uint32_t name_len = (uint32_t)object_name(name, i);
      const struct object_pack_entry *e = object_pack_find(pack, name, name_len);
      const uint8_t *lent = e ? object_pack_lent(pack, e) : NULL;
      TEST_CHECK(e && e->size == object_len(i));
      TEST_CHECK(lent && lent[0] == (uint8_t)i);
      if (base)
         TEST_CHECK(lent == base + e->offset);   /* the file's own bytes */
      else
         TEST_CHECK(lent && ((uintptr_t)lent & 15) == 0);
   }
}

/* A pack opened: mapped where its file can be (nothing read, the objects
 * lent from the mapping, the mapping ended once, with the image's last
 * hold), read whole where it cannot; an object added since is read from
 * the file; a file that is not a pack is started over either way. */
static void opened(void)
{
   struct mem_file m;
   struct object_pack_io io;
   struct object_pack pack;
   const struct object_pack_entry *e;
   struct object_pack_image *hold;
   uint8_t got[16];
   uint64_t end = fill();

   /* mapped */
   memset(&m, 0, sizeof(m));
   m.bytes = file; m.size = end; m.can_map = 1;
   mem_io(&io, &m, 1);
   object_pack_open(&pack, &io);
   TEST_CHECK(m.maps == 1 && m.reads == 0 && m.unmaps == 0);
   TEST_CHECK(pack.image == file && pack.lent_len == end);
   check_lent(&pack, file);

   /* added since: at the end, not lent, read from the file */
   e = object_pack_add(&pack, "added-since", 11, "0123456789abcdef", 16);
   TEST_CHECK(e && e->offset >= end && m.size > end);
   TEST_CHECK(e && !object_pack_lent(&pack, e));
   TEST_CHECK(e && object_pack_read(&pack, e, got) && !memcmp(got, "0123456789abcdef", 16));
   TEST_CHECK(object_pack_find(&pack, "added-since", 11) == e);

   /* a borrower's hold outlives the pack: the mapping ends with it */
   hold = pack.image_hold;
   object_pack_image_take(hold);
   object_pack_close(&pack);
   TEST_CHECK(m.unmaps == 0);
   object_pack_image_drop(hold);
   TEST_CHECK(m.unmaps == 1);

   /* opened again, the one added is in the image too */
   m.maps = m.unmaps = m.reads = 0;
   mem_io(&io, &m, 1);
   object_pack_open(&pack, &io);
   e = object_pack_find(&pack, "added-since", 11);
   TEST_CHECK(e && object_pack_lent(&pack, e) && !memcmp(object_pack_lent(&pack, e), "0123456789abcdef", 16));
   object_pack_close(&pack);
   TEST_CHECK(m.maps == 1 && m.unmaps == 1 && m.reads == 0);

   /* a file that cannot be mapped: its opening ended at once, read whole */
   end = fill();
   memset(&m, 0, sizeof(m));
   m.bytes = file; m.size = end; m.can_map = 0;
   mem_io(&io, &m, 1);
   object_pack_open(&pack, &io);
   TEST_CHECK(m.maps == 1 && m.unmaps == 1 && m.reads == 1);
   TEST_CHECK(pack.image && pack.image != file && pack.lent_len == end);
   check_lent(&pack, NULL);
   object_pack_close(&pack);
   TEST_CHECK(m.unmaps == 1);

   /* with no mapping asked for: read whole, as before */
   memset(&m, 0, sizeof(m));
   m.bytes = file; m.size = end;
   mem_io(&io, &m, 0);
   object_pack_open(&pack, &io);
   TEST_CHECK(m.maps == 0 && m.reads == 1 && pack.lent_len == end);
   check_lent(&pack, NULL);
   object_pack_close(&pack);

   /* not a pack: nothing of it counts, mapped or read, and it is started
    * over; the mapping is not kept */
   {
      int with_map;
      for (with_map = 0; with_map < 2; with_map++)
      {
         uint8_t header[OBJECT_PACK_FILE_HEADER];
         memset(file, 0x5A, 4096);
         memset(&m, 0, sizeof(m));
         m.bytes = file; m.size = 4096; m.can_map = 1;
         mem_io(&io, &m, with_map);
         object_pack_open(&pack, &io);
         object_pack_file_header(header);
         TEST_CHECK(!pack.image && !pack.image_hold && !memcmp(file, header, sizeof(header)));
         TEST_CHECK(m.unmaps == (unsigned)with_map);
         e = object_pack_add(&pack, "first", 5, "x", 1);
         TEST_CHECK(e && e->offset > OBJECT_PACK_FILE_HEADER && e->offset < 256);
         object_pack_close(&pack);
         TEST_CHECK(m.unmaps == (unsigned)with_map);
      }
   }

   /* an empty file: nothing to map, its opening ended, a header written */
   memset(&m, 0, sizeof(m));
   m.bytes = file; m.size = 0; m.can_map = 1;
   mem_io(&io, &m, 1);
   object_pack_open(&pack, &io);
   TEST_CHECK(m.maps == 0 && m.unmaps == 1 && m.size == OBJECT_PACK_FILE_HEADER);
   object_pack_close(&pack);
}

/* A pack of just those whose names begin with something: as they were, the
 * last one of a name, whatever lies between them */
static void left_out(void)
{
   static uint8_t was[1 << 16], is[1 << 16];
   struct mem_file m, n;
   struct object_pack_io io;
   struct object_pack pack;
   char name[32], data[600];
   uint64_t others, kept, before;
   uint32_t i;

   memset(&m, 0, sizeof(m));
   m.bytes = was;
   mem_io(&io, &m, 0);
   object_pack_open(&pack, &io);
   for (i = 0; i < 60; i++)
   {
      /* v1 and v2 in runs of 1 to 3, and three of v2 twice */
      const uint32_t which = i >= 57 ? i - 57 : i;
      memset(data, (int)i + 1, sizeof(data));
      sprintf(name, "v%u-%u", which % 7 < 3 ? 2u : 1u, (unsigned)which);
      TEST_CHECK(object_pack_add(&pack, name, (uint32_t)strlen(name), data, which * 9) != NULL);
   }
   before = m.size;
   object_pack_close(&pack);

   m.can_map = 1;
   mem_io(&io, &m, 1);
   object_pack_open(&pack, &io);
   kept = object_pack_kept(&pack, "v2-", 3, &others);
   TEST_CHECK(kept && others && kept + others + OBJECT_PACK_FILE_HEADER == before);
   memset(&n, 0, sizeof(n));
   n.bytes = is;
   mem_io(&io, &n, 0);
   TEST_CHECK(object_pack_copy(&pack, "v2-", 3, &io));
   TEST_CHECK(n.size == kept + OBJECT_PACK_FILE_HEADER);
   object_pack_close(&pack);

   object_pack_open(&pack, &io);
   TEST_CHECK(object_pack_kept(&pack, "v2-", 3, &others) == kept && !others);
   for (i = 0; i < 57; i++)
   {
      const int old = i % 7 >= 3;
      const struct object_pack_entry *e;
      const uint8_t *lent;
      uint32_t k;
      sprintf(name, "v%u-%u", old ? 1u : 2u, (unsigned)i);
      e = object_pack_find(&pack, name, (uint32_t)strlen(name));
      TEST_CHECK(old ? !e : e && e->size == i * 9);
      lent = e ? object_pack_lent(&pack, e) : NULL;
      for (k = 0; lent && k < i * 9; k++)
         TEST_CHECK(lent[k] == (uint8_t)((i < 3 ? i + 57 : i) + 1));
   }
   object_pack_close(&pack);

   /* none of them: an empty pack */
   mem_io(&io, &m, 1);
   object_pack_open(&pack, &io);
   TEST_CHECK(object_pack_kept(&pack, "v3-", 3, &others) == 0 && others == before - OBJECT_PACK_FILE_HEADER);
   memset(&n, 0, sizeof(n));
   n.bytes = is;
   mem_io(&io, &n, 0);
   TEST_CHECK(object_pack_copy(&pack, "v3-", 3, &io) && n.size == OBJECT_PACK_FILE_HEADER);
   object_pack_close(&pack);
}

static uint64_t mem_read_short(void *f, uint64_t offset, void *buf, uint64_t len)
{
   return mem_read_at(f, offset, buf, len > 512 ? 512 : len);
}

/* A file that cannot be read is not written over */
static void not_read(void)
{
   static uint8_t is[4096], was[4096];
   struct mem_file m;
   struct object_pack_io io;
   struct object_pack pack;
   char data[600];
   uint64_t size;

   memset(&m, 0, sizeof(m));
   m.bytes = is;
   memset(data, 7, sizeof(data));
   mem_io(&io, &m, 0);
   object_pack_open(&pack, &io);
   TEST_CHECK(object_pack_add(&pack, "first", 5, data, sizeof(data)) != NULL);
   object_pack_close(&pack);
   size = m.size;
   memcpy(was, is, sizeof(was));

   io.read_at = mem_read_short;
   object_pack_open(&pack, &io);
   TEST_CHECK(!object_pack_find(&pack, "first", 5));
   TEST_CHECK(!object_pack_add(&pack, "second", 6, data, 16));
   object_pack_close(&pack);
   TEST_CHECK(m.size == size && !memcmp(was, is, sizeof(was)));

   io.read_at = mem_read_at;
   object_pack_open(&pack, &io);
   TEST_CHECK(object_pack_find(&pack, "first", 5) != NULL);
   object_pack_close(&pack);
}

int main(void)
{
   not_read();
   left_out();
   records();
   cut_short();
   index_threads();
   opened();
   printf("test_object_pack: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
