#include "util.h"

#include <ctype.h>
#include <string.h>

bool util_starts_with(const char *s, const char *prefix) {
  size_t n = strlen(prefix);
  return strncmp(s, prefix, n) == 0;
}

size_t util_strlcpy(char *dst, const char *src, size_t dst_size) {
  if (dst_size == 0) return 0;
  size_t i = 0;
  for (; i + 1 < dst_size && src[i] != '\0'; i++) {
    dst[i] = src[i];
  }
  dst[i] = '\0';
  return i;
}

static int lower_ascii(int c) { return (c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c; }

bool util_contains_case_insensitive(const char *haystack, const char *needle) {
  if (needle[0] == '\0') return true;
  size_t nlen = strlen(needle);
  for (const char *p = haystack; *p; p++) {
    size_t i = 0;
    while (i < nlen && p[i] && lower_ascii((unsigned char)p[i]) == lower_ascii((unsigned char)needle[i])) {
      i++;
    }
    if (i == nlen) return true;
  }
  return false;
}

bool util_is_safe_path(const char *target) {
  // Only absolute-path targets like "/index.html". Disallow ".." traversal.
  if (target[0] != '/') return false;
  if (strstr(target, "..") != NULL) return false;
  return true;
}

