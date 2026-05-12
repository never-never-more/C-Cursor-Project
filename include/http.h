#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef struct {
  char method[8];
  char target[1024];
  char version[16];
  bool connection_close;
} http_request_t;

// Parses an HTTP/1.x request header block (terminated by \r\n\r\n).
// Returns true on success; fills out req.
bool http_parse_request(const char *buf, size_t len, http_request_t *req);

// Creates a basic HTTP response header into out. Returns bytes written or 0 on error.
size_t http_build_response_headers(char *out, size_t out_cap, int status,
                                   const char *reason, const char *content_type,
                                   size_t content_length, bool keep_alive);

const char *http_guess_content_type(const char *path);

