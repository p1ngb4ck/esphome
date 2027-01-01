#include "webdav_server.h"

#if defined(USE_WEBSERVER_FILE_API) && defined(USE_ESP_IDF)

#include "esphome/core/log.h"
#include "esphome/components/storage/storage_worker.h"

#include <algorithm>
#include <cctype>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>
#include <vector>

namespace esphome::webdav_server {

static const char *const TAG = "webdav";
static const http_method METHODS[] = {HTTP_HEAD,      HTTP_PUT,  HTTP_DELETE, HTTP_PROPFIND, HTTP_PROPPATCH,
                                      HTTP_MKCOL,     HTTP_MOVE, HTTP_COPY,   HTTP_LOCK,     HTTP_UNLOCK};

using StorageError = storage::StorageError;
using Entries = std::vector<storage::FileStat, RAMAllocator<storage::FileStat>>;

void WebDavHandler::setup() {
  if (this->base_ == nullptr || this->api_ == nullptr || this->base_->get_server() == nullptr) {
    ESP_LOGE(TAG, "No web server");
    this->mark_failed();
    return;
  }
  for (http_method method : METHODS)
    this->base_->get_server()->add_method(method);
  this->methods_added_ = true;
  this->base_->add_handler(this);
}

bool WebDavHandler::teardown() {
  if (this->base_ == nullptr)
    return true;
  this->base_->remove_handler(this);
  if (package_stopping && this->base_->handler_busy(this))
    return false;
  if (this->methods_added_ && this->base_->get_server() != nullptr) {
    for (http_method method : METHODS)
      this->base_->get_server()->remove_method(method);
    this->methods_added_ = false;
  }
  return true;
}

void WebDavHandler::dump_config() { ESP_LOGCONFIG(TAG, "WebDAV:\n  URL: %s\n  Root: %s", this->prefix_, this->root_); }

bool WebDavHandler::canHandle(AsyncWebServerRequest *request) const {
  char url[AsyncWebServerRequest::URL_BUF_SIZE];
  const StringRef path = request->url_to(url);
  const size_t len = std::strlen(this->prefix_);
  return path.size() >= len && std::strncmp(path.c_str(), this->prefix_, len) == 0 &&
         (path.size() == len || path.c_str()[len] == '/');
}

void WebDavHandler::status_(AsyncWebServerRequest *request, int code, const char *status) {
  (void) code;
  httpd_req_t *req = *request;
  httpd_resp_set_status(req, status);
  httpd_resp_send(req, nullptr, 0);
}

static const char *status_text(StorageError err) {
  switch (err) {
    case StorageError::STORAGE_ERROR_OK:
      return "200 OK";
    case StorageError::STORAGE_ERROR_NOT_FOUND:
      return "404 Not Found";
    case StorageError::STORAGE_ERROR_NOT_READY:
      return "503 Service Unavailable";
    case StorageError::STORAGE_ERROR_PERMISSION_DENIED:
      return "403 Forbidden";
    case StorageError::STORAGE_ERROR_ALREADY_EXISTS:
      return "412 Precondition Failed";
    case StorageError::STORAGE_ERROR_NOT_EMPTY:
      return "409 Conflict";
    case StorageError::STORAGE_ERROR_INVALID_ARGS:
      return "400 Bad Request";
    default:
      return "500 Internal Server Error";
  }
}

bool WebDavHandler::to_vfs_(const Session &session, const char *url, char *out) const {
  const size_t prefix_len = std::strlen(this->prefix_);
  const char *rel = url + prefix_len;
  char norm[PATH_LEN];
  size_t n = 0;
  norm[0] = '\0';
  while (*rel != '\0') {
    while (*rel == '/')
      rel++;
    if (*rel == '\0')
      break;
    const char *end = std::strchr(rel, '/');
    const size_t seg = end != nullptr ? static_cast<size_t>(end - rel) : std::strlen(rel);
    if ((seg == 1 && rel[0] == '.') || (seg == 2 && rel[0] == '.' && rel[1] == '.'))
      return false;
    if (n + 1 + seg >= sizeof(norm))
      return false;
    norm[n++] = '/';
    std::memcpy(norm + n, rel, seg);
    n += seg;
    norm[n] = '\0';
    rel += seg;
  }
  const char *root = std::strcmp(session.root, "/") == 0 ? "" : session.root;
  const int w = snprintf(out, PATH_LEN, "%s%s", root, n > 0 ? norm : (root[0] != '\0' ? "" : "/"));
  return w > 0 && w < static_cast<int>(PATH_LEN);
}

storage::StorageError WebDavHandler::stat_(const char *path, storage::FileStat *st) {
  return this->api_->worker_await_([this, path, st](storage::CompletionCallback cb) {
    const char *rel = nullptr;
    storage::PathStorage *ps = this->api_->resolve_(path, &rel);
    if (ps == nullptr)
      return StorageError::STORAGE_ERROR_NOT_FOUND;
    return storage::global_storage_worker->async_stat(ps, rel, st, std::move(cb));
  });
}

void WebDavHandler::handleRequest(AsyncWebServerRequest *request) {
  const http_method method = request->method();
  if (method == HTTP_OPTIONS) {
    this->options_(request);
    return;
  }
  void *mem = RAMAllocator<Scratch>(RAMAllocator<Scratch>::ALLOC_EXTERNAL).allocate(1);
  void *session_mem = RAMAllocator<Session>(RAMAllocator<Session>::ALLOC_EXTERNAL).allocate(1);
  if (mem == nullptr || session_mem == nullptr) {
    if (mem != nullptr)
      RAMAllocator<Scratch>(RAMAllocator<Scratch>::ALLOC_EXTERNAL).deallocate(static_cast<Scratch *>(mem), 1);
    if (session_mem != nullptr)
      RAMAllocator<Session>(RAMAllocator<Session>::ALLOC_EXTERNAL).deallocate(static_cast<Session *>(session_mem), 1);
    this->status_(request, 503, "503 Service Unavailable");
    return;
  }
  auto *s = new (mem) Scratch();
  auto *session = new (session_mem) Session();
  snprintf(session->root, sizeof(session->root), "%s", this->root_);
  session->write = true;
  request->url_to(std::span<char, AsyncWebServerRequest::URL_BUF_SIZE>(s->url, sizeof(s->url)));
  if (!this->to_vfs_(*session, s->url, s->path)) {
    this->status_(request, 400, "400 Bad Request");
  } else {
    switch (method) {
      case HTTP_PROPFIND:
        this->propfind_(request, *session, *s);
        break;
      case HTTP_GET:
        this->get_(request, *s, false);
        break;
      case HTTP_HEAD:
        this->get_(request, *s, true);
        break;
      case HTTP_PUT:
        this->put_(request, *s);
        break;
      case HTTP_DELETE:
        this->remove_(request, *s);
        break;
      case HTTP_MKCOL:
        this->mkcol_(request, *s);
        break;
      case HTTP_MOVE:
        this->copy_move_(request, *session, *s, true);
        break;
      case HTTP_COPY:
        this->copy_move_(request, *session, *s, false);
        break;
      case HTTP_LOCK:
        this->lock_(request, *s);
        break;
      case HTTP_UNLOCK:
        this->status_(request, 204, "204 No Content");
        break;
      case HTTP_PROPPATCH:
        this->proppatch_(request, *s);
        break;
      default:
        this->status_(request, 405, "405 Method Not Allowed");
        break;
    }
  }
  s->~Scratch();
  session->~Session();
  RAMAllocator<Scratch>(RAMAllocator<Scratch>::ALLOC_EXTERNAL).deallocate(s, 1);
  RAMAllocator<Session>(RAMAllocator<Session>::ALLOC_EXTERNAL).deallocate(session, 1);
}

void WebDavHandler::options_(AsyncWebServerRequest *request) {
  httpd_req_t *req = *request;
  httpd_resp_set_status(req, "200 OK");
  httpd_resp_set_hdr(req, "DAV", "1, 2");
  httpd_resp_set_hdr(req, "MS-Author-Via", "DAV");
  httpd_resp_set_hdr(req, "Allow",
                     "OPTIONS, GET, HEAD, PUT, DELETE, PROPFIND, PROPPATCH, MKCOL, MOVE, COPY, LOCK, UNLOCK");
  httpd_resp_send(req, nullptr, 0);
}

WebDavHandler::Text WebDavHandler::text_() { return Text(RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL)); }

