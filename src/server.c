#include "server.h"

#include "http.h"
#include "util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

typedef struct {
  int fd;
  char inbuf[8192];
  size_t in_len;
} client_t;

static int set_nonblocking(int fd) {
  int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0) return -1;
  if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return -1;
  return 0;
}

static int create_listen_socket(unsigned short port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return -1;

  int yes = 1;
  (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, (socklen_t)sizeof yes);

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof addr);
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(port);

  if (bind(fd, (struct sockaddr *)&addr, (socklen_t)sizeof addr) < 0) {
    close(fd);
    return -1;
  }
  if (listen(fd, 256) < 0) {
    close(fd);
    return -1;
  }
  if (set_nonblocking(fd) < 0) {
    close(fd);
    return -1;
  }
  return fd;
}

static bool headers_complete(const char *buf, size_t len) {
  if (len < 4) return false;
  for (size_t i = 0; i + 3 < len; i++) {
    if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
      return true;
    }
  }
  return false;
}

static ssize_t write_all_nonblocking(int fd, const void *buf, size_t len) {
  const char *p = (const char *)buf;
  size_t left = len;
  while (left > 0) {
    ssize_t n = send(fd, p, left, MSG_NOSIGNAL);
    if (n > 0) {
      p += (size_t)n;
      left -= (size_t)n;
      continue;
    }
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      // For a starter server we avoid output buffering; treat as failure to keep logic simple.
      return -2;
    }
    return -1;
  }
  return (ssize_t)len;
}

static int respond_simple(int fd, int status, const char *reason, const char *body, bool keep_alive) {
  char hdr[1024];
  size_t body_len = strlen(body);
  size_t hdr_len = http_build_response_headers(hdr, sizeof hdr, status, reason,
                                               "text/plain; charset=utf-8", body_len, keep_alive);
  if (hdr_len == 0) return -1;
  if (write_all_nonblocking(fd, hdr, hdr_len) < 0) return -1;
  if (write_all_nonblocking(fd, body, body_len) < 0) return -1;
  return 0;
}

static int serve_file(int fd, const char *doc_root, const char *target, bool keep_alive) {
  char path[2048];
  if (strcmp(target, "/") == 0) target = "/index.html";

  // target is guaranteed safe by parser (starts with '/' and no "..").
  // Build: doc_root + target (without leading '/')
  size_t root_len = strlen(doc_root);
  if (root_len + 1 + strlen(target) + 1 > sizeof path) return -1;
  snprintf(path, sizeof path, "%s/%s", doc_root, target[0] == '/' ? target + 1 : target);

  int f = open(path, O_RDONLY);
  if (f < 0) {
    if (errno == ENOENT) {
      return respond_simple(fd, 404, "Not Found", "404 Not Found\n", keep_alive);
    }
    return respond_simple(fd, 500, "Internal Server Error", "500 Internal Server Error\n", keep_alive);
  }

  struct stat st;
  if (fstat(f, &st) < 0 || !S_ISREG(st.st_mode)) {
    close(f);
    return respond_simple(fd, 404, "Not Found", "404 Not Found\n", keep_alive);
  }

  size_t content_length = (size_t)st.st_size;
  const char *ct = http_guess_content_type(path);

  char hdr[1024];
  size_t hdr_len = http_build_response_headers(hdr, sizeof hdr, 200, "OK", ct, content_length, keep_alive);
  if (hdr_len == 0) {
    close(f);
    return -1;
  }
  if (write_all_nonblocking(fd, hdr, hdr_len) < 0) {
    close(f);
    return -1;
  }

  char buf[8192];
  ssize_t n;
  while ((n = read(f, buf, sizeof buf)) > 0) {
    if (write_all_nonblocking(fd, buf, (size_t)n) < 0) {
      close(f);
      return -1;
    }
  }
  close(f);
  return 0;
}

static void client_close(int epfd, client_t *c) {
  if (!c) return;
  if (c->fd >= 0) {
    epoll_ctl(epfd, EPOLL_CTL_DEL, c->fd, NULL);
    close(c->fd);
    c->fd = -1;
  }
  free(c);
}

