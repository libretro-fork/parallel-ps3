/* Every Direct3D bytecode container found in the files given, as DXIL: for
 * each, in order, <out>/<n>.dxil (the container) and <out>/<n>.bc (its
 * bitcode by itself, for llvm-dis). For shader_runner_dxil_cpu.py.
 *
 *   dxil_bitcode <out directory> <file...> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rslc_share.h"
int main(int argc, char **argv)
{
   int a, n = 0, bad = 0, skipped = 0;
   for (a = 2; a < argc; a++)
   {
      FILE *f = fopen(argv[a], "rb"); unsigned char *d; long len, i;
      if (!f) continue;
      fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
      d = malloc(len + 4); fread(d, 1, len, f); fclose(f);
      for (i = 0; i + 32 <= len; i++)
      {
         unsigned size; struct rslc_opts o; struct rslc_ctx *c; struct rslc_pbuf out; char err[256]; unsigned char *copy;
         if (memcmp(d + i, "DXBC", 4)) continue;
         size = d[i+24] | (d[i+25] << 8) | (d[i+26] << 16) | ((unsigned)d[i+27] << 24);
         if (size < 32 || i + size > len) continue;
         copy = malloc(size); memcpy(copy, d + i, size);
         memset(&o, 0, sizeof(o)); o.dst = RSLC_DST_DXIL; o.err = err; o.err_cap = sizeof(err); err[0] = 0;
         c = malloc(sizeof(*c));
         if (!rslc_ctx_init(c, &o, RSLC_STAGE_FRAGMENT)) { free(c); free(copy); continue; }
         memset(&out, 0, sizeof(out)); rslc_pbuf_init(c, &out, 0, 4096);
         if (rslc_dxil_from_dxbc(c, copy, size, &out))
         {
            char nm[600]; size_t k; FILE *g;
            for (k = 0; k + 4 <= out.len; k += 4) if (!memcmp(out.data + k, "BC\xC0\xDE", 4)) break;
            sprintf(nm, "%s/%04d.bc", argv[1], n); g = fopen(nm, "wb"); fwrite(out.data + k, 1, out.len - k, g); fclose(g);
            sprintf(nm, "%s/%04d.dxil", argv[1], n); g = fopen(nm, "wb"); fwrite(out.data, 1, out.len, g); fclose(g);
            n++;
         }
         else if (strstr(err, "only, so far")) skipped++;
         else { bad++; fprintf(stderr, "%s@%ld: %s\n", argv[a], i, err); }
         rslc_pbuf_free(c, &out); rslc_ctx_close(c); free(c); free(copy);
         i += size - 1;
      }
      free(d);
   }
   printf("%d converted, %d refused, %d other stages\n", n, bad, skipped);
   return 0;
}
