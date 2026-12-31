#include "ftp_server.h"

#ifdef USE_FTP_SERVER

#include "esphome/core/log.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <new>
#include <strings.h>

namespace esphome::ftp {

static const char *const TAG = "ftp.server";
static const char *const USERS_PACKAGE = "ftp_server";
static const char *const USERS_LIST = "user";
static constexpr uint32_t TASK_STACK = 6144;
static constexpr uint32_t TASK_STACK_TLS = 10240;
static constexpr int DATA_TIMEOUT_S = 10;

FtpServer *FtpServer::create() {
  void *mem = RAMAllocator<FtpServer>(RAMAllocator<FtpServer>::ALLOC_EXTERNAL).allocate(1);
  return mem != nullptr ? new (mem) FtpServer() : new FtpServer();
}

void FtpServer::setup() {
  void *mem = RAMAllocator<Session>(RAMAllocator<Session>::ALLOC_EXTERNAL).allocate(this->max_sessions_);
  if (mem == nullptr) {
    this->mark_failed();
    return;
  }
  this->sessions_ = static_cast<Session *>(mem);
  for (uint8_t i = 0; i < this->max_sessions_; i++)
    new (&this->sessions_[i]) Session();
  if (!this->open_wake_()) {
    ESP_LOGE(TAG, "No wake socket");
    this->mark_failed();
    return;
  }
  uint32_t stack = TASK_STACK;
#ifdef USE_FTP_SERVER_TLS
  if (this->tls_) {
    stack = TASK_STACK_TLS;
    this->start_tls_load_();
  }
#endif
  if (!this->task_.create(&FtpServer::task_entry_, "ftp_server", stack, this, 3, true, 1)) {
    ESP_LOGE(TAG, "No task");
    this->mark_failed();
  }
}

bool FtpServer::open_wake_() {
  const int s = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (s < 0)
    return false;
  struct sockaddr_in addr {};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  socklen_t len = sizeof(addr);
  if (::bind(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 ||
      ::getsockname(s, reinterpret_cast<sockaddr *>(&addr), &len) != 0) {
    ::close(s);
    return false;
  }
  this->wake_fd_ = s;
  this->wake_port_ = ntohs(addr.sin_port);
  return true;
}

bool FtpServer::teardown() {
  this->stop_ = true;
  if (this->task_.is_created() && !this->parked_.load()) {
    if (!this->wake_sent_ && this->wake_fd_ >= 0) {
      struct sockaddr_in to {};
      to.sin_family = AF_INET;
      to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      to.sin_port = htons(this->wake_port_);
      const char wake = 1;
      this->wake_sent_ = ::sendto(this->wake_fd_, &wake, 1, 0, reinterpret_cast<sockaddr *>(&to), sizeof(to)) == 1;
    }
    if (!package_stopping)
      return true;
    return false;
  }
  if (this->task_.is_created() && !this->task_.deallocate())
    return false;
  if (this->wake_fd_ >= 0) {
    ::close(this->wake_fd_);
    this->wake_fd_ = -1;
  }
#ifdef USE_FTP_SERVER_CERT_STORE
  if (this->cert_store_ != nullptr)
    this->cert_store_->cancel_idle(this);
#endif
#ifdef USE_FTP_SERVER_TLS
  if (package_stopping && this->tls_state_.load() == TlsState::LOADING)
    return false;
  this->tls_free_();
#endif
  this->give_buffer_();
  if (this->sessions_ != nullptr) {
    for (uint8_t i = 0; i < this->max_sessions_; i++)
      this->sessions_[i].~Session();
    RAMAllocator<Session>(RAMAllocator<Session>::ALLOC_EXTERNAL).deallocate(this->sessions_, this->max_sessions_);
    this->sessions_ = nullptr;
  }
  return true;
}

void FtpServer::park_() {
  for (uint8_t i = 0; this->sessions_ != nullptr && i < this->max_sessions_; i++)
    this->close_session_(this->sessions_[i]);
  if (this->listen_fd_ >= 0) {
    ::close(this->listen_fd_);
    this->listen_fd_ = -1;
  }
#ifdef USE_FTP_TFTP_SERVER
  if (this->tftp_fd_ >= 0) {
    ::close(this->tftp_fd_);
    this->tftp_fd_ = -1;
  }
#endif
  this->parked_ = true;
  vTaskSuspend(nullptr);
}

void FtpServer::dump_config() {
  ESP_LOGCONFIG(TAG, "FTP server:\n  Port: %u\n  Root: %s\n  Sessions: %u", this->port_, this->root_,
                this->max_sessions_);
#ifdef USE_FTP_TFTP_SERVER
  if (this->tftp_enabled_)
    ESP_LOGCONFIG(TAG, "  TFTP port: %u (%s)", this->tftp_port_, this->tftp_write_ ? "read / write" : "read only");
#endif
#ifdef USE_FTP_SERVER_TLS
  ESP_LOGCONFIG(TAG, "  FTPS: %s", this->tls_ ? this->tls_name_ : "off");
#endif
}

void FtpServer::task_entry_(void *arg) { static_cast<FtpServer *>(arg)->run_(); }

bool FtpServer::open_listener_(int *fd, uint16_t port, int type) {
  const int s = ::socket(AF_INET, type, 0);
  if (s < 0)
    return false;
  int one = 1;
  ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in addr {};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(port);
  if (::bind(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 ||
      (type == SOCK_STREAM && ::listen(s, 2) != 0)) {
    ::close(s);
    return false;
  }
  *fd = s;
  return true;
}

void FtpServer::run_() {
  if (!this->open_listener_(&this->listen_fd_, this->port_, SOCK_STREAM)) {
    ESP_LOGE(TAG, "Port %u not opened", this->port_);
    this->park_();
  }
#ifdef USE_FTP_TFTP_SERVER
  if (this->tftp_enabled_ && !this->open_listener_(&this->tftp_fd_, this->tftp_port_, SOCK_DGRAM))
    ESP_LOGE(TAG, "TFTP port %u not opened", this->tftp_port_);
#endif
  ESP_LOGI(TAG, "Listening on %u", this->port_);
  while (true) {
    if (this->stop_.load())
      this->park_();
    fd_set rd;
    FD_ZERO(&rd);
    int top = std::max(this->listen_fd_, this->wake_fd_);
    FD_SET(this->listen_fd_, &rd);
    FD_SET(this->wake_fd_, &rd);
#ifdef USE_FTP_TFTP_SERVER
    if (this->tftp_fd_ >= 0) {
      FD_SET(this->tftp_fd_, &rd);
      top = std::max(top, this->tftp_fd_);
    }
#endif
    for (uint8_t i = 0; i < this->max_sessions_; i++) {
      if (this->sessions_[i].ctrl >= 0) {
        FD_SET(this->sessions_[i].ctrl, &rd);
        top = std::max(top, this->sessions_[i].ctrl);
      }
    }
    if (::select(top + 1, &rd, nullptr, nullptr, nullptr) <= 0)
      continue;
    if (FD_ISSET(this->wake_fd_, &rd)) {
      char wake;
      ::recv(this->wake_fd_, &wake, 1, 0);
      continue;
    }
    if (FD_ISSET(this->listen_fd_, &rd))
      this->accept_();
#ifdef USE_FTP_TFTP_SERVER
    if (this->tftp_fd_ >= 0 && FD_ISSET(this->tftp_fd_, &rd))
      this->tftp_request_();
#endif
    for (uint8_t i = 0; i < this->max_sessions_; i++) {
      Session &s = this->sessions_[i];
      if (s.ctrl >= 0 && FD_ISSET(s.ctrl, &rd))
        this->input_(s);
    }
  }
}

void FtpServer::accept_() {
  const int fd = ::accept(this->listen_fd_, nullptr, nullptr);
  if (fd < 0)
    return;
  for (uint8_t i = 0; i < this->max_sessions_; i++) {
    Session &s = this->sessions_[i];
    if (s.ctrl < 0) {
      s = Session();
      s.ctrl = fd;
      strcpy(s.cwd, "/");
      this->reply_(s, "220 ESPHome FTP");
      return;
    }
  }
  static const char BUSY[] = "421 Too many users\r\n";
  ::send(fd, BUSY, sizeof(BUSY) - 1, 0);
  ::close(fd);
}

void FtpServer::close_session_(Session &s) {
  if (s.pasv >= 0)
    ::close(s.pasv);
#ifdef USE_FTP_SERVER_TLS
  tls_close_(s.ctrl_tls);
#endif
  if (s.ctrl >= 0)
    ::close(s.ctrl);
  s = Session();
}

bool FtpServer::send_all_(int fd, Tls *tls, const void *data, size_t len) {
  const auto *p = static_cast<const uint8_t *>(data);
  while (len != 0) {
    ssize_t n;
#ifdef USE_FTP_SERVER_TLS
    if (tls != nullptr) {
      const int ret = mbedtls_ssl_write(tls, p, len);
      n = ret > 0 ? ret : -1;
    } else
#endif
    {
      n = ::send(fd, p, len, 0);
    }
    if (n <= 0)
      return false;
    p += n;
    len -= static_cast<size_t>(n);
  }
  return true;
}

ssize_t FtpServer::recv_(int fd, Tls *tls, void *buf, size_t len) {
#ifdef USE_FTP_SERVER_TLS
  if (tls != nullptr) {
    const int ret = mbedtls_ssl_read(tls, static_cast<unsigned char *>(buf), len);
    if (ret > 0)
      return ret;
    return ret == 0 || ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY ? 0 : -1;
  }
#endif
  return ::recv(fd, buf, len, 0);
}

void FtpServer::reply_(Session &s, const char *text) {
  if (s.ctrl < 0)
    return;
  Tls *tls = nullptr;
#ifdef USE_FTP_SERVER_TLS
  tls = s.ctrl_tls;
#endif
  send_all_(s.ctrl, tls, text, strlen(text));
  send_all_(s.ctrl, tls, "\r\n", 2);
}

void FtpServer::input_(Session &s) {
  Tls *tls = nullptr;
#ifdef USE_FTP_SERVER_TLS
  tls = s.ctrl_tls;
#endif
  const ssize_t n = recv_(s.ctrl, tls, s.line + s.line_len, sizeof(s.line) - 1 - s.line_len);
  if (n <= 0) {
    this->close_session_(s);
    return;
  }
  s.line_len += static_cast<size_t>(n);
  s.line[s.line_len] = '\0';
  char *end;
  while ((end = strstr(s.line, "\r\n")) != nullptr || (end = strchr(s.line, '\n')) != nullptr) {
    const size_t skip = end[0] == '\r' ? 2 : 1;
    *end = '\0';
    char command[LINE_MAX_LEN];
    strncpy(command, s.line, sizeof(command) - 1);
    command[sizeof(command) - 1] = '\0';
    const size_t used = static_cast<size_t>(end - s.line) + skip;
    memmove(s.line, s.line + used, s.line_len - used + 1);
    s.line_len -= used;
    this->command_(s, command);
    if (s.ctrl < 0)
      return;
  }
  if (s.line_len >= sizeof(s.line) - 1) {
    this->reply_(s, "500 Line too long");
    s.line_len = 0;
  }
#ifdef USE_FTP_SERVER_TLS
  if (s.ctrl >= 0 && s.ctrl_tls != nullptr && mbedtls_ssl_get_bytes_avail(s.ctrl_tls) > 0)
    this->input_(s);
#endif
}

bool FtpServer::path_of_(const Session &s, const char *arg, char *out) const {
  char joined[PATH_MAX_LEN * 2];
  if (arg == nullptr || arg[0] == '\0') {
    snprintf(joined, sizeof(joined), "%s", s.cwd);
  } else if (arg[0] == '/') {
    snprintf(joined, sizeof(joined), "%s", arg);
  } else {
    snprintf(joined, sizeof(joined), "%s/%s", s.cwd, arg);
  }
  char norm[PATH_MAX_LEN] = "";
  size_t len = 0;
  char *save = nullptr;
  for (char *part = strtok_r(joined, "/", &save); part != nullptr; part = strtok_r(nullptr, "/", &save)) {
    if (strcmp(part, ".") == 0)
      continue;
    if (strcmp(part, "..") == 0) {
      char *slash = strrchr(norm, '/');
      len = slash != nullptr ? static_cast<size_t>(slash - norm) : 0;
      norm[len] = '\0';
      continue;
    }
    const int w = snprintf(norm + len, sizeof(norm) - len, "/%s", part);
    if (w < 0 || static_cast<size_t>(w) >= sizeof(norm) - len)
      return false;
    len += static_cast<size_t>(w);
  }
  const char *root = s.root[0] != '\0' ? s.root : this->root_;
  const int w =
      snprintf(out, PATH_MAX_LEN, "%s%s", strcmp(root, "/") == 0 ? "" : root, norm[0] != '\0' ? norm : "/");
  return w > 0 && w < static_cast<int>(PATH_MAX_LEN);
}

storage::PathStorage *FtpServer::resolve_(const char *full, const char **rel) const {
  if (storage::global_storage_registry == nullptr)
    return nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(full, rel);
  if (ps != nullptr && (*rel == nullptr || (*rel)[0] == '\0'))
    *rel = "/";
  return ps;
}

void FtpServer::on_loop_(std::function<void()> &&op) {
  this->defer([this, op = std::move(op)]() {
    op();
    xTaskNotifyGive(this->task_.get_handle());
  });
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}

void FtpServer::note_changed_(const char *full) {
  if (storage::global_storage_registry == nullptr || !storage::global_storage_registry->change_feed_wanted())
    return;
  this->on_loop_([full]() { storage::global_storage_registry->note_parent_changed(full); });
}

storage::StorageError FtpServer::await_(
    std::function<storage::StorageError(storage::CompletionCallback &&)> &&start) {
  this->defer([this, start = std::move(start)]() {
    const storage::StorageError err = start([this](storage::StorageError result) {
      this->cb_err_ = result;
      xTaskNotifyGive(this->task_.get_handle());
    });
    if (err != storage::StorageError::STORAGE_ERROR_OK) {
      this->cb_err_ = err;
      xTaskNotifyGive(this->task_.get_handle());
    }
  });
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  return this->cb_err_;
}

storage::StorageError FtpServer::read_piece_(const storage::StreamHandle &handle, uint8_t *buf, size_t len,
                                             size_t *got) {
#ifdef USE_STORAGE_WORKER_TASK
  storage::StorageError err = storage::StorageError::STORAGE_ERROR_OK;
  if (storage::global_storage_worker->read_chunk_direct(handle, buf, len, got, &err, this->task_.get_handle()) ==
      storage::StorageError::STORAGE_ERROR_OK) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    return err;
  }
#endif
  return this->await_([&handle, buf, len, got](storage::CompletionCallback &&done) {
    return storage::global_storage_worker->read_chunk(handle, buf, len, got, std::move(done));
  });
}

storage::StorageError FtpServer::write_piece_(const storage::StreamHandle &handle, const uint8_t *data, size_t len) {
#ifdef USE_STORAGE_WORKER_TASK
  storage::StorageError err = storage::StorageError::STORAGE_ERROR_OK;
  if (storage::global_storage_worker->write_chunk_direct(handle, data, len, &err, this->task_.get_handle()) ==
      storage::StorageError::STORAGE_ERROR_OK) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    return err;
  }
#endif
  return this->await_([&handle, data, len](storage::CompletionCallback &&done) {
    return storage::global_storage_worker->write_chunk(handle, data, len, std::move(done));
  });
}

storage::StorageError FtpServer::stat_(const char *full, storage::FileStat *st) {
  return this->await_([this, full, st](storage::CompletionCallback &&done) {
    const char *rel = nullptr;
    storage::PathStorage *ps = this->resolve_(full, &rel);
    if (ps == nullptr)
      return storage::StorageError::STORAGE_ERROR_NOT_FOUND;
    if (strcmp(rel, "/") == 0) {
      std::memset(st, 0, sizeof(*st));
      st->is_dir = true;
      done(storage::StorageError::STORAGE_ERROR_OK);
      return storage::StorageError::STORAGE_ERROR_OK;
    }
    return storage::global_storage_worker->async_stat(ps, rel, st, std::move(done));
  });
}

storage::StorageError FtpServer::list_dir_(const char *full, Entries *entries, size_t max) {
  struct Walk {
    Entries *entries;
    size_t max;
  } walk{entries, max};
  return this->await_([this, full, &walk](storage::CompletionCallback &&done) {
    const char *rel = nullptr;
    storage::PathStorage *ps = this->resolve_(full, &rel);
    if (ps == nullptr)
      return storage::StorageError::STORAGE_ERROR_NOT_FOUND;
    return storage::global_storage_worker->async_list_dir(
        ps, rel,
        [](const storage::FileStat *entry, void *ctx) -> bool {
          auto *w = static_cast<Walk *>(ctx);
          w->entries->push_back(*entry);
          return w->entries->size() < w->max;
        },
        &walk, std::move(done));
  });
}

storage::StorageError FtpServer::remove_dir_(const char *full) {
  storage::FileStat st{};
  storage::StorageError err = this->stat_(full, &st);
  if (err != storage::StorageError::STORAGE_ERROR_OK)
    return err;
  if (!st.is_dir)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  Entries first{RAMAllocator<storage::FileStat>(RAMAllocator<storage::FileStat>::ALLOC_EXTERNAL)};
  err = this->list_dir_(full, &first, 1);
  if (err != storage::StorageError::STORAGE_ERROR_OK)
    return err;
  if (!first.empty())
    return storage::StorageError::STORAGE_ERROR_NOT_EMPTY;
  // Recursive on the empty folder: only then the worker calls rmdir()
  return this->remove_(full, true);
}

storage::StorageError FtpServer::remove_(const char *full, bool recursive) {
  return this->await_([this, full, recursive](storage::CompletionCallback &&done) {
    const char *rel = nullptr;
    storage::PathStorage *ps = this->resolve_(full, &rel);
    if (ps == nullptr)
      return storage::StorageError::STORAGE_ERROR_NOT_FOUND;
    return storage::global_storage_worker->async_remove(ps, rel, std::move(done), nullptr, recursive);
  });
}

storage::StorageError FtpServer::make_dir_(const char *full) {
  return this->await_([this, full](storage::CompletionCallback &&done) {
    const char *rel = nullptr;
    storage::PathStorage *ps = this->resolve_(full, &rel);
    if (ps == nullptr)
      return storage::StorageError::STORAGE_ERROR_NOT_FOUND;
    return storage::global_storage_worker->async_mkdir(ps, rel, std::move(done));
  });
}

uint8_t *FtpServer::take_buffer_() {
  if (this->buf_ == nullptr)
    this->buf_ = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(CHUNK);
  return this->buf_;
}

void FtpServer::give_buffer_() {
  if (this->buf_ != nullptr)
    RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(this->buf_, CHUNK);
  this->buf_ = nullptr;
}

void FtpServer::pasv_(Session &s, bool extended) {
  if (s.pasv >= 0) {
    ::close(s.pasv);
    s.pasv = -1;
  }
  if (!this->open_listener_(&s.pasv, 0, SOCK_STREAM)) {
    this->reply_(s, "425 No data port");
    return;
  }
  struct sockaddr_in local {};
  socklen_t len = sizeof(local);
  ::getsockname(s.pasv, reinterpret_cast<sockaddr *>(&local), &len);
  const uint16_t port = ntohs(local.sin_port);
  char text[80];
  if (extended) {
    snprintf(text, sizeof(text), "229 Entering Extended Passive Mode (|||%u|)", port);
  } else {
    struct sockaddr_in ctrl {};
    len = sizeof(ctrl);
    ::getsockname(s.ctrl, reinterpret_cast<sockaddr *>(&ctrl), &len);
    const uint32_t ip = ntohl(ctrl.sin_addr.s_addr);
    snprintf(text, sizeof(text), "227 Entering Passive Mode (%u,%u,%u,%u,%u,%u)", (ip >> 24) & 0xFF,
             (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF, port >> 8, port & 0xFF);
  }
  this->reply_(s, text);
}

int FtpServer::data_accept_(Session &s, Tls **tls) {
  *tls = nullptr;
  if (s.pasv < 0) {
    this->reply_(s, "425 Use PASV first");
    return -1;
  }
  fd_set rd;
  FD_ZERO(&rd);
  FD_SET(s.pasv, &rd);
  struct timeval tv {};
  tv.tv_sec = DATA_TIMEOUT_S;
  int fd = -1;
  if (::select(s.pasv + 1, &rd, nullptr, nullptr, &tv) > 0)
    fd = ::accept(s.pasv, nullptr, nullptr);
  ::close(s.pasv);
  s.pasv = -1;
  if (fd < 0) {
    this->reply_(s, "425 No data connection");
    return -1;
  }
  struct timeval io {};
  io.tv_sec = DATA_TIMEOUT_S;
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &io, sizeof(io));
  ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &io, sizeof(io));
#ifdef USE_FTP_SERVER_TLS
  if (s.prot_p) {
    *tls = this->tls_accept_(fd);
    if (*tls == nullptr) {
      ::close(fd);
      this->reply_(s, "425 TLS on the data connection failed");
      return -1;
    }
  }
#endif
  return fd;
}

