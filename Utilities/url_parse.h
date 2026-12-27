/* The parts of a URL (RFC 1738, RFC 3986): where each is in it. Nothing is
 * copied or allocated.
 *
 * After LUrlParser, https://github.com/corporateshark/LUrlParser: its
 * licence is in url_parse.c. C89. */

#ifndef URL_PARSE_H
#define URL_PARSE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct url_part
{
   const char *url_at;         /* into the URL; never NULL */
   size_t      url_length;     /* 0 when it is not there */
};

struct url_parts
{
   struct url_part url_scheme; /* as it is written: capitals and all */
   struct url_part url_user;
   struct url_part url_password;
   struct url_part url_host;   /* [an IPv6 address] with its brackets */
   struct url_part url_port;
   struct url_part url_path;   /* without its first slash */
   struct url_part url_query;
   struct url_part url_fragment;
};

/* NULL when url was read into parts, or what is wrong with it */
const char *url_parse(struct url_parts *parts, const char *url);

/* The port's number, or otherwise where there is none; -1 when it is not a
 * number from 1 to 65535 */
int url_port_number(const struct url_parts *parts, int otherwise);

/* part to out, ended with a 0: its length and 1 are written. How many. In
 * small letters when lower is not 0 */
size_t url_part_copy(char *out, const struct url_part *part, int lower);

#ifdef __cplusplus
}
#endif

#endif