static void append_escaped(WebDavHandler::Text &out, const char *text) {
  for (const char *c = text; *c != '\0'; c++) {
    switch (*c) {
      case '&':
        out += "&amp;";
        break;
      case '<':
        out += "&lt;";
        break;
      case '>':
        out += "&gt;";
        break;
      case '"':
        out += "&quot;";
        break;
      default:
        out += *c;
    }
  }
}

static void append_href(WebDavHandler::Text &out, const char *path) {
  static const char HEX[] = "0123456789ABCDEF";
  for (const unsigned char *c = reinterpret_cast<const unsigned char *>(path); *c != '\0'; c++) {
    if (std::isalnum(*c) || *c == '/' || *c == '-' || *c == '_' || *c == '.' || *c == '~') {
      out += static_cast<char>(*c);
    } else {
      out += '%';
      out += HEX[*c >> 4];
      out += HEX[*c & 0x0F];
    }
  }
}

void WebDavHandler::send_entry_(httpd_req_t *req, const char *href, const storage::FileStat &st, Text &xml) {
  xml.clear();
  xml += "<D:response><D:href>";
  append_href(xml, href);
  xml += "</D:href><D:propstat><D:prop><D:displayname>";
  append_escaped(xml, st.name);
  xml += "</D:displayname>";
  if (st.is_dir) {
    xml += "<D:resourcetype><D:collection/></D:resourcetype>";
  } else {
    char size[48];
    snprintf(size, sizeof(size), "<D:getcontentlength>%" PRIu64 "</D:getcontentlength>", st.size);
    xml += "<D:resourcetype/>";
    xml += size;
  }
  if (st.mtime != 0) {
    const time_t t = static_cast<time_t>(st.mtime);
    struct tm tm_utc {};
    gmtime_r(&t, &tm_utc);
    char date[64];
    strftime(date, sizeof(date), "<D:getlastmodified>%a, %d %b %Y %H:%M:%S GMT</D:getlastmodified>", &tm_utc);
    xml += date;
  }
  xml += "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>";
  httpd_resp_send_chunk(req, xml.c_str(), xml.size());
}