void FtpServer::data_close_(int fd, Tls *tls) {
#ifdef USE_FTP_SERVER_TLS
  tls_close_(tls);
#endif
  if (fd >= 0)
    ::close(fd);
}

void FtpServer::list_(Session &s, const char *arg, uint8_t style) {
  while (arg != nullptr && arg[0] == '-') {
    arg = strchr(arg, ' ');
    if (arg != nullptr)
      arg++;
  }
  char full[PATH_MAX_LEN];
  if (!this->path_of_(s, arg, full)) {
    this->reply_(s, "501 Bad path");
    return;
  }
  void *mem = RAMAllocator<Entries>(RAMAllocator<Entries>::ALLOC_EXTERNAL).allocate(1);
  if (mem == nullptr) {
    this->reply_(s, "451 No memory");
    return;
  }
  auto *entries = new (mem) Entries(RAMAllocator<storage::FileStat>(RAMAllocator<storage::FileStat>::ALLOC_EXTERNAL));
  const storage::StorageError err = this->list_dir_(full, entries, LIST_MAX);
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    entries->~Entries();
    RAMAllocator<Entries>(RAMAllocator<Entries>::ALLOC_EXTERNAL).deallocate(entries, 1);
    this->reply_(s, "550 Not a directory");
    return;
  }
  this->reply_(s, "150 Listing");
  Tls *tls = nullptr;
  const int fd = this->data_accept_(s, &tls);
  bool ok = fd >= 0;
  for (const auto &e : *entries) {
    if (!ok)
      break;
    char line[storage::STORAGE_NAME_MAX + 96];
    struct tm t {};
    const time_t mtime = static_cast<time_t>(e.mtime);
    gmtime_r(&mtime, &t);
    int n;
    if (style == 0) {
      char when[16];
      strftime(when, sizeof(when), "%b %d %H:%M", &t);
      n = snprintf(line, sizeof(line), "%s 1 owner group %llu %s %s\r\n", e.is_dir ? "drwxr-xr-x" : "-rw-r--r--",
                   static_cast<unsigned long long>(e.size), when, e.name);
    } else if (style == 1) {
      n = snprintf(line, sizeof(line), "%s\r\n", e.name);
    } else {
      char when[16];
      strftime(when, sizeof(when), "%Y%m%d%H%M%S", &t);
      n = snprintf(line, sizeof(line), "type=%s;size=%llu;modify=%s; %s\r\n", e.is_dir ? "dir" : "file",
                   static_cast<unsigned long long>(e.size), when, e.name);
    }
    ok = n > 0 && send_all_(fd, tls, line, std::min<size_t>(static_cast<size_t>(n), sizeof(line) - 1));
  }
  this->data_close_(fd, tls);
  entries->~Entries();
  RAMAllocator<Entries>(RAMAllocator<Entries>::ALLOC_EXTERNAL).deallocate(entries, 1);
  if (fd >= 0)
    this->reply_(s, ok ? "226 Done" : "426 Transfer aborted");
}

