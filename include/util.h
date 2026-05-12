#pragma once

#include <stdbool.h>
#include <stddef.h>

bool util_starts_with(const char *s, const char *prefix);
bool util_contains_case_insensitive(const char *haystack, const char *needle);
bool util_is_safe_path(const char *target);
size_t util_strlcpy(char *dst, const char *src, size_t dst_size);

