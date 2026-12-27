/* The parts of a URL: see url_parse.h. C89.
 *
 * After LUrlParser, a lightweight URL & URI parser (RFC 1738, RFC 3986)
 * https://github.com/corporateshark/LUrlParser
 *
 * The MIT License (MIT)
 *
 * Copyright (C) 2015 Sergey Kosarevsky (sk@linderdaum.com)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include <string.h>

#include "url_parse.h"

static void url_set(struct url_part *part, const char *from, const char *to)
{
   part->url_at     = from;
   part->url_length = (size_t)(to - from);
}

/* The first of any of stops in at, or its end */
static const char *url_until(const char *at, const char *stops)
{
   return at + strcspn(at, stops);
}

const char *url_parse(struct url_parts *parts, const char *url)
{
   const char *at = url;
   const char *to = strchr(url, ':');
   const char *c;

   url_set(&parts->url_scheme,   url, url);
   url_set(&parts->url_user,     url, url);
   url_set(&parts->url_password, url, url);
   url_set(&parts->url_host,     url, url);
   url_set(&parts->url_port,     url, url);
   url_set(&parts->url_path,     url, url);
   url_set(&parts->url_query,    url, url);
   url_set(&parts->url_fragment, url, url);

   /* scheme://user:password@host:port/path?query#fragment */
   if (!to)
      return "the URL has invalid characters";
   for (c = at; c < to; c++)
      if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z')
               || *c == '+' || *c == '-' || *c == '.'))
         return "the URL has an invalid scheme";
   url_set(&parts->url_scheme, at, to);
   at = to + 1;

   if (at[0] != '/' || at[1] != '/')
      return "the URL did not contain a double slash";
   at += 2;

   if (*url_until(at, "@/") == '@')
   {
      to = url_until(at, ":@");
      url_set(&parts->url_user, at, to);
      if (*to == ':')
      {
         at = to + 1;
         to = url_until(at, "@");
         url_set(&parts->url_password, at, to);
      }
      at = to + 1;
   }

   if (*at == '[')
   {
      to = url_until(at, "]");
      if (*to)
         to++;
   }
   else
      to = url_until(at, ":/");
   url_set(&parts->url_host, at, to);
   at = to;

   if (*at == ':')
   {
      at++;
      to = url_until(at, "/");
      url_set(&parts->url_port, at, to);
      at = to;
   }

   if (!*at)
      return NULL;
   if (*at != '/')
      return "the URL did not contain a slash";
   at++;

   to = url_until(at, "?#");
   url_set(&parts->url_path, at, to);
   at = to;
   if (*at == '?')
   {
      at++;
      to = url_until(at, "#");
      url_set(&parts->url_query, at, to);
      at = to;
   }
   if (*at == '#')
   {
      at++;
      url_set(&parts->url_fragment, at, at + strlen(at));
   }
   return NULL;
}

int url_port_number(const struct url_parts *parts, int otherwise)
{
   const struct url_part *port = &parts->url_port;
   int    number = 0;
   size_t i;

   if (!port->url_length)
      return otherwise;
   for (i = 0; i < port->url_length; i++)
   {
      if (port->url_at[i] < '0' || port->url_at[i] > '9')
         return -1;
      number = number * 10 + (port->url_at[i] - '0');
      if (number > 65535)
         return -1;
   }
   return number ? number : -1;
}

size_t url_part_copy(char *out, const struct url_part *part, int lower)
{
   size_t i;

   memcpy(out, part->url_at, part->url_length);
   out[part->url_length] = 0;
   if (lower)
      for (i = 0; i < part->url_length; i++)
         if (out[i] >= 'A' && out[i] <= 'Z')
            out[i] = (char)(out[i] - 'A' + 'a');
   return part->url_length + 1;
}