void FtpServer::retr_(Session &s, const char *arg) {
  char full[PATH_MAX_LEN];
  const char *rel = nullptr;
  storage::PathStorage *ps = nullptr;
  if (!this->path_of_(s, arg, full) || (ps = this->resolve_(full, &rel)) == nullptr) {
    this->reply_(s, "550 Not found");
    return;
  }
  uint8_t *buf = this->take_buffer_();
  if (buf == nullptr) {
    this->reply_(s, "451 No memory");
    return;
  }
  storage::StreamHandle handle{};
  storage::StorageError err = this->await_([ps, rel, &handle](storage::CompletionCallback &&done) {
    return storage::global_storage_worker->begin_read(ps, rel, &handle, std::move(done));
  });
  if (err == storage::StorageError::STORAGE_ERROR_OK && s.rest != 0) {
    const int64_t at = static_cast<int64_t>(s.rest);
    err = this->await_([&handle, at](storage::CompletionCallback &&done) {
      return storage::global_storage_worker->seek(handle, at, storage::SeekMode::SEEK_MODE_SET, std::move(done));
    });
  }
  s.rest = 0;
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    this->await_([&handle](storage::CompletionCallback &&done) {
      return storage::global_storage_worker->end_read(handle, std::move(done));
    });
    this->give_buffer_();
    this->reply_(s, "550 Not readable");
    return;
  }
  this->reply_(s, "150 Sending");
  Tls *tls = nullptr;
  const int fd = this->data_accept_(s, &tls);
  bool ok = fd >= 0;
  while (ok) {
    size_t got = 0;
    err = this->read_piece_(handle, buf, CHUNK, &got);
    if (err != storage::StorageError::STORAGE_ERROR_OK) {
      ok = false;
      break;
    }
    if (got == 0)
      break;
    ok = send_all_(fd, tls, buf, got);
  }
  this->await_([&handle](storage::CompletionCallback &&done) {
    return storage::global_storage_worker->end_read(handle, std::move(done));
  });
  this->give_buffer_();
  if (fd >= 0) {
    this->data_close_(fd, tls);
    this->reply_(s, ok ? "226 Done" : "426 Transfer aborted");
  }
}

