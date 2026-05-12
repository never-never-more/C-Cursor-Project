/*
 * Учебный HTTP-сервер (самый простой вариант).
 *
 * Что здесь происходит, по шагам:
 *  1. Создаём прослушивающий сокет на порту (bind + listen).
 *  2. В цикле ждём подключение клиента (accept) — блокируемся, пока никто не подключился.
 *  3. Читаем байты запроса, пока не придёт конец блока заголовков: "\r\n\r\n".
 *  4. Разбираем первую строку и заголовки (http_parse_request в http.c).
 *  5. Если это GET по безопасному пути — открываем файл из doc_root и шлём ответ.
 *  6. Закрываем сокет клиента. Следующий клиент ждёт своей очереди.
 *
 * Ограничения (нарочно, для ясности):
 *  - блокирующий ввод/вывод: одновременно обслуживается только один клиент;
 *  - одно соединение = один запрос, затем закрываем (без keep-alive);
 *  - поддерживается только GET (не HEAD/POST).
 */
#include "server.h"

#include "http.h"
#include "util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>

static int create_listen_socket(unsigned short port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return -1;
  }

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
  if (listen(fd, 16) < 0) {
    close(fd);
    return -1;
  }
  return fd;
}

static bool headers_complete(const char *buf, size_t len) {
  if (len < 4) {
    return false;
  }
  for (size_t i = 0; i + 3 < len; i++) {
    if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
      return true;
    }
  }
  return false;
}

/* Отправить все байты подряд (блокирующий send в цикле). */
static int write_all(int fd, const void *buf, size_t len) {
  const char *p = (const char *)buf;
  size_t left = len;
  while (left > 0) {
    ssize_t n = send(fd, p, left, MSG_NOSIGNAL);
    if (n <= 0) {
      return -1;
    }
    p += (size_t)n;
    left -= (size_t)n;
  }
  return 0;
}

/* Читаем заголовки запроса до "\r\n\r\n" или пока буфер не переполнится. */
static bool read_until_headers_complete(int fd, char *buf, size_t cap, size_t *out_len) {
  size_t len = 0;
  for (;;) {
    if (len >= cap) {
      return false;
    }
    ssize_t n = recv(fd, buf + len, cap - len, 0);
    if (n > 0) {
      len += (size_t)n;
      if (headers_complete(buf, len)) {
        *out_len = len;
        return true;
      }
      continue;
    }
    if (n == 0) {
      /* Клиент закрыл соединение до полного заголовка. */
      return false;
    }
    /* Ошибка recv; EINTR — повторим. */
    if (errno == EINTR) {
      continue;
    }
    return false;
  }
}

static int respond_simple(int fd, int status, const char *reason, const char *body) {
  const bool keep_alive = false;
  char hdr[1024];
  size_t body_len = strlen(body);
  size_t hdr_len = http_build_response_headers(hdr, sizeof hdr, status, reason,
                                               "text/plain; charset=utf-8", body_len, keep_alive);
  if (hdr_len == 0) {
    return -1;
  }
  if (write_all(fd, hdr, hdr_len) < 0) {
    return -1;
  }
  if (write_all(fd, body, body_len) < 0) {
    return -1;
  }
  return 0;
}

static int serve_file(int fd, const char *doc_root, const char *target) {
  const bool keep_alive = false;
  char path[2048];
  if (strcmp(target, "/") == 0) {
    target = "/index.html";
  }

  size_t root_len = strlen(doc_root);
  if (root_len + 1 + strlen(target) + 1 > sizeof path) {
    return -1;
  }
  snprintf(path, sizeof path, "%s/%s", doc_root, target[0] == '/' ? target + 1 : target);

  int f = open(path, O_RDONLY);
  if (f < 0) {
    if (errno == ENOENT) {
      return respond_simple(fd, 404, "Not Found", "404 Not Found\n");
    }
    return respond_simple(fd, 500, "Internal Server Error", "500 Internal Server Error\n");
  }

  struct stat st;
  if (fstat(f, &st) < 0 || !S_ISREG(st.st_mode)) {
    close(f);
    return respond_simple(fd, 404, "Not Found", "404 Not Found\n");
  }

  size_t content_length = (size_t)st.st_size;
  const char *ct = http_guess_content_type(path);

  char hdr[1024];
  size_t hdr_len = http_build_response_headers(hdr, sizeof hdr, 200, "OK", ct, content_length, keep_alive);
  if (hdr_len == 0) {
    close(f);
    return -1;
  }
  if (write_all(fd, hdr, hdr_len) < 0) {
    close(f);
    return -1;
  }

  char filebuf[8192];
  ssize_t nread;
  while ((nread = read(f, filebuf, sizeof filebuf)) > 0) {
    if (write_all(fd, filebuf, (size_t)nread) < 0) {
      close(f);
      return -1;
    }
  }
  close(f);
  if (nread < 0) {
    return -1;
  }
  return 0;
}

int server_run(unsigned short port, const char *doc_root) {
  int lfd = create_listen_socket(port);
  if (lfd < 0) {
    perror("listen socket");
    return 1;
  }

  fprintf(stderr,
          "Listening on 0.0.0.0:%u, doc_root=%s\n"
          "(простая модель: блокирующий accept, один клиент, один GET, затем disconnect)\n",
          port, doc_root);

  for (;;) {
    struct sockaddr_in peer;
    socklen_t peer_len = (socklen_t)sizeof peer;
    int cfd = accept(lfd, (struct sockaddr *)&peer, &peer_len);
    if (cfd < 0) {
      if (errno == EINTR) {
        continue;
      }
      perror("accept");
      break;
    }

    char inbuf[8192];
    size_t in_len = 0;
    if (!read_until_headers_complete(cfd, inbuf, sizeof inbuf, &in_len)) {
      (void)respond_simple(cfd, 400, "Bad Request", "400 Bad Request\n");
      close(cfd);
      continue;
    }

    http_request_t req;
    memset(&req, 0, sizeof req);
    if (!http_parse_request(inbuf, in_len, &req)) {
      (void)respond_simple(cfd, 400, "Bad Request", "400 Bad Request\n");
      close(cfd);
      continue;
    }

    if (strcmp(req.method, "GET") != 0) {
      (void)respond_simple(cfd, 405, "Method Not Allowed", "405 Method Not Allowed\n");
      close(cfd);
      continue;
    }

    (void)serve_file(cfd, doc_root, req.target);

    close(cfd);
  }

  close(lfd);
  return 1;
}