void WebDavHandler::propfind_(AsyncWebServerRequest *request, const Session &session, Scratch &s) {
  (void) session;
  storage::FileStat st{};
  const StorageError err = this->stat_(s.path, &st);
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->status_(request, 404, status_text(err));
    return;
  }
  char depth[16];
  const size_t depth_len = request->get_header_to("Depth", depth);
  const bool children = st.is_dir && !(depth_len > 0 && depth_len != SIZE_MAX && depth[0] == '0');
  Entries entries{RAMAllocator<storage::FileStat>(RAMAllocator<storage::FileStat>::ALLOC_EXTERNAL)};
  if (children) {
    const StorageError lerr = this->api_->worker_await_([this, &s, &entries](storage::CompletionCallback cb) {
      const char *rel = nullptr;
      storage::PathStorage *ps = this->api_->resolve_(s.path, &rel);
      if (ps == nullptr)
        return StorageError::STORAGE_ERROR_NOT_FOUND;
      return storage::global_storage_worker->async_list_dir(
          ps, rel,
          [](const storage::FileStat *entry, void *ctx) -> bool {
            auto *list = static_cast<Entries *>(ctx);
            if (list->size() >= LIST_MAX)
              return false;
            list->push_back(*entry);
            return true;
          },
          &entries, std::move(cb));
    });
    if (lerr != StorageError::STORAGE_ERROR_OK) {
      this->status_(request, 500, status_text(lerr));
      return;
    }
  }
  httpd_req_t *req = *request;
  httpd_resp_set_status(req, "207 Multi-Status");
  httpd_resp_set_type(req, "application/xml; charset=utf-8");
  static const char HEAD[] = "<?xml version=\"1.0\" encoding=\"utf-8\"?><D:multistatus xmlns:D=\"DAV:\">";
  httpd_resp_send_chunk(req, HEAD, sizeof(HEAD) - 1);
  Text xml = text_();
  xml.reserve(512);
  const size_t url_len = std::strlen(s.url);
  const bool slash = url_len > 0 && s.url[url_len - 1] == '/';
  std::snprintf(s.other, sizeof(s.other), "%s%s", s.url, st.is_dir && !slash ? "/" : "");
  if (st.name[0] == '\0')
    std::snprintf(st.name, sizeof(st.name), "%s", "/");
  send_entry_(req, s.other, st, xml);
  for (const storage::FileStat &entry : entries) {
    std::snprintf(s.other, sizeof(s.other), "%s%s%s%s", s.url, slash ? "" : "/", entry.name, entry.is_dir ? "/" : "");
    send_entry_(req, s.other, entry, xml);
  }
  static const char TAIL[] = "</D:multistatus>";
  httpd_resp_send_chunk(req, TAIL, sizeof(TAIL) - 1);
  httpd_resp_send_chunk(req, nullptr, 0);
}