void FtpServer::stor_(Session &s, const char *arg) {
  char full[PATH_MAX_LEN];
  const char *rel = nullptr;
  storage::PathStorage *ps = nullptr;
  if (!this->may_write_(s)) {
    this->reply_(s, "550 Read only");
    return;
  }
  if (!this->path_of_(s, arg, full) || (ps = this->resolve_(full, &rel)) == nullptr) {
    this->reply_(s, "553 Bad path");
    return;
  }
  uint8_t *buf = this->take_buffer_();
  if (buf == nullptr) {
    this->reply_(s, "451 No memory");
    return;
  }
  storage::StreamHandle handle{};
  storage::StorageError err = this->await_([ps, rel, &handle](storage::CompletionCallback &&done) {
    return storage::global_storage_worker->begin_write(ps, rel, &handle, std::move(done));
  });
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    this->give_buffer_();
    this->reply_(s, "553 Not writable");
    return;
  }
  this->reply_(s, "150 Receiving");
  Tls *tls = nullptr;
  const int fd = this->data_accept_(s, &tls);
  bool ok = fd >= 0;
  while (ok) {
    const ssize_t n = recv_(fd, tls, buf, CHUNK);
    if (n == 0)
      break;
    if (n < 0) {
      ok = false;
      break;
    }
    const size_t len = static_cast<size_t>(n);
    err = this->write_piece_(handle, buf, len);
    ok = err == storage::StorageError::STORAGE_ERROR_OK;
  }
  err = this->await_([&handle](storage::CompletionCallback &&done) {
    return storage::global_storage_worker->end_write(handle, std::move(done));
  });
  this->give_buffer_();
  this->note_changed_(full);
  if (fd >= 0) {
    this->data_close_(fd, tls);
    this->reply_(s, ok && err == storage::StorageError::STORAGE_ERROR_OK ? "226 Done" : "451 Write failed");
  }
}

