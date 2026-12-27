/* The parts of a URL (Utilities/url_parse.c): whole ones, ones with only
 * some of it, and what is not one. */

#include "../../../Utilities/url_parse.h"
#include "test_common.h"

static int is(const struct url_part *part, const char *text)
{
   return part->url_length == strlen(text) && !memcmp(part->url_at, text, part->url_length);
}

static int all(const char *url, const char *scheme, const char *user, const char *password,
      const char *host, const char *port, const char *path, const char *query, const char *fragment)
{
   struct url_parts p;
   return !url_parse(&p, url) && is(&p.url_scheme, scheme) && is(&p.url_user, user)
      && is(&p.url_password, password) && is(&p.url_host, host) && is(&p.url_port, port)
      && is(&p.url_path, path) && is(&p.url_query, query) && is(&p.url_fragment, fragment);
}

static int port_of(const char *url)
{
   struct url_parts p;
   return url_parse(&p, url) ? -2 : url_port_number(&p, 80);
}

int main(void)
{
   struct url_parts p;
   char out[32];

   TEST_CHECK(all("http://host", "http", "", "", "host", "", "", "", ""));
   TEST_CHECK(all("http://host/", "http", "", "", "host", "", "", "", ""));
   TEST_CHECK(all("HTTPS://me:secret@a.b.c:8080/dir/file.xml?x=1&y=/?#top#2",
            "HTTPS", "me", "secret", "a.b.c", "8080", "dir/file.xml", "x=1&y=/?", "top#2"));
   TEST_CHECK(all("ftp://me@host/a", "ftp", "me", "", "host", "", "a", "", ""));
   TEST_CHECK(all("http://host/a@b:c", "http", "", "", "host", "", "a@b:c", "", ""));
   TEST_CHECK(all("http://[::1]:81/a#b?c", "http", "", "", "[::1]", "81", "a", "", "b?c"));
   TEST_CHECK(all("http://", "http", "", "", "", "", "", "", ""));

   TEST_CHECK(url_parse(&p, "") && url_parse(&p, "host/path") && url_parse(&p, "ht tp://host"));
   TEST_CHECK(url_parse(&p, "http:") && url_parse(&p, "http:/") && url_parse(&p, "http:/host"));
   TEST_CHECK(url_parse(&p, "http://[::1]x") != NULL);

   TEST_CHECK(port_of("http://h") == 80 && port_of("http://h:/") == 80);
   TEST_CHECK(port_of("http://h:1") == 1 && port_of("http://h:65535/") == 65535);
   TEST_CHECK(port_of("http://h:0") == -1 && port_of("http://h:65536") == -1);
   TEST_CHECK(port_of("http://h:port") == -1 && port_of("http://h:99999999999999") == -1);

   TEST_CHECK(!url_parse(&p, "HtTp+x://Host/A"));
   TEST_CHECK(url_part_copy(out, &p.url_scheme, 1) == 7 && !strcmp(out, "http+x"));
   TEST_CHECK(url_part_copy(out, &p.url_host, 0) == 5 && !strcmp(out, "Host"));
   TEST_CHECK(url_part_copy(out, &p.url_query, 0) == 1 && !out[0]);

   if (test_failures)
      return 1;
   printf("PASS: test_url_parse\n");
   return 0;
}