void WebDavHandler::get_(AsyncWebServerRequest *request, Scratch &s, bool head) {
  storage::FileStat st{};
  const StorageError err = this->stat_(s.path, &st);
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->status_(request, 404, status_text(err));
    return;
  }
  if (st.is_dir) {
    this->status_(request, 405, "405 Method Not Allowed");
    return;
  }
  if (head) {
    httpd_req_t *req = *request;
    char length[24];
    snprintf(length, sizeof(length), "%" PRIu64, st.size);
    httpd_resp_set_status(req, "200 OK");
    httpd_resp_set_hdr(req, "Content-Length", length);
    httpd_resp_send(req, nullptr, 0);
    return;
  }
  this->api_->start_download_(request, std::string(s.path), true);
}

void WebDavHandler::put_(AsyncWebServerRequest *request, Scratch &s) {
  httpd_req_t *req = *request;
  RAMAllocator<uint8_t> bytes(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  uint8_t *buf = bytes.allocate(PUT_CHUNK);
  if (buf == nullptr) {
    this->status_(request, 503, "503 Service Unavailable");
    return;
  }
  using web_file_api::SafeSave;
  uint8_t save = SafeSave::NONE;
  const char *target = nullptr;
  storage::StreamHandle stream{};
  StorageError err = this->api_->worker_await_([this, &s, &stream, &save, &target](storage::CompletionCallback cb) {
    storage::PathStorage *ps = this->api_->resolve_(s.path, &target);
    if (ps == nullptr)
      return StorageError::STORAGE_ERROR_NOT_FOUND;
    const StorageError begun = this->api_->saves_.begin(ps, target, s.other, sizeof(s.other), &save);
    if (begun != StorageError::STORAGE_ERROR_OK)
      return begun;
    return storage::global_storage_worker->begin_write(ps, s.other, &stream, std::move(cb));
  });
  const bool opened = err == StorageError::STORAGE_ERROR_OK;
  size_t remaining = req->content_len;
  const httpd_config_t defaults = HTTPD_DEFAULT_CONFIG();
  uint32_t idle_s = 0;
  while (err == StorageError::STORAGE_ERROR_OK && remaining > 0) {
    const int got = httpd_req_recv(req, reinterpret_cast<char *>(buf), std::min<size_t>(remaining, PUT_CHUNK));
    if (web_server_idf::is_recv_timeout(got)) {
      idle_s += defaults.recv_wait_timeout;
      if (idle_s < PUT_IDLE_S)
        continue;
    }
    if (got <= 0) {
      err = StorageError::STORAGE_ERROR_READ_ERROR;
      break;
    }
    idle_s = 0;
    remaining -= static_cast<size_t>(got);
    err = this->api_->worker_await_([&stream, buf, got](storage::CompletionCallback cb) {
      return storage::global_storage_worker->write_chunk(stream, buf, static_cast<size_t>(got), std::move(cb));
    });
  }
  if (opened) {
    const StorageError closed = this->api_->worker_await_([&stream](storage::CompletionCallback cb) {
      return storage::global_storage_worker->end_write(stream, std::move(cb));
    });
    if (err == StorageError::STORAGE_ERROR_OK)
      err = closed;
  }
  if (err == StorageError::STORAGE_ERROR_OK) {
    err = this->api_->worker_await_([this, save, target](storage::CompletionCallback cb) {
      this->api_->saves_.commit(save, target, true, std::move(cb));
      return StorageError::STORAGE_ERROR_OK;
    });
  } else if (save != SafeSave::NONE && save != SafeSave::DIRECT) {
    this->api_->worker_await_([this, save, target](storage::CompletionCallback cb) {
      this->api_->saves_.discard(save, nullptr, target, std::move(cb));
      return StorageError::STORAGE_ERROR_OK;
    });
  }
  if (opened && storage::global_storage_registry != nullptr && storage::global_storage_registry->change_feed_wanted())
    this->api_->run_on_loop_([&s]() { storage::global_storage_registry->note_parent_changed(s.path); });
  bytes.deallocate(buf, PUT_CHUNK);
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->status_(request, 500, status_text(err));
    return;
  }
  this->status_(request, 201, "201 Created");
}