bool FtpServer::login_(Session &s, const char *password) {
  s.logged = false;
  s.write = false;
  s.root[0] = '\0';
  const size_t len = strlen(s.name);
  if (this->pm_ == nullptr || len == 0 || len > package_manager::PackageManager::RECORD_NAME_MAX)
    return false;
  for (const char *c = s.name; *c != '\0'; c++) {
    if (!isalnum(static_cast<unsigned char>(*c)) && *c != '_' && *c != '-')
      return false;
  }
  char stored[256];
  const bool ok = this->pm_->record_get(USERS_PACKAGE, USERS_LIST, s.name, "password", stored, sizeof(stored)) >= 0 &&
                  strcmp(stored, password) == 0;
  memset(stored, 0, sizeof(stored));
  if (!ok)
    return false;
  char *limit = stored;
  if (this->pm_->record_get(USERS_PACKAGE, USERS_LIST, s.name, "root", limit, sizeof(stored)) > 0 &&
      strcmp(limit, "/") != 0) {
    const size_t limit_len = strlen(limit);
    if (limit[0] != '/' || strstr(limit, "/..") != nullptr || strstr(limit, "/./") != nullptr ||
        limit[limit_len - 1] == '/' || (limit_len >= 2 && strcmp(limit + limit_len - 2, "/.") == 0))
      return false;
    const int w = snprintf(s.root, sizeof(s.root), "%s%s", strcmp(this->root_, "/") == 0 ? "" : this->root_, limit);
    if (w <= 0 || w >= static_cast<int>(sizeof(s.root))) {
      s.root[0] = '\0';
      return false;
    }
  } else {
    snprintf(s.root, sizeof(s.root), "%s", this->root_);
  }
  char access[16];
  s.write = this->pm_->record_get(USERS_PACKAGE, USERS_LIST, s.name, "access", access, sizeof(access)) > 0 &&
            strcmp(access, "read_write") == 0;
  strcpy(s.cwd, "/");
  s.logged = true;
  return true;
}

