#include "esphome/core/defines.h"
#ifdef USE_ESP32

#include "web_server_idf.h"

#ifdef USE_WEBSERVER_CERT_STORE

#include <algorithm>
#include <cerrno>

#include <esp_https_server.h>
#include <freertos/semphr.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <sys/socket.h>

#if defined(USE_WEBSERVER_OTA) || defined(USE_WEBSERVER_FILE_API)
#define WEBSERVER_TLS_UPLOADS
#endif

namespace esphome::web_server_idf {

namespace {

constexpr uint8_t TLS_SESSIONS_MAX = WEB_SERVER_TLS_SESSIONS_MAX;
constexpr uint16_t TLS_STACK = 10240;

struct TlsSession {
  esp_tls_t *tls;
  int fd;
  // Length of a record mbedTLS still holds because the socket was full
  size_t held;
};

constexpr size_t RECORD_SCRATCH_SIZE = 256;

TlsSession tls_sessions[TLS_SESSIONS_MAX];
StaticSemaphore_t tls_lock_buffer;
SemaphoreHandle_t tls_lock = nullptr;

TlsSession *find_session(int fd) {
  for (auto &session : tls_sessions) {
    if (session.tls != nullptr && session.fd == fd)
      return &session;
  }
  return nullptr;
}

void session_cb(esp_https_server_user_cb_arg_t *arg) {
  if (tls_lock == nullptr || arg == nullptr || arg->tls == nullptr)
    return;
  xSemaphoreTake(tls_lock, portMAX_DELAY);
  if (arg->user_cb_state == HTTPD_SSL_USER_CB_SESS_CREATE) {
    int fd = -1;
    if (esp_tls_get_conn_sockfd(arg->tls, &fd) == ESP_OK) {
      for (auto &session : tls_sessions) {
        if (session.tls == nullptr) {
          session = TlsSession{arg->tls, fd, 0};
          break;
        }
      }
    }
  } else {
    for (auto &session : tls_sessions) {
      if (session.tls == arg->tls) {
        session.tls = nullptr;
        session.fd = -1;
      }
    }
  }
  xSemaphoreGive(tls_lock);
}

int bio_send(void *ctx, const unsigned char *buf, size_t len) {
  const int fd = static_cast<TlsSession *>(ctx)->fd;
  if (fd < 0)
    return MBEDTLS_ERR_NET_INVALID_CONTEXT;
  const ssize_t n = ::send(fd, buf, len, MSG_DONTWAIT);
  if (n >= 0)
    return static_cast<int>(n);
  if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
    return MBEDTLS_ERR_SSL_WANT_WRITE;
  if (errno == EPIPE || errno == ECONNRESET)
    return MBEDTLS_ERR_NET_CONN_RESET;
  return MBEDTLS_ERR_NET_SEND_FAILED;
}

int bio_recv(void *ctx, unsigned char *buf, size_t len) {
  const int fd = static_cast<TlsSession *>(ctx)->fd;
  if (fd < 0)
    return MBEDTLS_ERR_NET_INVALID_CONTEXT;
  const ssize_t n = ::recv(fd, buf, len, 0);
  if (n >= 0)
    return static_cast<int>(n);
  if (errno == EINTR)
    return MBEDTLS_ERR_SSL_WANT_READ;
  if (errno == EPIPE || errno == ECONNRESET)
    return MBEDTLS_ERR_NET_CONN_RESET;
  return MBEDTLS_ERR_NET_RECV_FAILED;
}

// Bytes taken, 0 if the socket is full, -1 on an error; needs tls_lock
ssize_t session_write(TlsSession &session, const char *buf, size_t len) {
  size_t done = 0;
  if (session.held != 0) {
    // mbedTLS sends its held record and does not read buf
    const ssize_t n = esp_tls_conn_write(session.tls, buf, session.held);
    if (n <= 0)
      return n == 0 || n == ESP_TLS_ERR_SSL_WANT_WRITE || n == ESP_TLS_ERR_SSL_WANT_READ ? 0 : -1;
    session.held = 0;
    done = 1;
  }
  if (done == len)
    return static_cast<ssize_t>(done);
  const int max = mbedtls_ssl_get_max_out_record_payload(
      static_cast<mbedtls_ssl_context *>(esp_tls_get_ssl_context(session.tls)));
  if (max <= 0)
    return -1;
  const size_t part = std::min(len - done, static_cast<size_t>(max));
  const ssize_t n = esp_tls_conn_write(session.tls, buf + done, part);
  if (n >= 0)
    return static_cast<ssize_t>(done) + n;
  if (n == ESP_TLS_ERR_SSL_WANT_READ)
    return static_cast<ssize_t>(done);
  if (n != ESP_TLS_ERR_SSL_WANT_WRITE)
    return -1;
  // The last byte counts once the record is out, so the caller comes back for it
  session.held = part;
  return static_cast<ssize_t>(done + part - 1);
}

int tls_send(httpd_handle_t hd, int sockfd, const char *buf, size_t buf_len, int flags) {
  if (buf == nullptr)
    return HTTPD_SOCK_ERR_INVALID;
  if (tls_lock == nullptr || xSemaphoreTake(tls_lock, 0) != pdTRUE)
    return HTTPD_SOCK_ERR_TIMEOUT;
  int ret = HTTPD_SOCK_ERR_FAIL;
  TlsSession *session = find_session(sockfd);
  if (session != nullptr) {
    const ssize_t n = session_write(*session, buf, buf_len);
    if (n > 0) {
      ret = static_cast<int>(n);
    } else if (n == 0) {
      ret = HTTPD_SOCK_ERR_TIMEOUT;
    }
  }
  xSemaphoreGive(tls_lock);
  return ret;
}

// Targets for web_server_base::add_iovecs()
struct HeadClient {
  httpd_handle_t hd;
  int fd;
  bool failed{false};
  size_t add(const char *data, size_t len, uint8_t) {
    size_t sent = 0;
    while (sent < len) {
      const int n = httpd_socket_send(this->hd, this->fd, data + sent, len - sent, 0);
      if (n <= 0) {
        this->failed = true;
        break;
      }
      sent += n;
    }
    return sent;
  }
  void send() {}
};

struct StreamClient {
  TlsSession &session;
  bool failed{false};
  size_t add(const char *data, size_t len, uint8_t) {
    const ssize_t n = session_write(this->session, data, len);
    this->failed = n < 0;
    return n > 0 ? n : 0;
  }
  void send() {}
};

int tls_recv(httpd_handle_t hd, int sockfd, char *buf, size_t buf_len, int flags) {
  if (buf == nullptr)
    return HTTPD_SOCK_ERR_INVALID;
  if (tls_lock == nullptr)
    return HTTPD_SOCK_ERR_FAIL;
  xSemaphoreTake(tls_lock, portMAX_DELAY);
  int ret = HTTPD_SOCK_ERR_FAIL;
  TlsSession *session = find_session(sockfd);
  if (session != nullptr) {
    const ssize_t n = esp_tls_conn_read(session->tls, buf, buf_len);
    if (n >= 0) {
      ret = static_cast<int>(n);
    } else if (n == ESP_TLS_ERR_SSL_WANT_WRITE || n == ESP_TLS_ERR_SSL_WANT_READ) {
      ret = HTTPD_SOCK_ERR_TIMEOUT;
    }
  }
  xSemaphoreGive(tls_lock);
  return ret;
}

int tls_pending(httpd_handle_t hd, int sockfd) {
  if (tls_lock == nullptr)
    return 0;
  xSemaphoreTake(tls_lock, portMAX_DELAY);
  TlsSession *session = find_session(sockfd);
  const int ret = session != nullptr ? static_cast<int>(esp_tls_get_bytes_avail(session->tls)) : 0;
  xSemaphoreGive(tls_lock);
  return ret;
}

}

SessionSendFn session_send_for(httpd_handle_t hd, int sockfd, SessionSendFn plain) {
  if (tls_lock == nullptr || httpd_sess_get_transport_ctx(hd, sockfd) == nullptr)
    return plain;
  xSemaphoreTake(tls_lock, portMAX_DELAY);
  TlsSession *session = find_session(sockfd);
  if (session != nullptr) {
    auto *ssl = static_cast<mbedtls_ssl_context *>(esp_tls_get_ssl_context(session->tls));
    if (ssl != nullptr)
      mbedtls_ssl_set_bio(ssl, session, bio_send, bio_recv, nullptr);
  }
  xSemaphoreGive(tls_lock);
  httpd_sess_set_recv_override(hd, sockfd, tls_recv);
  httpd_sess_set_pending_override(hd, sockfd, tls_pending);
  return tls_send;
}

bool tls_can_stream(int fd) {
  if (tls_lock == nullptr)
    return false;
  xSemaphoreTake(tls_lock, portMAX_DELAY);
  const bool found = find_session(fd) != nullptr;
  xSemaphoreGive(tls_lock);
  return found;
}

bool tls_send_head(httpd_handle_t hd, int fd, const struct iovec *iov, int count) {
  HeadClient client{hd, fd};
  char scratch[RECORD_SCRATCH_SIZE];
  web_server_base::add_iovecs(client, iov, count, scratch, sizeof(scratch));
  return !client.failed;
}

ssize_t tls_write(int fd, const struct iovec *iov, int count) {
  if (xSemaphoreTake(tls_lock, 0) != pdTRUE)
    return 0;
  ssize_t ret = -1;
  TlsSession *session = find_session(fd);
  if (session != nullptr) {
    StreamClient client{*session};
    char scratch[RECORD_SCRATCH_SIZE];
    const size_t taken = web_server_base::add_iovecs(client, iov, count, scratch, sizeof(scratch));
    if (!client.failed)
      ret = static_cast<ssize_t>(taken);
  }
  xSemaphoreGive(tls_lock);
  return ret;
}

bool AsyncWebServer::begin_tls(const char *cert, size_t cert_len, const char *key, size_t key_len, uint16_t port,
                               uint8_t sessions) {
  if (this->tls_server_ != nullptr)
    return true;
  if (this->tls_stop_task_.is_created())
    return false;
  if (tls_lock == nullptr)
    tls_lock = xSemaphoreCreateMutexStatic(&tls_lock_buffer);
  for (auto &session : tls_sessions)
    session = TlsSession{nullptr, -1, 0};
  this->tls_stopping_.store(false);
  httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
  config.httpd.stack_size = TLS_STACK;
  config.httpd.task_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  config.httpd.max_open_sockets = std::clamp<uint8_t>(sessions, 1, TLS_SESSIONS_MAX);
  config.httpd.max_uri_handlers = 3 + EXTRA_METHODS_MAX;
  config.httpd.uri_match_fn = [](const char *, const char *, size_t) { return true; };
  config.httpd.lru_purge_enable = true;
  config.httpd.close_fn = AsyncWebServer::safe_close_with_shutdown;
  config.servercert = reinterpret_cast<const uint8_t *>(cert);
  config.servercert_len = cert_len;
  config.prvtkey_pem = reinterpret_cast<const uint8_t *>(key);
  config.prvtkey_len = key_len;
  config.port_secure = port;
  config.user_cb = session_cb;
  if (httpd_ssl_start(&this->tls_server_, &config) != ESP_OK) {
    this->tls_server_ = nullptr;
    return false;
  }
  this->register_handlers_(this->tls_server_);
  return true;
}

bool AsyncWebServer::stop_tls() {
  if (this->tls_server_ == nullptr)
    return true;
  this->tls_stopping_.store(true);
#ifdef WEBSERVER_TLS_UPLOADS
  if (this->upload_entering_.load() != 0)
    return false;
#endif
  if (this->tls_jobs_.load() != 0)
    return false;
  if (!this->tls_stop_task_.is_created()) {
    this->tls_stop_done_.store(false);
    this->tls_stop_task_.create(AsyncWebServer::tls_stop_task_fn_, "httpsd_stop", 3072, this, 1, true);
    return false;
  }
  if (!this->tls_stop_done_.load() || !this->tls_stop_task_.deallocate())
    return false;
  this->tls_server_ = nullptr;
  return true;
}

void AsyncWebServer::tls_stop_task_fn_(void *arg) {
  auto *self = static_cast<AsyncWebServer *>(arg);
  httpd_ssl_stop(self->tls_server_);
  self->tls_stop_done_.store(true);
  vTaskSuspend(nullptr);
}

}

#else

namespace esphome::web_server_idf {

SessionSendFn session_send_for(httpd_handle_t hd, int sockfd, SessionSendFn plain) { return plain; }

bool AsyncWebServer::begin_tls(const char *cert, size_t cert_len, const char *key, size_t key_len, uint16_t port,
                               uint8_t sessions) {
  return false;
}

bool AsyncWebServer::stop_tls() { return true; }

void AsyncWebServer::tls_stop_task_fn_(void *arg) {}

}

#endif
#endif