void WebDavHandler::remove_(AsyncWebServerRequest *request, Scratch &s) {
  const StorageError err = this->api_->worker_await_([this, &s](storage::CompletionCallback cb) {
    const char *rel = nullptr;
    storage::PathStorage *ps = this->api_->resolve_(s.path, &rel);
    if (ps == nullptr)
      return StorageError::STORAGE_ERROR_NOT_FOUND;
    return storage::global_storage_worker->async_remove(ps, rel, std::move(cb), nullptr, true);
  });
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->status_(request, 500, status_text(err));
    return;
  }
  this->status_(request, 204, "204 No Content");
}

void WebDavHandler::mkcol_(AsyncWebServerRequest *request, Scratch &s) {
  const StorageError err = this->api_->worker_await_([this, &s](storage::CompletionCallback cb) {
    const char *rel = nullptr;
    storage::PathStorage *ps = this->api_->resolve_(s.path, &rel);
    if (ps == nullptr)
      return StorageError::STORAGE_ERROR_NOT_FOUND;
    return storage::global_storage_worker->async_mkdir(ps, rel, std::move(cb));
  });
  if (err == StorageError::STORAGE_ERROR_ALREADY_EXISTS) {
    this->status_(request, 405, "405 Method Not Allowed");
    return;
  }
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->status_(request, 409, err == StorageError::STORAGE_ERROR_NOT_FOUND ? "409 Conflict" : status_text(err));
    return;
  }
  this->status_(request, 201, "201 Created");
}