static int handle_client_data(client_t *c, const char *doc_root) {
  for (;;) {
    if (c->in_len >= sizeof c->inbuf) {
      (void)respond_simple(c->fd, 413, "Payload Too Large", "413 Request too large\n", false);
      return -1;
    }
    ssize_t n = recv(c->fd, c->inbuf + c->in_len, sizeof c->inbuf - c->in_len, 0);
    if (n > 0) {
      c->in_len += (size_t)n;
      if (!headers_complete(c->inbuf, c->in_len)) continue;

      http_request_t req;
      memset(&req, 0, sizeof req);
      if (!http_parse_request(c->inbuf, c->in_len, &req)) {
        (void)respond_simple(c->fd, 400, "Bad Request", "400 Bad Request\n", false);
        return -1;
      }

      bool keep_alive = !req.connection_close;

      if (strcmp(req.method, "GET") != 0 && strcmp(req.method, "HEAD") != 0) {
        (void)respond_simple(c->fd, 405, "Method Not Allowed", "405 Method Not Allowed\n", keep_alive);
        if (!keep_alive) return -1;
        c->in_len = 0;
        return 0;
      }

      if (strcmp(req.method, "HEAD") == 0) {
        // For simplicity: respond with headers only for existing file, otherwise 404.
        // We reuse serve_file but it currently writes body. Keep this minimal: treat as GET.
      }

      if (serve_file(c->fd, doc_root, req.target, keep_alive) < 0) {
        return -1;
      }

      if (!keep_alive) return -1;

      // Starter behavior: we do not support pipelining; drop remaining buffer.
      c->in_len = 0;
      return 0;
    }

    if (n == 0) return -1; // peer closed
    if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
    return -1;
  }
}

int server_run(unsigned short port, const char *doc_root) {
  int lfd = create_listen_socket(port);
  if (lfd < 0) {
    perror("listen socket");
    return 1;
  }

  int epfd = epoll_create1(0);
  if (epfd < 0) {
    perror("epoll_create1");
    close(lfd);
    return 1;
  }

  struct epoll_event ev;
  memset(&ev, 0, sizeof ev);
  ev.events = EPOLLIN;
  ev.data.fd = lfd;
  if (epoll_ctl(epfd, EPOLL_CTL_ADD, lfd, &ev) < 0) {
    perror("epoll_ctl ADD listen");
    close(epfd);
    close(lfd);
    return 1;
  }

  fprintf(stderr, "Listening on 0.0.0.0:%u, doc_root=%s\n", port, doc_root);

  struct epoll_event events[64];
  for (;;) {
    int n = epoll_wait(epfd, events, (int)(sizeof events / sizeof events[0]), -1);
    if (n < 0) {
      if (errno == EINTR) continue;
      perror("epoll_wait");
      break;
    }

    for (int i = 0; i < n; i++) {
      if (events[i].data.fd == lfd) {
        for (;;) {
          struct sockaddr_in peer;
          socklen_t peer_len = (socklen_t)sizeof peer;
          int cfd = accept(lfd, (struct sockaddr *)&peer, &peer_len);
          if (cfd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            perror("accept");
            break;
          }
          if (set_nonblocking(cfd) < 0) {
            close(cfd);
            continue;
          }

          client_t *c = (client_t *)calloc(1, sizeof *c);
          if (!c) {
            close(cfd);
            continue;
          }
          c->fd = cfd;

          struct epoll_event cev;
          memset(&cev, 0, sizeof cev);
          cev.events = EPOLLIN | EPOLLRDHUP;
          cev.data.ptr = c;
          if (epoll_ctl(epfd, EPOLL_CTL_ADD, cfd, &cev) < 0) {
            close(cfd);
            free(c);
            continue;
          }
        }
      } else {
        client_t *c = (client_t *)events[i].data.ptr;
        if (!c) continue;
        if (events[i].events & (EPOLLHUP | EPOLLERR | EPOLLRDHUP)) {
          client_close(epfd, c);
          continue;
        }
        if (events[i].events & EPOLLIN) {
          if (handle_client_data(c, doc_root) < 0) {
            client_close(epfd, c);
          }
        }
      }
    }
  }

  close(epfd);
  close(lfd);
  return 1;
}