void FtpServer::command_(Session &s, char *line) {
  char *arg = strchr(line, ' ');
  if (arg != nullptr) {
    *arg++ = '\0';
    while (*arg == ' ')
      arg++;
  }
  for (char *c = line; *c != '\0'; c++)
    *c = static_cast<char>(toupper(static_cast<unsigned char>(*c)));
  if (strcmp(line, "USER") == 0) {
    strncpy(s.name, arg != nullptr ? arg : "", sizeof(s.name) - 1);
    s.logged = false;
    s.write = false;
    this->reply_(s, "331 Password");
    return;
  }
  if (strcmp(line, "PASS") == 0) {
    this->reply_(s, this->login_(s, arg != nullptr ? arg : "") ? "230 Logged in" : "530 Login incorrect");
    return;
  }
  if (strcmp(line, "QUIT") == 0) {
    this->reply_(s, "221 Bye");
    this->close_session_(s);
    return;
  }
  if (strcmp(line, "FEAT") == 0) {
#ifdef USE_FTP_SERVER_TLS
    if (this->tls_ready_()) {
      this->reply_(s, "211-Features:\r\n AUTH TLS\r\n PBSZ\r\n PROT\r\n SIZE\r\n MDTM\r\n EPSV\r\n PASV\r\n MLSD\r\n REST "
                      "STREAM\r\n UTF8\r\n211 End");
      return;
    }
#endif
    this->reply_(s, "211-Features:\r\n SIZE\r\n MDTM\r\n EPSV\r\n PASV\r\n MLSD\r\n REST STREAM\r\n UTF8\r\n211 End");
    return;
  }
  if (strcmp(line, "AUTH") == 0) {
#ifdef USE_FTP_SERVER_TLS
    if (arg != nullptr && (strcasecmp(arg, "TLS") == 0 || strcasecmp(arg, "SSL") == 0) && this->tls_ready_() &&
        s.ctrl_tls == nullptr) {
      this->auth_tls_(s);
      return;
    }
#endif
    this->reply_(s, "431 TLS not available");
    return;
  }
  if (strcmp(line, "PBSZ") == 0) {
    this->reply_(s, "200 PBSZ=0");
    return;
  }
  if (strcmp(line, "PROT") == 0) {
    const bool want_p = arg != nullptr && (arg[0] == 'P' || arg[0] == 'p');
    const bool want_c = arg != nullptr && (arg[0] == 'C' || arg[0] == 'c');
    bool secured = false;
#ifdef USE_FTP_SERVER_TLS
    secured = s.ctrl_tls != nullptr;
#endif
    if (want_c) {
      s.prot_p = false;
      this->reply_(s, "200 PROT C");
    } else if (want_p && secured) {
      s.prot_p = true;
      this->reply_(s, "200 PROT P");
    } else {
      this->reply_(s, "536 Protection level not available");
    }
    return;
  }
  if (strcmp(line, "SYST") == 0) {
    this->reply_(s, "215 UNIX Type: L8");
    return;
  }
  if (strcmp(line, "NOOP") == 0 || strcmp(line, "OPTS") == 0) {
    this->reply_(s, "200 OK");
    return;
  }
  if (!s.logged) {
    this->reply_(s, "530 Not logged in");
    return;
  }
  char full[PATH_MAX_LEN];
  storage::FileStat st{};
  if (strcmp(line, "TYPE") == 0 || strcmp(line, "MODE") == 0 || strcmp(line, "STRU") == 0) {
    this->reply_(s, "200 OK");
  } else if (strcmp(line, "PWD") == 0 || strcmp(line, "XPWD") == 0) {
    char text[PATH_MAX_LEN + 32];
    snprintf(text, sizeof(text), "257 \"%s\"", s.cwd);
    this->reply_(s, text);
  } else if (strcmp(line, "CWD") == 0 || strcmp(line, "CDUP") == 0) {
    char next[PATH_MAX_LEN];
    const char *target = strcmp(line, "CDUP") == 0 ? ".." : arg;
    if (!this->path_of_(s, target, full) || this->stat_(full, &st) != storage::StorageError::STORAGE_ERROR_OK ||
        !st.is_dir) {
      this->reply_(s, "550 No such directory");
      return;
    }
    const char *root = s.root[0] != '\0' ? s.root : this->root_;
    const size_t root_len = strcmp(root, "/") == 0 ? 0 : strlen(root);
    snprintf(next, sizeof(next), "%s", full[root_len] != '\0' ? full + root_len : "/");
    strcpy(s.cwd, next);
    this->reply_(s, "250 OK");
  } else if (strcmp(line, "PASV") == 0) {
    this->pasv_(s, false);
  } else if (strcmp(line, "EPSV") == 0) {
    this->pasv_(s, true);
  } else if (strcmp(line, "REST") == 0) {
    s.rest = arg != nullptr ? strtoull(arg, nullptr, 10) : 0;
    this->reply_(s, "350 Restarting");
  } else if (strcmp(line, "LIST") == 0) {
    this->list_(s, arg, 0);
  } else if (strcmp(line, "NLST") == 0) {
    this->list_(s, arg, 1);
  } else if (strcmp(line, "MLSD") == 0) {
    this->list_(s, arg, 2);
  } else if (strcmp(line, "RETR") == 0) {
    this->retr_(s, arg);
  } else if (strcmp(line, "STOR") == 0) {
    this->stor_(s, arg);
  } else if (strcmp(line, "SIZE") == 0 || strcmp(line, "MDTM") == 0) {
    if (!this->path_of_(s, arg, full) || this->stat_(full, &st) != storage::StorageError::STORAGE_ERROR_OK ||
        st.is_dir) {
      this->reply_(s, "550 Not a file");
      return;
    }
    char text[64];
    if (line[0] == 'S') {
      snprintf(text, sizeof(text), "213 %llu", static_cast<unsigned long long>(st.size));
    } else {
      struct tm t {};
      const time_t mtime = static_cast<time_t>(st.mtime);
      gmtime_r(&mtime, &t);
      char when[16];
      strftime(when, sizeof(when), "%Y%m%d%H%M%S", &t);
      snprintf(text, sizeof(text), "213 %s", when);
    }
    this->reply_(s, text);
  } else if (strcmp(line, "DELE") == 0 || strcmp(line, "RMD") == 0 || strcmp(line, "MKD") == 0 ||
             strcmp(line, "XMKD") == 0 || strcmp(line, "XRMD") == 0) {
    if (!this->may_write_(s)) {
      this->reply_(s, "550 Read only");
      return;
    }
    if (!this->path_of_(s, arg, full)) {
      this->reply_(s, "501 Bad path");
      return;
    }
    const char op = line[0] == 'D' ? 'd' : strstr(line, "RMD") != nullptr ? 'r' : 'm';
    const storage::StorageError err = op == 'd'   ? this->remove_(full, false)
                                      : op == 'r' ? this->remove_dir_(full)
                                                  : this->make_dir_(full);
    this->reply_(s, err == storage::StorageError::STORAGE_ERROR_OK ? (op == 'm' ? "257 Created" : "250 OK")
                                                                   : "550 Failed");
  } else if (strcmp(line, "RNFR") == 0) {
    if (!this->may_write_(s) || !this->path_of_(s, arg, s.rnfr)) {
      this->reply_(s, "550 Not allowed");
      return;
    }
    this->reply_(s, "350 Ready");
  } else if (strcmp(line, "RNTO") == 0) {
    if (s.rnfr[0] == '\0' || !this->path_of_(s, arg, full)) {
      this->reply_(s, "503 RNFR first");
      return;
    }
    const storage::StorageError err = this->await_([this, &s, &full](storage::CompletionCallback &&done) {
      const char *from_rel = nullptr;
      const char *to_rel = nullptr;
      storage::PathStorage *from = this->resolve_(s.rnfr, &from_rel);
      storage::PathStorage *to = this->resolve_(full, &to_rel);
      if (from == nullptr || from != to)
        return storage::StorageError::STORAGE_ERROR_NOT_FOUND;
      return storage::global_storage_worker->async_rename(from, from_rel, to_rel, std::move(done));
    });
    // The worker notes the target's folder
    if (err == storage::StorageError::STORAGE_ERROR_OK)
      this->note_changed_(s.rnfr);
    s.rnfr[0] = '\0';
    this->reply_(s, err == storage::StorageError::STORAGE_ERROR_OK ? "250 OK" : "550 Failed");
  } else {
    this->reply_(s, "502 Not implemented");
  }
}

