#include "server.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

static unsigned short parse_port(const char *s) {
  char *end = NULL;
  errno = 0;
  long v = strtol(s, &end, 10);
  if (errno != 0 || end == s || *end != '\0' || v < 1 || v > 65535) {
    return 0;
  }
  return (unsigned short)v;
}

int main(int argc, char **argv) {
  unsigned short port = 8080;
  const char *doc_root = "www";

  if (argc >= 2) {
    port = parse_port(argv[1]);
    if (port == 0) {
      fprintf(stderr, "Usage: %s [port] [doc_root]\n", argv[0]);
      return 2;
    }
  }
  if (argc >= 3) {
    doc_root = argv[2];
  }

  return server_run(port, doc_root);
}