void WebDavHandler::copy_move_(AsyncWebServerRequest *request, const Session &session, Scratch &s, bool move) {
  const size_t len = request->get_header_to("Destination", s.header);
  if (len == 0 || len == SIZE_MAX) {
    this->status_(request, 400, "400 Bad Request");
    return;
  }
  const char *dest = s.header;
  const char *scheme = std::strstr(dest, "://");
  if (scheme != nullptr) {
    dest = std::strchr(scheme + 3, '/');
    if (dest == nullptr) {
      this->status_(request, 400, "400 Bad Request");
      return;
    }
  }
  char *decoded = s.dest;
  const size_t decoded_cap = sizeof(s.dest);
  size_t n = 0;
  for (const char *c = dest; *c != '\0' && n + 1 < decoded_cap; c++) {
    if (*c == '%' && std::isxdigit(static_cast<unsigned char>(c[1])) && std::isxdigit(static_cast<unsigned char>(c[2]))) {
      char hex[3] = {c[1], c[2], '\0'};
      decoded[n++] = static_cast<char>(std::strtoul(hex, nullptr, 16));
      c += 2;
    } else {
      decoded[n++] = *c;
    }
  }
  decoded[n] = '\0';
  const size_t prefix_len = std::strlen(this->prefix_);
  if (std::strncmp(decoded, this->prefix_, prefix_len) != 0 || !this->to_vfs_(session, decoded, s.other)) {
    this->status_(request, 502, "502 Bad Gateway");
    return;
  }
  char overwrite[8];
  const size_t ow_len = request->get_header_to("Overwrite", overwrite);
  const bool replace = !(ow_len > 0 && ow_len != SIZE_MAX && (overwrite[0] == 'F' || overwrite[0] == 'f'));
  const StorageError err = this->api_->worker_await_([this, &s, move, replace](storage::CompletionCallback cb) {
    const char *src_rel = nullptr;
    const char *dst_rel = nullptr;
    storage::PathStorage *src = this->api_->resolve_(s.path, &src_rel);
    storage::PathStorage *dst = this->api_->resolve_(s.other, &dst_rel);
    if (src == nullptr || dst == nullptr)
      return StorageError::STORAGE_ERROR_NOT_FOUND;
    storage::StorageWorker *w = storage::global_storage_worker;
    return move ? w->async_move(src, src_rel, dst, dst_rel, std::move(cb), nullptr, replace)
                : w->async_copy(src, src_rel, dst, dst_rel, std::move(cb), nullptr, replace);
  });
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->status_(request, 500, status_text(err));
    return;
  }
  this->status_(request, 201, "201 Created");
}

void WebDavHandler::lock_(AsyncWebServerRequest *request, Scratch &s) {
  httpd_req_t *req = *request;
  snprintf(s.header, sizeof(s.header), "<opaquelocktoken:%08" PRIx32 "-esphome>", static_cast<uint32_t>(millis()));
  httpd_resp_set_status(req, "200 OK");
  httpd_resp_set_type(req, "application/xml; charset=utf-8");
  httpd_resp_set_hdr(req, "Lock-Token", s.header);
  Text xml = text_();
  xml += "<?xml version=\"1.0\" encoding=\"utf-8\"?><D:prop xmlns:D=\"DAV:\"><D:lockdiscovery>"
         "<D:activelock><D:locktype><D:write/></D:locktype><D:lockscope><D:exclusive/></D:lockscope>"
         "<D:depth>0</D:depth><D:timeout>Second-3600</D:timeout><D:locktoken><D:href>";
  xml.append(s.header + 1, std::strlen(s.header) - 2);
  xml += "</D:href></D:locktoken></D:activelock></D:lockdiscovery></D:prop>";
  httpd_resp_send(req, xml.c_str(), xml.size());
}

void WebDavHandler::proppatch_(AsyncWebServerRequest *request, Scratch &s) {
  httpd_req_t *req = *request;
  httpd_resp_set_status(req, "207 Multi-Status");
  httpd_resp_set_type(req, "application/xml; charset=utf-8");
  Text xml = text_();
  xml += "<?xml version=\"1.0\" encoding=\"utf-8\"?><D:multistatus xmlns:D=\"DAV:\"><D:response><D:href>";
  append_href(xml, s.url);
  xml += "</D:href><D:propstat><D:prop/><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>"
         "</D:multistatus>";
  httpd_resp_send(req, xml.c_str(), xml.size());
}

}

#endif
