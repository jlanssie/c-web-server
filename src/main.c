/* C port of rust-web-server, 2026-12-17. See LICENSE (GNU GPL 3.0). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
typedef SOCKET socket_t;
#define CLOSE_SOCKET closesocket
#else
#include <arpa/inet.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
typedef int socket_t;
#define INVALID_SOCKET (-1)
#define SOCKET_ERROR (-1)
#define CLOSE_SOCKET close
#endif

#define MAX_HEADERS (16 * 1024)
#define MAX_BODY (1024 * 1024)
#ifndef SERVER_PORT
#define SERVER_PORT 8080
#endif

typedef enum {
  REQUEST_OK, BAD_REQUEST, METHOD_NOT_ALLOWED, PAYLOAD_TOO_LARGE,
  EXPECTATION_FAILED, HEADERS_TOO_LARGE, UNSUPPORTED_TRANSFER_ENCODING
} RequestError;

typedef struct {
  socket_t socket;
  unsigned char buffer[4096];
  size_t position;
  size_t available;
} Reader;

typedef struct {
  char method[7];
  char path[MAX_HEADERS + 1];
  unsigned char *body;
  size_t body_length;
} Request;

static int read_byte(Reader *reader, unsigned char *byte) {
  if (reader->position == reader->available) {
    int count;
    do {
      count = (int)recv(reader->socket, (char *)reader->buffer, sizeof(reader->buffer), 0);
#ifndef _WIN32
    } while (count < 0 && errno == EINTR);
#else
    } while (0);
#endif
    if (count <= 0) return 0;
    reader->position = 0;
    reader->available = (size_t)count;
  }
  *byte = reader->buffer[reader->position++];
  return 1;
}

/* Rust's String::from_utf8 rejects invalid UTF-8 in each header line. */
static int valid_utf8(const unsigned char *text, size_t length) {
  size_t i = 0;
  while (i < length) {
    unsigned char c = text[i++];
    size_t remaining;
    uint32_t code;
    uint32_t minimum;
    if (c < 0x80) continue;
    if (c >= 0xc2 && c <= 0xdf) {
      remaining = 1; code = c & 0x1f; minimum = 0x80;
    } else if (c >= 0xe0 && c <= 0xef) {
      remaining = 2; code = c & 0x0f; minimum = 0x800;
    } else if (c >= 0xf0 && c <= 0xf4) {
      remaining = 3; code = c & 0x07; minimum = 0x10000;
    } else {
      return 0;
    }
    if (remaining > length - i) return 0;
    while (remaining--) {
      c = text[i++];
      if ((c & 0xc0) != 0x80) return 0;
      code = (code << 6) | (c & 0x3f);
    }
    if (code < minimum || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff)) return 0;
  }
  return 1;
}

static RequestError read_header_line(Reader *reader, unsigned char *line,
                                     size_t *length, size_t *total) {
  unsigned char byte;
  size_t used = 0;
  while (read_byte(reader, &byte)) {
    if (++*total > MAX_HEADERS) return HEADERS_TOO_LARGE;
    line[used++] = byte;
    if (byte == '\n') {
      if (used < 2 || line[used - 2] != '\r') return BAD_REQUEST;
      *length = used - 2;
      return valid_utf8(line, *length) ? REQUEST_OK : BAD_REQUEST;
    }
  }
  return BAD_REQUEST;
}

static int equals(const unsigned char *text, size_t length, const char *expected) {
  return length == strlen(expected) && memcmp(text, expected, length) == 0;
}

static int header_equals(const unsigned char *text, size_t length, const char *expected) {
  size_t i;
  if (length != strlen(expected)) return 0;
  for (i = 0; i < length; i++) {
    unsigned char c = text[i];
    if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + ('a' - 'A'));
    if (c != (unsigned char)expected[i]) return 0;
  }
  return 1;
}

