#include "http.h"
#include "util.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static bool is_token_char(int c) {
  return isalnum(c) || c == '_' || c == '-' || c == '.';
}

static const char *skip_spaces(const char *p, const char *end) {
  while (p < end && (*p == ' ' || *p == '\t')) p++;
  return p;
}

static const char *scan_until_space(const char *p, const char *end) {
  while (p < end && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
  return p;
}

static bool copy_slice(char *dst, size_t cap, const char *a, const char *b) {
  size_t n = (size_t)(b - a);
  if (n + 1 > cap) return false;
  memcpy(dst, a, n);
  dst[n] = '\0';
  return true;
}

bool http_parse_request(const char *buf, size_t len, http_request_t *req) {
  if (len < 4) return false;

  const char *p = buf;
  const char *end = buf + len;

  // Request line: METHOD SP TARGET SP VERSION CRLF
  const char *line_end = (const char *)memchr(p, '\n', (size_t)(end - p));
  if (!line_end) return false;
  const char *line_end2 = line_end;
  if (line_end2 > p && line_end2[-1] == '\r') line_end2--;

  const char *a = p;
  const char *b = scan_until_space(a, line_end2);
  if (b == a) return false;
  if (!copy_slice(req->method, sizeof req->method, a, b)) return false;

  p = skip_spaces(b, line_end2);
  a = p;
  b = scan_until_space(a, line_end2);
  if (b == a) return false;
  if (!copy_slice(req->target, sizeof req->target, a, b)) return false;

  p = skip_spaces(b, line_end2);
  a = p;
  b = line_end2;
  if (b == a) return false;
  if (!copy_slice(req->version, sizeof req->version, a, b)) return false;

  // Basic validation.
  for (size_t i = 0; req->method[i] != '\0'; i++) {
    if (!is_token_char((unsigned char)req->method[i])) return false;
  }
  if (!util_is_safe_path(req->target)) return false;
  if (!(strcmp(req->version, "HTTP/1.1") == 0 || strcmp(req->version, "HTTP/1.0") == 0)) return false;

  req->connection_close = (strcmp(req->version, "HTTP/1.0") == 0);

  // Headers. We only care about "Connection".
  // Find end of headers (\r\n\r\n).
  const char *headers_end = NULL;
  for (const char *q = buf; q + 3 < end; q++) {
    if (q[0] == '\r' && q[1] == '\n' && q[2] == '\r' && q[3] == '\n') {
      headers_end = q + 4;
      break;
    }
  }
  if (!headers_end) return false;

  const char *h = line_end + 1;
  while (h < headers_end) {
    const char *nl = (const char *)memchr(h, '\n', (size_t)(headers_end - h));
    if (!nl) break;
    const char *nl2 = nl;
    if (nl2 > h && nl2[-1] == '\r') nl2--;
    if (nl2 == h) break; // empty line

    const char *colon = (const char *)memchr(h, ':', (size_t)(nl2 - h));
    if (colon) {
      // Very small/forgiving: if line contains "connection" and "close", treat as close.
      // (Good enough for a starter server.)
      char line[1024];
      if (copy_slice(line, sizeof line, h, nl2)) {
        if (util_contains_case_insensitive(line, "connection") &&
            util_contains_case_insensitive(line, "close")) {
          req->connection_close = true;
        }
        if (util_contains_case_insensitive(line, "connection") &&
            util_contains_case_insensitive(line, "keep-alive")) {
          req->connection_close = false;
        }
      }
    }
    h = nl + 1;
  }

  return true;
}

size_t http_build_response_headers(char *out, size_t out_cap, int status,
                                   const char *reason, const char *content_type,
                                   size_t content_length, bool keep_alive) {
  const char *conn = keep_alive ? "keep-alive" : "close";
  int n = snprintf(out, out_cap,
                   "HTTP/1.1 %d %s\r\n"
                   "Server: c-05-2026\r\n"
                   "Connection: %s\r\n"
                   "Content-Length: %zu\r\n"
                   "Content-Type: %s\r\n"
                   "\r\n",
                   status, reason, conn, content_length,
                   (content_type && content_type[0]) ? content_type : "application/octet-stream");
  if (n <= 0) return 0;
  if ((size_t)n >= out_cap) return 0;
  return (size_t)n;
}

const char *http_guess_content_type(const char *path) {
  const char *dot = strrchr(path, '.');
  if (!dot) return "application/octet-stream";
  if (strcmp(dot, ".html") == 0) return "text/html; charset=utf-8";
  if (strcmp(dot, ".htm") == 0) return "text/html; charset=utf-8";
  if (strcmp(dot, ".txt") == 0) return "text/plain; charset=utf-8";
  if (strcmp(dot, ".css") == 0) return "text/css; charset=utf-8";
  if (strcmp(dot, ".js") == 0) return "application/javascript; charset=utf-8";
  if (strcmp(dot, ".json") == 0) return "application/json; charset=utf-8";
  if (strcmp(dot, ".png") == 0) return "image/png";
  if (strcmp(dot, ".jpg") == 0 || strcmp(dot, ".jpeg") == 0) return "image/jpeg";
  if (strcmp(dot, ".gif") == 0) return "image/gif";
  return "application/octet-stream";
}