#ifdef USE_FTP_SERVER_TLS
static int tls_net_send(void *ctx, const unsigned char *buf, size_t len) {
  const ssize_t n = ::send(static_cast<int>(reinterpret_cast<intptr_t>(ctx)), buf, len, 0);
  if (n >= 0)
    return static_cast<int>(n);
  return errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_TIMEOUT : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

static int tls_net_recv(void *ctx, unsigned char *buf, size_t len) {
  const ssize_t n = ::recv(static_cast<int>(reinterpret_cast<intptr_t>(ctx)), buf, len, 0);
  if (n >= 0)
    return static_cast<int>(n);
  return errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_TIMEOUT : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

void FtpServer::tls_free_() {
  if (!this->tls_init_)
    return;
  this->tls_material_.free();
  mbedtls_ssl_config_free(&this->conf_);
#if MBEDTLS_VERSION_MAJOR < 4
  mbedtls_ctr_drbg_free(&this->drbg_);
  mbedtls_entropy_free(&this->entropy_);
#endif
  this->tls_init_ = false;
  this->tls_state_ = TlsState::NONE;
}

void FtpServer::start_tls_load_() {
  if (this->stop_.load())
    return;
  if (this->cert_store_ == nullptr || this->tls_name_[0] == '\0') {
    ESP_LOGE(TAG, "TLS needs a certificate name and the certificate store");
    this->tls_state_ = TlsState::FAILED;
    return;
  }
#ifdef USE_FTP_SERVER_CERT_STORE
  this->tls_free_();
  mbedtls_ssl_config_init(&this->conf_);
  this->tls_material_.init();
#if MBEDTLS_VERSION_MAJOR < 4
  mbedtls_ctr_drbg_init(&this->drbg_);
  mbedtls_entropy_init(&this->entropy_);
#endif
  this->tls_init_ = true;
  if (
#if MBEDTLS_VERSION_MAJOR < 4
      mbedtls_ctr_drbg_seed(&this->drbg_, mbedtls_entropy_func, &this->entropy_, nullptr, 0) != 0 ||
#endif
      mbedtls_ssl_config_defaults(&this->conf_, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM,
                                  MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
    ESP_LOGE(TAG, "TLS config failed");
    this->tls_state_ = TlsState::FAILED;
    return;
  }
#if MBEDTLS_VERSION_MAJOR < 4
  mbedtls_ssl_conf_rng(&this->conf_, mbedtls_ctr_drbg_random, &this->drbg_);
#endif
  mbedtls_ssl_conf_authmode(&this->conf_, MBEDTLS_SSL_VERIFY_NONE);
  const size_t len = strlen(this->tls_name_);
  const cert_store::TlsRefs refs{cert_store::CertRef{},
                                 cert_store::CertRef{cert_store::CertSource::NAMED, this->tls_name_, len},
                                 cert_store::CertRef{cert_store::CertSource::NAMED, this->tls_name_, len}};
  this->tls_state_ = TlsState::LOADING;
  this->cert_store_->apply_async(&this->conf_, &this->tls_material_, refs,
#if MBEDTLS_VERSION_MAJOR < 4
                                 mbedtls_ctr_drbg_random, &this->drbg_,
#else
                                 nullptr, nullptr,
#endif
                                 [this](storage::StorageError err) {
                                   if (err == storage::StorageError::STORAGE_ERROR_NOT_READY && !this->stop_.load()) {
                                     this->tls_state_ = TlsState::NONE;
                                     this->cert_store_->when_idle(this, [this]() { this->start_tls_load_(); });
                                     return;
                                   }
                                   if (err != storage::StorageError::STORAGE_ERROR_OK) {
                                     ESP_LOGE(TAG, "Certificate '%s' not applied", this->tls_name_);
                                     this->tls_state_ = TlsState::FAILED;
                                     return;
                                   }
                                   this->tls_state_ = TlsState::READY;
                                   ESP_LOGI(TAG, "FTPS ready");
                                 });
#endif
}

FtpServer::Tls *FtpServer::tls_accept_(int fd) {
  void *mem = RAMAllocator<Tls>(RAMAllocator<Tls>::ALLOC_EXTERNAL).allocate(1);
  if (mem == nullptr)
    return nullptr;
  Tls *tls = static_cast<Tls *>(mem);
  mbedtls_ssl_init(tls);
  struct timeval tv {};
  tv.tv_sec = DATA_TIMEOUT_S;
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  bool ok = mbedtls_ssl_setup(tls, &this->conf_) == 0;
  if (ok) {
    mbedtls_ssl_set_bio(tls, reinterpret_cast<void *>(static_cast<intptr_t>(fd)), tls_net_send, tls_net_recv, nullptr);
    ok = mbedtls_ssl_handshake(tls) == 0;
  }
  if (!ok) {
    mbedtls_ssl_free(tls);
    RAMAllocator<Tls>(RAMAllocator<Tls>::ALLOC_EXTERNAL).deallocate(tls, 1);
    return nullptr;
  }
  return tls;
}

void FtpServer::tls_close_(Tls *&tls) {
  if (tls == nullptr)
    return;
  mbedtls_ssl_close_notify(tls);
  mbedtls_ssl_free(tls);
  RAMAllocator<Tls>(RAMAllocator<Tls>::ALLOC_EXTERNAL).deallocate(tls, 1);
  tls = nullptr;
}

void FtpServer::auth_tls_(Session &s) {
  this->reply_(s, "234 AUTH TLS OK");
  Tls *tls = this->tls_accept_(s.ctrl);
  struct timeval none {};
  ::setsockopt(s.ctrl, SOL_SOCKET, SO_RCVTIMEO, &none, sizeof(none));
  if (tls == nullptr) {
    ESP_LOGW(TAG, "TLS handshake failed");
    this->close_session_(s);
    return;
  }
  s.ctrl_tls = tls;
  s.logged = false;
  s.write = false;
  s.line_len = 0;
}
#endif

#ifdef USE_FTP_TFTP_SERVER
static constexpr uint16_t TFTP_RRQ = 1;
static constexpr uint16_t TFTP_WRQ = 2;
static constexpr uint16_t TFTP_DATA = 3;
static constexpr uint16_t TFTP_ACK = 4;
static constexpr uint16_t TFTP_ERROR = 5;
static constexpr size_t TFTP_BLOCK = 512;
static constexpr int TFTP_RETRIES = 5;

static uint16_t get16(const uint8_t *p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
static void put16(uint8_t *p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v >> 8);
  p[1] = static_cast<uint8_t>(v);
}

void FtpServer::tftp_error_(int fd, const void *to, uint32_t to_len, uint16_t code, const char *text) {
  uint8_t pkt[64];
  put16(pkt, TFTP_ERROR);
  put16(pkt + 2, code);
  const size_t n = std::min<size_t>(strlen(text), sizeof(pkt) - 5);
  std::memcpy(pkt + 4, text, n);
  pkt[4 + n] = 0;
  ::sendto(fd, pkt, 5 + n, 0, static_cast<const sockaddr *>(to), to_len);
}

void FtpServer::tftp_request_() {
  uint8_t req[TFTP_BLOCK + 4];
  struct sockaddr_in from {};
  socklen_t from_len = sizeof(from);
  const ssize_t n = ::recvfrom(this->tftp_fd_, req, sizeof(req) - 1, 0, reinterpret_cast<sockaddr *>(&from), &from_len);
  if (n < 4)
    return;
  req[n] = 0;
  const uint16_t op = get16(req);
  const char *name = reinterpret_cast<const char *>(req + 2);
  int fd = -1;
  if (!this->open_listener_(&fd, 0, SOCK_DGRAM))
    return;
  struct timeval tv {};
  tv.tv_sec = 2;
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  Session root{};
  strcpy(root.cwd, "/");
  char full[PATH_MAX_LEN];
  if (!this->path_of_(root, name, full)) {
    this->tftp_error_(fd, &from, from_len, 2, "Bad path");
  } else if (op == TFTP_RRQ) {
    this->tftp_send_file_(fd, &from, from_len, full);
  } else if (op == TFTP_WRQ && this->tftp_write_) {
    this->tftp_receive_file_(fd, &from, from_len, full);
  } else {
    this->tftp_error_(fd, &from, from_len, op == TFTP_WRQ ? 2 : 4, op == TFTP_WRQ ? "Read only" : "Illegal operation");
  }
  ::close(fd);
}

void FtpServer::tftp_send_file_(int fd, const void *to, uint32_t to_len, const char *full) {
  const char *rel = nullptr;
  storage::PathStorage *ps = this->resolve_(full, &rel);
  uint8_t *buf = ps != nullptr ? this->take_buffer_() : nullptr;
  if (buf == nullptr) {
    this->tftp_error_(fd, to, to_len, 1, "Not found");
    return;
  }
  storage::StreamHandle handle{};
  if (this->await_([ps, rel, &handle](storage::CompletionCallback &&done) {
        return storage::global_storage_worker->begin_read(ps, rel, &handle, std::move(done));
      }) != storage::StorageError::STORAGE_ERROR_OK) {
    this->give_buffer_();
    this->tftp_error_(fd, to, to_len, 1, "Not found");
    return;
  }
  uint16_t block = 0;
  bool more = true;
  while (more) {
    size_t got = 0;
    if (this->read_piece_(handle, buf + 4, TFTP_BLOCK, &got) != storage::StorageError::STORAGE_ERROR_OK)
      break;
    more = got == TFTP_BLOCK;
    block++;
    put16(buf, TFTP_DATA);
    put16(buf + 2, block);
    bool acked = false;
    for (int attempt = 0; attempt < TFTP_RETRIES && !acked; attempt++) {
      ::sendto(fd, buf, 4 + got, 0, static_cast<const sockaddr *>(to), to_len);
      uint8_t ack[8];
      const ssize_t n = ::recv(fd, ack, sizeof(ack), 0);
      acked = n >= 4 && get16(ack) == TFTP_ACK && get16(ack + 2) == block;
    }
    if (!acked)
      break;
  }
  this->await_([&handle](storage::CompletionCallback &&done) {
    return storage::global_storage_worker->end_read(handle, std::move(done));
  });
  this->give_buffer_();
}

void FtpServer::tftp_receive_file_(int fd, const void *to, uint32_t to_len, const char *full) {
  const char *rel = nullptr;
  storage::PathStorage *ps = this->resolve_(full, &rel);
  uint8_t *buf = ps != nullptr ? this->take_buffer_() : nullptr;
  if (buf == nullptr) {
    this->tftp_error_(fd, to, to_len, 2, "Not writable");
    return;
  }
  storage::StreamHandle handle{};
  if (this->await_([ps, rel, &handle](storage::CompletionCallback &&done) {
        return storage::global_storage_worker->begin_write(ps, rel, &handle, std::move(done));
      }) != storage::StorageError::STORAGE_ERROR_OK) {
    this->give_buffer_();
    this->tftp_error_(fd, to, to_len, 2, "Not writable");
    return;
  }
  uint8_t ack[4];
  put16(ack, TFTP_ACK);
  uint16_t block = 0;
  uint32_t total = 0;
  bool done = false;
  while (!done) {
    put16(ack + 2, block);
    ssize_t n = -1;
    for (int attempt = 0; attempt < TFTP_RETRIES; attempt++) {
      ::sendto(fd, ack, 4, 0, static_cast<const sockaddr *>(to), to_len);
      n = ::recv(fd, buf, 4 + TFTP_BLOCK, 0);
      if (n >= 4 && get16(buf) == TFTP_DATA && get16(buf + 2) == static_cast<uint16_t>(block + 1))
        break;
      n = -1;
    }
    if (n < 4)
      break;
    block++;
    const size_t len = static_cast<size_t>(n - 4);
    total += len;
    if (total > this->tftp_max_) {
      this->tftp_error_(fd, to, to_len, 3, "Too large");
      break;
    }
    if (len != 0 && this->write_piece_(handle, buf + 4, len) != storage::StorageError::STORAGE_ERROR_OK) {
      this->tftp_error_(fd, to, to_len, 3, "Write failed");
      break;
    }
    if (len < TFTP_BLOCK) {
      put16(ack + 2, block);
      ::sendto(fd, ack, 4, 0, static_cast<const sockaddr *>(to), to_len);
      done = true;
    }
  }
  this->await_([&handle](storage::CompletionCallback &&cb) {
    return storage::global_storage_worker->end_write(handle, std::move(cb));
  });
  this->give_buffer_();
  this->note_changed_(full);
}
#endif

}

#endif