static int is_header_name_byte(unsigned char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') || (c != 0 && strchr("!#$%&'*+-.^_`|~", c) != NULL);
}

static RequestError parse_request_line(const unsigned char *line, size_t length, Request *request) {
  size_t first = 0, second, i, path_length;
  while (first < length && line[first] != ' ') first++;
  if (first == length) return BAD_REQUEST;
  second = first + 1;
  while (second < length && line[second] != ' ') second++;
  if (second == length ||
      (!equals(line + second + 1, length - second - 1, "HTTP/1.0") &&
       !equals(line + second + 1, length - second - 1, "HTTP/1.1"))) return BAD_REQUEST;
  if (!equals(line, first, "GET") && !equals(line, first, "POST") &&
      !equals(line, first, "PUT") && !equals(line, first, "DELETE")) return METHOD_NOT_ALLOWED;
  if (second == first + 1 || line[first + 1] != '/') return BAD_REQUEST;
  for (i = first + 1; i < second; i++) {
    if (line[i] < 0x21 || line[i] > 0x7e) return BAD_REQUEST;
  }
  memcpy(request->method, line, first);
  request->method[first] = '\0';
  path_length = 0;
  while (first + 1 + path_length < second && line[first + 1 + path_length] != '?') path_length++;
  memcpy(request->path, line + first + 1, path_length);
  request->path[path_length] = '\0';
  return REQUEST_OK;
}

static RequestError read_request(Reader *reader, Request *request) {
  unsigned char line[MAX_HEADERS + 1];
  size_t total = 0, length, content_length = 0, i;
  int has_length = 0, transfer_encoding = 0, expectation = 0;
  RequestError error = read_header_line(reader, line, &length, &total);
  if (error != REQUEST_OK) return error;
  error = parse_request_line(line, length, request);
  if (error != REQUEST_OK) return error;
  for (;;) {
    size_t colon = 0, start, end;
    error = read_header_line(reader, line, &length, &total);
    if (error != REQUEST_OK) return error;
    if (length == 0) break;
    while (colon < length && line[colon] != ':') colon++;
    if (colon == 0 || colon == length) return BAD_REQUEST;
    for (i = 0; i < colon; i++) if (!is_header_name_byte(line[i])) return BAD_REQUEST;
    for (i = colon + 1; i < length; i++) {
      if (line[i] != '\t' && (line[i] < 0x20 || line[i] == 0x7f)) return BAD_REQUEST;
    }
    start = colon + 1;
    end = length;
    while (start < end && (line[start] == ' ' || line[start] == '\t')) start++;
    while (end > start && (line[end - 1] == ' ' || line[end - 1] == '\t')) end--;
    if (header_equals(line, colon, "content-length")) {
      if (has_length || start == end) return BAD_REQUEST;
      has_length = 1;
      for (i = start; i < end; i++) {
        unsigned int digit = (unsigned int)(line[i] - '0');
        if (digit > 9 || content_length > (SIZE_MAX - digit) / 10) return BAD_REQUEST;
        content_length = content_length * 10 + digit;
      }
    } else if (header_equals(line, colon, "transfer-encoding")) {
      transfer_encoding = 1;
    } else if (header_equals(line, colon, "expect")) {
      expectation = 1;
    }
  }
  if (transfer_encoding && has_length) return BAD_REQUEST;
  if (transfer_encoding) return UNSUPPORTED_TRANSFER_ENCODING;
  if (expectation) return EXPECTATION_FAILED;
  if (content_length > MAX_BODY) return PAYLOAD_TOO_LARGE;
  request->body_length = content_length;
  request->body = content_length ? (unsigned char *)malloc(content_length) : NULL;
  if (content_length && !request->body) return BAD_REQUEST;
  for (i = 0; i < content_length; i++) {
    if (!read_byte(reader, &request->body[i])) return BAD_REQUEST;
  }
  return REQUEST_OK;
}

static void log_request(const Request *request) {
  static const char hex[] = "0123456789abcdef";
  size_t i, used = 0;
  size_t capacity = strlen(request->method) + strlen(request->path) + 12 + request->body_length * 4;
  char *log = (char *)malloc(capacity);
  if (!log) return;
  used += (size_t)sprintf(log, "%s %s", request->method, request->path);
  if (request->body_length) {
    memcpy(log + used, "\nPayload: ", 10);
    used += 10;
    for (i = 0; i < request->body_length; i++) {
      unsigned char c = request->body[i];
      if (c == '\n' || c == '\r' || c == '\t' || c == '\\' || c == '\'' || c == '"') {
        log[used++] = '\\';
        log[used++] = c == '\n' ? 'n' : c == '\r' ? 'r' : c == '\t' ? 't' : (char)c;
      } else if (c >= 0x20 && c <= 0x7e) {
        log[used++] = (char)c;
      } else {
        log[used++] = '\\'; log[used++] = 'x';
        log[used++] = hex[c >> 4]; log[used++] = hex[c & 15];
      }
    }
  }
  log[used] = '\0';
  printf("%s\n", log);
  fflush(stdout);
  free(log);
}

static int send_all(socket_t socket, const char *data, size_t length) {
  while (length) {
    int count;
    do {
      count = (int)send(socket, data, (int)length, 0);
#ifndef _WIN32
    } while (count < 0 && errno == EINTR);
#else
    } while (0);
#endif
    if (count <= 0) return 0;
    data += count;
    length -= (size_t)count;
  }
  return 1;
}

static void handle_connection(socket_t socket) {
  Reader reader = {0};
  Request request = {0};
  RequestError error;
  const char *status, *body, *extra = "";
  char response[512];
  int length;
#ifdef _WIN32
  DWORD timeout = 10000;
#else
  struct timeval timeout = {10, 0};
#endif
  if (setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout)) == SOCKET_ERROR ||
      setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, (const char *)&timeout, sizeof(timeout)) == SOCKET_ERROR) {
    fprintf(stderr, "Connection error: could not set socket timeout\n");
    return;
  }
  reader.socket = socket;
  error = read_request(&reader, &request);
  switch (error) {
    case REQUEST_OK: log_request(&request); status = "200 OK"; body = "OK\n"; break;
    case METHOD_NOT_ALLOWED:
      status = "405 Method Not Allowed"; body = "Method Not Allowed\n";
      extra = "Allow: GET, POST, PUT, DELETE\r\n"; break;
    case PAYLOAD_TOO_LARGE: status = "413 Payload Too Large"; body = "Payload Too Large\n"; break;
    case EXPECTATION_FAILED: status = "417 Expectation Failed"; body = "Expectation Failed\n"; break;
    case HEADERS_TOO_LARGE:
      status = "431 Request Header Fields Too Large"; body = "Request Header Fields Too Large\n"; break;
    case UNSUPPORTED_TRANSFER_ENCODING:
      status = "501 Not Implemented"; body = "Transfer-Encoding not supported\n"; break;
    default: status = "400 Bad Request"; body = "Bad Request\n"; break;
  }
  free(request.body);
  length = snprintf(response, sizeof(response),
                    "HTTP/1.1 %s\r\nContent-Type: text/plain; charset=utf-8\r\n"
                    "Content-Length: %zu\r\nConnection: close\r\n%s\r\n%s",
                    status, strlen(body), extra, body);
  if (length < 0 || (size_t)length >= sizeof(response) || !send_all(socket, response, (size_t)length)) {
    fprintf(stderr, "Connection error: could not send response\n");
  }
}

#ifdef _WIN32
static unsigned __stdcall connection_thread(void *argument) {
#else
static void *connection_thread(void *argument) {
#endif
  socket_t socket = *(socket_t *)argument;
  free(argument);
  handle_connection(socket);
  CLOSE_SOCKET(socket);
#ifdef _WIN32
  return 0;
#else
  return NULL;
#endif
}

static int start_connection(socket_t socket) {
  socket_t *argument = (socket_t *)malloc(sizeof(*argument));
  if (!argument) return 0;
  *argument = socket;
#ifdef _WIN32
  {
    uintptr_t thread = _beginthreadex(NULL, 0, connection_thread, argument, 0, NULL);
    if (!thread) { free(argument); return 0; }
    CloseHandle((HANDLE)thread);
  }
#else
  {
    pthread_t thread;
    pthread_attr_t attributes;
    int result;
    if (pthread_attr_init(&attributes) != 0) { free(argument); return 0; }
    result = pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    if (result == 0) result = pthread_create(&thread, &attributes, connection_thread, argument);
    pthread_attr_destroy(&attributes);
    if (result != 0) { free(argument); return 0; }
  }
#endif
  return 1;
}

int main(void) {
  socket_t listener;
  struct sockaddr_in address;
  unsigned short port = SERVER_PORT;
#ifdef _WIN32
  WSADATA data;
  _setmode(_fileno(stdout), _O_BINARY);
  if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
    fprintf(stderr, "Could not initialize Winsock\n");
    return 1;
  }
#else
  signal(SIGPIPE, SIG_IGN);
#endif
  listener = socket(AF_INET, SOCK_STREAM, 0);
  if (listener == INVALID_SOCKET) {
    fprintf(stderr, "Could not create listening socket\n");
    return 1;
  }
  memset(&address, 0, sizeof(address));
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(port);
  if (bind(listener, (struct sockaddr *)&address, sizeof(address)) == SOCKET_ERROR ||
      listen(listener, SOMAXCONN) == SOCKET_ERROR) {
    fprintf(stderr, "Could not listen on 127.0.0.1:%u\n", (unsigned int)port);
    CLOSE_SOCKET(listener);
    return 1;
  }
#if SERVER_PORT == 0
  {
#ifdef _WIN32
    int address_length = sizeof(address);
#else
    socklen_t address_length = sizeof(address);
#endif
    if (getsockname(listener, (struct sockaddr *)&address, &address_length) == SOCKET_ERROR) {
      fprintf(stderr, "Could not determine listening port\n");
      CLOSE_SOCKET(listener);
      return 1;
    }
    port = ntohs(address.sin_port);
  }
#endif
  printf("Listening on http://127.0.0.1:%u\n", (unsigned int)port);
  fflush(stdout);
  for (;;) {
    socket_t client = accept(listener, NULL, NULL);
    if (client == INVALID_SOCKET) {
      fprintf(stderr, "Accept error\n");
    } else if (!start_connection(client)) {
      fprintf(stderr, "Could not start connection thread\n");
      CLOSE_SOCKET(client);
    }
  }
}
