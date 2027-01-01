/* What a call of a C library module says in the log: see hle_module.h. C89. */

#include <stdio.h>

#include "hle_module.h"

struct hle_out
{
   char  *hle_to;
   size_t hle_at;
   size_t hle_room;
};

static void hle_put(struct hle_out *o, char c)
{
   if (o->hle_at < o->hle_room)
      o->hle_to[o->hle_at++] = c;
}

static void hle_puts(struct hle_out *o, const char *s)
{
   while (*s)
      hle_put(o, *s++);
}

static void hle_put_number(struct hle_out *o, uint64_t v, unsigned base)
{
   char digits[24];
   unsigned n = 0;
   do
   {
      digits[n++] = "0123456789abcdef"[v % base];
      v          /= base;
   } while (v);
   while (n)
      hle_put(o, digits[--n]);
}

size_t hle_format(char *out, size_t size, const char *args, const struct hle_caller *call, hle_text_t text)
{
   struct hle_out o;

   if (!size)
      return 0;
   o.hle_to   = out;
   o.hle_at   = 0;
   o.hle_room = size - 1;

   while (*args)
   {
      unsigned bits = 32;
      uint64_t v;

      if (args[0] != '%' || args[1] < '1' || args[1] > '8')
      {
         hle_put(&o, *args++);
         continue;
      }
      if (args[2] == 'f')
      {
         char said[32];
         sprintf(said, "%g", call->hle_fpr[args[1] - '1']);
         hle_puts(&o, said);
         args += 3;
         continue;
      }
      v     = call->hle_gpr[args[1] - '1'];
      args += 2;
      if (*args == 'b')
         bits = 8;
      else if (*args == 'h')
         bits = 16;
      else if (*args == 'l')
         bits = 64;
      if (bits != 32)
         args++;
      if (bits != 64)
         v &= ((uint64_t)1 << bits) - 1;

      if (*args == 's')
      {
         char told[256];
         if (!(uint32_t)v)
            hle_puts(&o, "(null)");
         else if (text && text((uint32_t)v, told, sizeof(told)))
         {
            hle_put(&o, '"');
            hle_puts(&o, told);
            hle_put(&o, '"');
         }
         else
         {
            hle_puts(&o, "*0x");
            hle_put_number(&o, v, 16);
         }
      }
      else if (*args == 'x')
         hle_put_number(&o, v, 16);
      else if (*args == 'd' && ((v >> (bits - 1)) & 1))
      {
         /* negative */
         hle_put(&o, '-');
         v = ~v + 1;
         hle_put_number(&o, bits == 64 ? v : v & (((uint64_t)1 << bits) - 1), 10);
      }
      else
         hle_put_number(&o, v, 10);
      if (*args)
         args++;
   }
   o.hle_to[o.hle_at] = 0;
   return o.hle_at;
}
