#include "ftp_client.h"

#if defined(USE_SOCKET_IMPL_BSD_SOCKETS) || defined(USE_SOCKET_IMPL_LWIP_SOCKETS) || defined(USE_SOCKET_IMPL_LWIP_TCP)

#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/string_ref.h"
#include "esphome/components/network/util.h"
#ifdef USE_STORAGE_WORKER
#include "esphome/components/storage/storage_worker.h"
#endif
#ifdef USE_FTP_CLIENT_TLS
#include "esp_crt_bundle.h"
#endif

// DNS: ESPHome has no portable resolver, so use each socket backend's own facility (same choice
// the other network components make). bsd_sockets and lwip_sockets provide getaddrinfo; lwip_tcp
// (esp8266 / rp2) has no socket layer, so it uses lwip's raw resolver dns_gethostbyname_addrtype,
// exactly like mqtt.
#if defined(USE_SOCKET_IMPL_BSD_SOCKETS)
#include <netdb.h>
#elif defined(USE_SOCKET_IMPL_LWIP_SOCKETS)
#include "lwip/netdb.h"
#elif defined(USE_SOCKET_IMPL_LWIP_TCP)
#include "esphome/components/network/ip_address.h"
#include "lwip/dns.h"
#endif

#include <sys/time.h>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <new>

namespace esphome {
namespace ftp {

static const char *const TAG = "ftp";

static constexpr uint32_t FTP_TIMEOUT_MS = 10000;
static constexpr uint32_t FTP_INLINE_MOUNT_MIN_INTERVAL_MS = 3000;

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

static const char *basename_of(const std::string &path) {
  size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? path.c_str() : path.c_str() + slash + 1;
}

static void fill_name(storage::FileStat *out, const char *name) {
  strncpy(out->name, name, storage::STORAGE_NAME_MAX);
  out->name[storage::STORAGE_NAME_MAX] = '\0';
}

static void configure_socket(socket::Socket *sock) {
  struct timeval tv;
  tv.tv_sec = FTP_TIMEOUT_MS / 1000;
  tv.tv_usec = (FTP_TIMEOUT_MS % 1000) * 1000;
  sock->setsockopt(SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  sock->setsockopt(SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  sock->setblocking(true);
}

#if defined(USE_SOCKET_IMPL_LWIP_TCP)
namespace {
struct FtpDnsResult {
  volatile bool done{false};
  volatile bool ok{false};
  ip_addr_t addr{};
};
// The lwip DNS callback prototype gained a const on the ip_addr_t across lwip versions.
#if defined(USE_ESP8266) && LWIP_VERSION_MAJOR == 1
void ftp_dns_found(const char *name, ip_addr_t *ipaddr, void *arg) {
#else
void ftp_dns_found(const char *name, const ip_addr_t *ipaddr, void *arg) {
#endif
  (void) name;
  auto *r = (FtpDnsResult *) arg;
  if (ipaddr != nullptr) {
    r->addr = *ipaddr;
    r->ok = true;
  }
  r->done = true;
}
}  // namespace
#endif  // USE_SOCKET_IMPL_LWIP_TCP

// ---------------------------------------------------------------------------
// Component lifecycle
// ---------------------------------------------------------------------------

void FTPClient::setup() {
  if (storage::global_storage_registry != nullptr &&
      storage::global_storage_registry->register_storage(this) != storage::StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG, "%s: storage registration failed", this->mount_);
    return;
  }
#ifdef USE_FTP_CLIENT_TLS
  if (this->auth_tls_) {
    this->start_tls_load_();
    return;
  }
#endif
  this->start_mount_();
}

void FTPClient::start_mount_() {
  if (this->stopping_.load() || !this->auto_connect_ || this->connected_ || this->mount_on_worker_.load() ||
      !network::is_connected())
    return;
#ifdef USE_STORAGE_WORKER
  if (storage::global_storage_worker != nullptr) {
    this->mount_on_worker_ = true;
    const storage::StorageError submitted = storage::global_storage_worker->async_mount(
        this, [this](storage::StorageError) {
          this->mount_on_worker_ = false;
          if (this->stopping_.load() && this->idle_fn_ != nullptr)
            this->idle_fn_(this->idle_ctx_, this);
        });
    if (submitted == storage::StorageError::STORAGE_ERROR_OK)
      return;
    this->mount_on_worker_ = false;
  }
#endif
  ESP_LOGW(TAG, "No storage worker, mount not started");
}

bool FTPClient::stop(bool wait) {
  this->stopping_ = true;
#ifdef USE_FTP_CLIENT_CERT_STORE
  if (this->cert_store_ != nullptr)
    this->cert_store_->cancel_idle(this);
#endif
#ifdef USE_FTP_CLIENT_TLS
  if (wait && this->tls_state_.load() == TlsState::LOADING)
    return false;
#endif
  if (storage::global_storage_registry != nullptr)
    storage::global_storage_registry->unregister_storage(this);
  if (wait && this->mount_on_worker_.load())
    return false;
#ifdef USE_FTP_TFTP_CLIENT
  this->tftp_close_();
#endif
  this->control_close_();
  this->connected_ = false;
#ifdef USE_FTP_CLIENT_TLS
  this->tls_free_();
#endif
  return true;
}

void FTPClient::dump_config() {
  ESP_LOGCONFIG(TAG, "FTP client:");
  ESP_LOGCONFIG(TAG, "  Server: %s:%u", this->server_.c_str(), this->port_);
  ESP_LOGCONFIG(TAG, "  Username: %s", this->username_.c_str());
  // Password is a secret -- never logged, same as the wifi password.
  ESP_LOGCONFIG(TAG, "  Mount path: %s", this->get_mount_path());
  ESP_LOGCONFIG(TAG, "  Auto connect: %s", YESNO(this->auto_connect_));
  ESP_LOGCONFIG(TAG, "  Status: %s", this->connected_ ? "connected" : "disconnected");
}

// ---------------------------------------------------------------------------
// Connection lifecycle
// ---------------------------------------------------------------------------

bool FTPClient::ensure_connected_() {
  if (this->connected_) {
    if (this->control_ != nullptr && this->control_->alive())
      return true;
    this->control_lost_();
  }
  // Rate-limited inline connect so a dead server does not turn every action into a fresh
  // stack of socket timeouts (mirrors nfs_client::ensure_mounted_).
  uint32_t now = millis();
  if (now - this->last_inline_mount_ms_ < FTP_INLINE_MOUNT_MIN_INTERVAL_MS)
    return false;
  this->last_inline_mount_ms_ = now;
  return this->do_connect_() == storage::StorageError::STORAGE_ERROR_OK;
}

std::unique_ptr<socket::Socket> FTPClient::open_tcp_(const std::string &host, uint16_t port) {
#if defined(USE_SOCKET_IMPL_BSD_SOCKETS) || defined(USE_SOCKET_IMPL_LWIP_SOCKETS)
  // getaddrinfo path (bsd_sockets / lwip_sockets). Resolves hostnames and numeric IPs alike,
  // so it also connects the PASV data address.
  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_INET;  // IPv4 only for now
  hints.ai_socktype = SOCK_STREAM;

  char port_str[8];
  snprintf(port_str, sizeof(port_str), "%u", port);

  struct addrinfo *res = nullptr;
  if (getaddrinfo(host.c_str(), port_str, &hints, &res) != 0 || res == nullptr) {
    ESP_LOGW(TAG, "DNS/resolve failed for %s", host.c_str());
    return nullptr;
  }

  std::unique_ptr<socket::Socket> sock = socket::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
  if (sock == nullptr) {
    freeaddrinfo(res);
    return nullptr;
  }
  configure_socket(sock.get());
  int rc = sock->connect(res->ai_addr, res->ai_addrlen);
  freeaddrinfo(res);
  return rc == 0 ? std::move(sock) : nullptr;

#elif defined(USE_SOCKET_IMPL_LWIP_TCP)
  // lwip raw resolver path (esp8266 / rp2): no getaddrinfo, so resolve with lwip's own DNS.
  FtpDnsResult dns;
  err_t err;
  {
    LwIPLock lock;
#if USE_NETWORK_IPV6
    err = dns_gethostbyname_addrtype(host.c_str(), &dns.addr, ftp_dns_found, &dns, LWIP_DNS_ADDRTYPE_IPV6_IPV4);
#else
    err = dns_gethostbyname_addrtype(host.c_str(), &dns.addr, ftp_dns_found, &dns, LWIP_DNS_ADDRTYPE_IPV4);
#endif
  }
  if (err == ERR_OK) {
    dns.ok = true;
    dns.done = true;
  } else if (err == ERR_INPROGRESS) {
    uint32_t start = millis();
    while (!dns.done && millis() - start < FTP_TIMEOUT_MS) {
      delay(1);
      App.feed_wdt();
    }
  } else {
    ESP_LOGW(TAG, "DNS/resolve failed for %s", host.c_str());
    return nullptr;
  }
  if (!dns.ok) {
    ESP_LOGW(TAG, "DNS/resolve failed for %s", host.c_str());
    return nullptr;
  }

  network::IPAddress ip(&dns.addr);
  char ip_buf[network::IP_ADDRESS_BUFFER_SIZE];
  ip.str_to(ip_buf);

  struct sockaddr_storage ss;
  socklen_t sl = socket::set_sockaddr((struct sockaddr *) &ss, sizeof(ss), ip_buf, port);
  std::unique_ptr<socket::Socket> sock = socket::socket_ip(SOCK_STREAM, 0);
  if (sock == nullptr)
    return nullptr;
  configure_socket(sock.get());
  return sock->connect((struct sockaddr *) &ss, sl) == 0 ? std::move(sock) : nullptr;

#else
  return nullptr;
#endif
}

// Wraps an ESPHome socket so the FTP protocol code reads/writes the same way whether or not the
// connection is TLS. TLS is mbedTLS and only exists on ESP-IDF.
ssize_t FtpStream::read(void *buf, size_t len) {
#ifdef USE_FTP_CLIENT_TLS
  if (this->tls_) {
    int ret = mbedtls_ssl_read(&this->ssl_, static_cast<unsigned char *>(buf), len);
    if (ret > 0)
      return ret;
    if (ret == 0 || ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
      return 0;  // clean EOF
    if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
      errno = EAGAIN;
      return -1;
    }
    return -1;
  }
#endif
  if (this->sock_ == nullptr)
    return -1;
  return this->sock_->read(buf, len);
}

ssize_t FtpStream::write(const void *buf, size_t len) {
#ifdef USE_FTP_CLIENT_TLS
  if (this->tls_) {
    int ret = mbedtls_ssl_write(&this->ssl_, static_cast<const unsigned char *>(buf), len);
    if (ret >= 0)
      return ret;
    if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
      errno = EAGAIN;
      return -1;
    }
    return -1;
  }
#endif
  if (this->sock_ == nullptr)
    return -1;
  return this->sock_->write(buf, len);
}

bool FtpStream::alive() {
  if (this->sock_ == nullptr)
    return false;
  char ch;
  this->sock_->setblocking(false);
  errno = 0;
  const ssize_t n = this->read(&ch, 1);
  const int err = errno;
  this->sock_->setblocking(true);
  return n < 0 && (err == EAGAIN || err == EWOULDBLOCK);
}

void FtpStream::close() {
#ifdef USE_FTP_CLIENT_TLS
  if (this->tls_) {
    mbedtls_ssl_close_notify(&this->ssl_);
    mbedtls_ssl_free(&this->ssl_);
    this->tls_ = false;
  }
#endif
  this->sock_.reset();
}

#ifdef USE_FTP_CLIENT_TLS
int FtpStream::bio_send_(void *ctx, const unsigned char *buf, size_t len) {
  auto *sock = static_cast<socket::Socket *>(ctx);
  ssize_t n = sock->write(buf, len);
  if (n > 0)
    return static_cast<int>(n);
  if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
    return MBEDTLS_ERR_SSL_WANT_WRITE;
  return -1;
}

int FtpStream::bio_recv_(void *ctx, unsigned char *buf, size_t len) {
  auto *sock = static_cast<socket::Socket *>(ctx);
  ssize_t n = sock->read(buf, len);
  if (n > 0)
    return static_cast<int>(n);
  if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
    return MBEDTLS_ERR_SSL_WANT_READ;
  return -1;
}

bool FtpStream::start_tls(mbedtls_ssl_config *conf, const char *hostname) {
  if (this->sock_ == nullptr)
    return false;
  mbedtls_ssl_init(&this->ssl_);
  if (mbedtls_ssl_setup(&this->ssl_, conf) != 0) {
    mbedtls_ssl_free(&this->ssl_);
    return false;
  }
  mbedtls_ssl_set_hostname(&this->ssl_, hostname);
  mbedtls_ssl_set_bio(&this->ssl_, this->sock_.get(), &FtpStream::bio_send_, &FtpStream::bio_recv_, nullptr);
  const uint32_t start = millis();
  while (true) {
    int ret = mbedtls_ssl_handshake(&this->ssl_);
    if (ret == 0)
      break;
    if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
      mbedtls_ssl_free(&this->ssl_);
      return false;
    }
    if (millis() - start > FTP_TIMEOUT_MS) {
      mbedtls_ssl_free(&this->ssl_);
      return false;
    }
    delay(1);
    App.feed_wdt();
  }
  this->tls_ = true;
  return true;
}
#endif

// Wraps a freshly connected socket in a stream (or nullptr if the connect failed).
static std::unique_ptr<FtpStream> make_ftp_stream(std::unique_ptr<socket::Socket> sock) {
  if (sock == nullptr)
    return nullptr;
  auto stream = std::unique_ptr<FtpStream>(new FtpStream());  // NOLINT(cppcoreguidelines-owning-memory)
  stream->set_socket(std::move(sock));
  return stream;
}

#ifdef USE_FTP_CLIENT_TLS
static cert_store::CertRef named_ref(const char *name) {
  if (name == nullptr || name[0] == '\0')
    return cert_store::CertRef{};
  return cert_store::CertRef{cert_store::CertSource::NAMED, name, strlen(name)};
}

void FTPClient::set_tls_names(const char *ca, const char *client) {
  std::strncpy(this->tls_ca_name_, ca != nullptr ? ca : "", sizeof(this->tls_ca_name_) - 1);
  std::strncpy(this->tls_client_name_, client != nullptr ? client : "", sizeof(this->tls_client_name_) - 1);
  this->tls_refs_.ca = named_ref(this->tls_ca_name_);
  this->tls_refs_.cert = named_ref(this->tls_client_name_);
  this->tls_refs_.key = named_ref(this->tls_client_name_);
}

void FTPClient::tls_free_() {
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

void FTPClient::start_tls_load_() {
  if (this->stopping_.load())
    return;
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
      mbedtls_ssl_config_defaults(&this->conf_, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                  MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
    ESP_LOGE(TAG, "TLS config failed");
    this->tls_state_ = TlsState::FAILED;
    return;
  }
#if MBEDTLS_VERSION_MAJOR < 4
  mbedtls_ssl_conf_rng(&this->conf_, mbedtls_ctr_drbg_random, &this->drbg_);
#endif
  mbedtls_ssl_conf_authmode(&this->conf_, MBEDTLS_SSL_VERIFY_REQUIRED);
  if (this->cert_store_ == nullptr) {
    if (this->tls_refs_.ca.source != cert_store::CertSource::NONE ||
        this->tls_refs_.cert.source != cert_store::CertSource::NONE) {
      ESP_LOGE(TAG, "Certificate names set, the certificate store is not installed");
      this->tls_state_ = TlsState::FAILED;
      return;
    }
    if (esp_crt_bundle_attach(&this->conf_) != ESP_OK) {
      ESP_LOGE(TAG, "Certificate bundle not attached");
      this->tls_state_ = TlsState::FAILED;
      return;
    }
    this->tls_state_ = TlsState::READY;
    this->start_mount_();
    return;
  }
#ifdef USE_FTP_CLIENT_CERT_STORE
  this->tls_state_ = TlsState::LOADING;
  this->cert_store_->apply_async(&this->conf_, &this->tls_material_, this->tls_refs_,
#if MBEDTLS_VERSION_MAJOR < 4
                                 mbedtls_ctr_drbg_random, &this->drbg_,
#else
                                 nullptr, nullptr,
#endif
                                 [this](storage::StorageError err) {
                                   if (err == storage::StorageError::STORAGE_ERROR_NOT_READY && !this->stopping_.load()) {
                                     this->tls_state_ = TlsState::NONE;
                                     this->cert_store_->when_idle(this, [this]() { this->start_tls_load_(); });
                                     return;
                                   }
                                   if (this->stopping_.load()) {
                                     this->tls_state_ = TlsState::NONE;
                                     if (this->idle_fn_ != nullptr)
                                       this->idle_fn_(this->idle_ctx_, this);
                                     return;
                                   }
                                   if (err != storage::StorageError::STORAGE_ERROR_OK) {
                                     ESP_LOGE(TAG, "Certificates not applied");
                                     this->tls_state_ = TlsState::FAILED;
                                     return;
                                   }
                                   this->tls_state_ = TlsState::READY;
                                   this->start_mount_();
                                 });
#endif
}
#endif

storage::StorageError FTPClient::do_connect_() {
  if (this->connected_)
    return storage::StorageError::STORAGE_ERROR_OK;
  if (!network::is_connected())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;

#ifdef USE_FTP_CLIENT_TLS
  if (this->auth_tls_ && this->tls_state_.load() != TlsState::READY)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
#endif

  this->control_ = make_ftp_stream(this->open_tcp_(this->server_, this->port_));
  if (this->control_ == nullptr) {
    ESP_LOGW(TAG, "Control connection to %s:%u failed", this->server_.c_str(), this->port_);
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  }

  // Greeting
  if (this->read_reply_(nullptr) != 220) {
    ESP_LOGW(TAG, "No 220 greeting");
    this->control_close_();
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  }

#ifdef USE_FTP_CLIENT_TLS
  // FTPS (AUTH TLS): upgrade the already-open control channel before logging in.
  if (this->auth_tls_) {
    if (this->send_cmd_("AUTH TLS") != 234) {
      ESP_LOGW(TAG, "AUTH TLS refused");
      this->control_close_();
      return storage::StorageError::STORAGE_ERROR_NOT_READY;
    }
    if (!this->control_->start_tls(&this->conf_, this->server_.c_str())) {
      ESP_LOGW(TAG, "Control TLS handshake failed");
      this->control_close_();
      return storage::StorageError::STORAGE_ERROR_NOT_READY;
    }
  }
#endif

  int c = this->send_cmd_("USER " + this->username_);
  if (c == 331) {
    c = this->send_cmd_("PASS " + this->password_);
  }
  if (c != 230) {
    ESP_LOGW(TAG, "Login failed (code %d)", c);
    this->control_close_();
    return storage::StorageError::STORAGE_ERROR_PERMISSION_DENIED;
  }

#ifdef USE_FTP_CLIENT_TLS
  // Protect the data channel too: PBSZ 0 then PROT P, so every PASV transfer is TLS.
  if (this->auth_tls_) {
    this->send_cmd_("PBSZ 0");
    if (this->send_cmd_("PROT P") != 200) {
      ESP_LOGW(TAG, "PROT P refused -- refusing a cleartext data channel");
      this->control_close_();
      return storage::StorageError::STORAGE_ERROR_NOT_READY;
    }
  }
#endif

  // Binary transfers.
  if (this->send_cmd_("TYPE I") < 0)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;

  this->connected_ = true;
  ESP_LOGI(TAG, "Connected to %s:%u as %s", this->server_.c_str(), this->port_, this->username_.c_str());
  return storage::StorageError::STORAGE_ERROR_OK;
}

void FTPClient::do_disconnect_() {
  if (this->control_ != nullptr) {
    this->send_cmd_("QUIT");
    this->control_close_();
  }
  this->connected_ = false;
}

void FTPClient::control_close_() { this->control_.reset(); }

int FTPClient::control_lost_() {
  if (this->connected_)
    ESP_LOGW(TAG, "Connection to %s:%u lost", this->server_.c_str(), this->port_);
  this->control_close_();
  this->connected_ = false;
  return -1;
}

// ---------------------------------------------------------------------------
// FTP control protocol
// ---------------------------------------------------------------------------

int FTPClient::read_reply_(std::string *text) {
  if (this->control_ == nullptr)
    return -1;
  int code = -1;
  bool have_code = false;
  uint32_t start = millis();

  while (true) {
    std::string line;
    // Read one CRLF-terminated line.
    while (true) {
      char ch;
      ssize_t n = this->control_->read(&ch, 1);
      if (n == 1) {
        if (ch == '\n')
          break;
        if (ch != '\r')
          line.push_back(ch);
        continue;
      }
      if (n == 0)
        return this->control_lost_();
      if (millis() - start > FTP_TIMEOUT_MS)
        return this->control_lost_();
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        delay(1);
        App.feed_wdt();
        continue;
      }
      return this->control_lost_();
    }

    if (text != nullptr) {
      *text += line;
      text->push_back('\n');
    }

    if (line.size() >= 3 && isdigit((unsigned char) line[0]) && isdigit((unsigned char) line[1]) &&
        isdigit((unsigned char) line[2])) {
      int this_code = (line[0] - '0') * 100 + (line[1] - '0') * 10 + (line[2] - '0');
      char sep = line.size() >= 4 ? line[3] : ' ';
      if (!have_code) {
        code = this_code;
        have_code = true;
        if (sep != '-')
          return code;  // single-line reply
        // else: multi-line, keep reading until the terminating "code " line
      } else if (this_code == code && sep == ' ') {
        return code;  // end of multi-line reply
      }
    }
    // Non-code or intermediate continuation line: keep going.
  }
}

int FTPClient::send_cmd_(const std::string &cmd, std::string *reply_text) {
  if (this->control_ == nullptr)
    return -1;
  std::string line = cmd + "\r\n";
  if (!this->send_all_(this->control_.get(), reinterpret_cast<const uint8_t *>(line.data()), line.size()))
    return this->control_lost_();
  return this->read_reply_(reply_text);
}

bool FTPClient::send_all_(FtpStream *stream, const uint8_t *data, size_t len) {
  if (stream == nullptr)
    return false;
  size_t sent = 0;
  uint32_t start = millis();
  while (sent < len) {
    ssize_t n = stream->write(data + sent, len - sent);
    if (n > 0) {
      sent += (size_t) n;
      continue;
    }
    if (millis() - start > FTP_TIMEOUT_MS)
      return false;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      delay(1);
      App.feed_wdt();
      continue;
    }
    return false;
  }
  return true;
}

std::unique_ptr<FtpStream> FTPClient::open_pasv_data_() {
  std::string text;
  if (this->send_cmd_("PASV", &text) != 227)
    return nullptr;

  // "227 Entering Passive Mode (h1,h2,h3,h4,p1,p2)"
  size_t open = text.find('(');
  if (open == std::string::npos)
    return nullptr;
  int v[6] = {0};
  if (sscanf(text.c_str() + open + 1, "%d,%d,%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6)
    return nullptr;

  char ip[16];
  snprintf(ip, sizeof(ip), "%d.%d.%d.%d", v[0], v[1], v[2], v[3]);
  uint16_t port = (uint16_t) ((v[4] << 8) | v[5]);
  // open_tcp_ resolves the dotted-quad numerically, so it doubles as the data connector.
  auto stream = make_ftp_stream(this->open_tcp_(ip, port));
#ifdef USE_FTP_CLIENT_TLS
  // After PROT P the data channel is TLS too; verify against the server name, not the PASV IP.
  if (stream != nullptr && this->auth_tls_ &&
      !stream->start_tls(&this->conf_, this->server_.c_str())) {
    ESP_LOGW(TAG, "Data TLS handshake failed");
    return nullptr;
  }
#endif
  return stream;
}

std::string FTPClient::remote_path_(const char *vfs_path) const {
  std::string full(vfs_path == nullptr ? "" : vfs_path);
  const char *mp = this->get_mount_path();
  if (mp != nullptr) {
    size_t mp_len = strlen(mp);
    if (full.compare(0, mp_len, mp) == 0)
      full.erase(0, mp_len);
  }
  if (full.empty())
    full = "/";
  else if (full[0] != '/')
    full.insert(full.begin(), '/');
  if (!this->base_.empty())
    full = full == "/" ? this->base_ : this->base_ + full;
  return full;
}

// ---------------------------------------------------------------------------
// MountableStorage
// ---------------------------------------------------------------------------

storage::StorageError FTPClient::mount() {
#ifdef USE_FTP_TFTP_CLIENT
  if (this->tftp_)
    return this->tftp_mount_();
#endif
  return this->do_connect_();
}

storage::StorageError FTPClient::unmount() {
#ifdef USE_FTP_TFTP_CLIENT
  if (this->tftp_) {
    this->tftp_close_();
    this->connected_ = false;
    return storage::StorageError::STORAGE_ERROR_OK;
  }
#endif
  this->do_disconnect_();
  return storage::StorageError::STORAGE_ERROR_OK;
}

// ---------------------------------------------------------------------------
// Storage / NetworkStorage
// ---------------------------------------------------------------------------

storage::StorageError FTPClient::get_info(storage::StorageInfo *info) {
  info->id = this->get_mount_path();
  info->name = this->server_.c_str();
  info->kind = "ftp";
  info->total_bytes = 0;  // FTP has no portable "df"
  info->free_bytes = 0;
  info->block_size = 512;
  info->is_mounted = this->connected_;
  info->is_removable = true;
  info->is_read_only = false;
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError FTPClient::read_chunk(const char *path, uint8_t *buf, uint64_t offset, size_t len,
                                            size_t *bytes_transferred) {
  *bytes_transferred = 0;
#ifdef USE_FTP_TFTP_CLIENT
  if (this->tftp_)
    return this->tftp_read_(path, buf, offset, len, bytes_transferred);
#endif
  if (!this->ensure_connected_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  std::string remote = this->remote_path_(path);

  std::unique_ptr<FtpStream> data = this->open_pasv_data_();
  if (data == nullptr)
    return storage::StorageError::STORAGE_ERROR_READ_ERROR;

  if (offset > 0) {
    if (this->send_cmd_("REST " + std::to_string((unsigned long long) offset)) != 350)
      return storage::StorageError::STORAGE_ERROR_READ_ERROR;
  }

  int c = this->send_cmd_("RETR " + remote);
  if (c != 150 && c != 125)
    return c == 550 ? storage::StorageError::STORAGE_ERROR_NOT_FOUND : storage::StorageError::STORAGE_ERROR_READ_ERROR;

  size_t total = 0;
  uint32_t start = millis();
  while (total < len) {
    ssize_t n = data->read(buf + total, len - total);
    if (n > 0) {
      total += (size_t) n;
      continue;
    }
    if (n == 0)
      break;  // EOF
    if (millis() - start > FTP_TIMEOUT_MS)
      break;
    if (errno == EAGAIN || errno == EWOULDBLOCK) {
      delay(1);
      App.feed_wdt();
      continue;
    }
    break;
  }
  data.reset();                // close the data connection
  this->read_reply_(nullptr);  // 226/426

  *bytes_transferred = total;  // partial (< len) means EOF, per the read contract
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError FTPClient::write_chunk(const char *path, const uint8_t *buf, uint64_t offset, size_t len,
                                             size_t *bytes_transferred) {
  *bytes_transferred = 0;
#ifdef USE_FTP_TFTP_CLIENT
  if (this->tftp_)
    return this->tftp_write_(path, buf, offset, len, bytes_transferred);
#endif
  if (!this->ensure_connected_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  std::string remote = this->remote_path_(path);

  std::unique_ptr<FtpStream> data = this->open_pasv_data_();
  if (data == nullptr)
    return storage::StorageError::STORAGE_ERROR_WRITE_ERROR;

  // Full-file only: the first chunk stores (truncating), later contiguous chunks append.
  const char *verb = offset == 0 ? "STOR " : "APPE ";
  int c = this->send_cmd_(std::string(verb) + remote);
  if (c != 150 && c != 125)
    return storage::StorageError::STORAGE_ERROR_WRITE_ERROR;

  bool ok = this->send_all_(data.get(), buf, len);
  data.reset();
  int rc = this->read_reply_(nullptr);
  if (!ok || (rc != 226 && rc != 250))
    return storage::StorageError::STORAGE_ERROR_WRITE_ERROR;

  *bytes_transferred = len;
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError FTPClient::truncate(const char *path, uint64_t size) {
#ifdef USE_FTP_TFTP_CLIENT
  if (this->tftp_)
    return size == 0 ? storage::StorageError::STORAGE_ERROR_OK : storage::StorageError::STORAGE_ERROR_NOT_SUPPORTED;
#endif
  // Full-file write only: the copy path calls truncate(path, 0) before the first chunk to
  // create/empty the file, which STOR of the first chunk then overwrites. Any non-zero
  // truncation would need random-offset rewrites, which FTP here does not support.
  if (size != 0)
    return storage::StorageError::STORAGE_ERROR_NOT_SUPPORTED;
  if (!this->ensure_connected_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  std::string remote = this->remote_path_(path);

  std::unique_ptr<FtpStream> data = this->open_pasv_data_();
  if (data == nullptr)
    return storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
  int c = this->send_cmd_("STOR " + remote);
  if (c != 150 && c != 125)
    return storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
  data.reset();  // close with nothing written -> empty file
  int rc = this->read_reply_(nullptr);
  return (rc == 226 || rc == 250) ? storage::StorageError::STORAGE_ERROR_OK : storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
}

storage::StorageError FTPClient::stat(const char *path, storage::FileStat *out) {
#ifdef USE_FTP_TFTP_CLIENT
  if (this->tftp_)
    return this->tftp_stat_(path, out);
#endif
  if (!this->ensure_connected_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  std::string remote = this->remote_path_(path);

  *out = storage::FileStat{};
  fill_name(out, basename_of(remote));

  std::string text;
  int c = this->send_cmd_("SIZE " + remote, &text);
  if (c == 213) {
    out->is_dir = false;
    out->size = (uint64_t) strtoull(text.c_str() + 3, nullptr, 10);
    return storage::StorageError::STORAGE_ERROR_OK;
  }
  if (c < 0)
    return storage::StorageError::STORAGE_ERROR_READ_ERROR;
  // SIZE fails on directories on most servers -- probe with CWD (all our paths are absolute,
  // so a changed working directory does not affect later commands).
  const int dir = this->send_cmd_("CWD " + remote);
  if (dir == 250) {
    out->is_dir = true;
    out->size = 0;
    return storage::StorageError::STORAGE_ERROR_OK;
  }
  return c == 550 && dir == 550 ? storage::StorageError::STORAGE_ERROR_NOT_FOUND
                                : storage::StorageError::STORAGE_ERROR_READ_ERROR;
}

storage::StorageError FTPClient::list_dir(const char *path,
                                          bool (*callback)(const storage::FileStat *entry, void *ctx), void *ctx) {
#ifdef USE_FTP_TFTP_CLIENT
  if (this->tftp_)
    return storage::StorageError::STORAGE_ERROR_NOT_SUPPORTED;
#endif
  if (!this->ensure_connected_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  std::string remote = this->remote_path_(path);

  std::unique_ptr<FtpStream> data = this->open_pasv_data_();
  if (data == nullptr)
    return storage::StorageError::STORAGE_ERROR_READ_ERROR;

  // Prefer MLSD (machine-readable). Fall back to LIST on servers that reject it.
  bool mlsd = true;
  int c = this->send_cmd_("MLSD " + remote);
  if (c != 150 && c != 125) {
    mlsd = false;
    data = this->open_pasv_data_();
    if (data == nullptr)
      return storage::StorageError::STORAGE_ERROR_READ_ERROR;
    c = this->send_cmd_("LIST " + remote);
    if (c != 150 && c != 125)
      return c == 550 ? storage::StorageError::STORAGE_ERROR_NOT_FOUND : storage::StorageError::STORAGE_ERROR_READ_ERROR;
  }

  // Slurp the listing.
  std::string listing;
  char buf[512];
  uint32_t start = millis();
  while (true) {
    ssize_t n = data->read(buf, sizeof(buf));
    if (n > 0) {
      listing.append(buf, (size_t) n);
      continue;
    }
    if (n == 0)
      break;
    if (millis() - start > FTP_TIMEOUT_MS)
      break;
    if (errno == EAGAIN || errno == EWOULDBLOCK) {
      delay(1);
      App.feed_wdt();
      continue;
    }
    break;
  }
  data.reset();
  this->read_reply_(nullptr);  // 226

  size_t pos = 0;
  while (pos < listing.size()) {
    size_t nl = listing.find('\n', pos);
    std::string line = listing.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
    pos = nl == std::string::npos ? listing.size() : nl + 1;
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (line.empty())
      continue;

    storage::FileStat e{};
    std::string name;
    if (mlsd) {
      // "type=file;size=123;modify=YYYYMMDDHHMMSS; name"
      size_t sp = line.find(' ');
      if (sp == std::string::npos)
        continue;
      std::string facts = line.substr(0, sp);
      name = line.substr(sp + 1);
      bool is_dir = false, skip = false;
      size_t fp = 0;
      while (fp < facts.size()) {
        size_t semi = facts.find(';', fp);
        std::string fact = facts.substr(fp, semi == std::string::npos ? std::string::npos : semi - fp);
        fp = semi == std::string::npos ? facts.size() : semi + 1;
        if (fact.compare(0, 5, "type=") == 0) {
          std::string t = fact.substr(5);
          if (t == "cdir" || t == "pdir")
            skip = true;  // "." / ".."
          is_dir = (t == "dir" || t == "cdir" || t == "pdir");
        } else if (fact.compare(0, 5, "size=") == 0) {
          e.size = (uint64_t) strtoull(fact.c_str() + 5, nullptr, 10);
        }
      }
      if (skip)
        continue;
      e.is_dir = is_dir;
    } else {
      // Basic "ls -l" parse: perms, links, owner, group, size, month, day, time/year, name...
      e.is_dir = line[0] == 'd';
      int field = 0;
      size_t i = 0;
      size_t name_start = std::string::npos;
      while (i < line.size()) {
        while (i < line.size() && line[i] == ' ')
          i++;
        size_t tok = i;
        while (i < line.size() && line[i] != ' ')
          i++;
        if (field == 4)
          e.size = (uint64_t) strtoull(line.c_str() + tok, nullptr, 10);
        field++;
        if (field == 8) {
          name_start = i < line.size() ? i + 1 : std::string::npos;
          break;
        }
      }
      if (name_start == std::string::npos || name_start >= line.size())
        continue;
      name = line.substr(name_start);
      if (name == "." || name == "..")
        continue;
    }

    fill_name(&e, basename_of(name));
    if (!callback(&e, ctx))
      break;
  }

  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError FTPClient::mkdir(const char *path) {
#ifdef USE_FTP_TFTP_CLIENT
  if (this->tftp_)
    return storage::StorageError::STORAGE_ERROR_NOT_SUPPORTED;
#endif
  if (!this->ensure_connected_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  int c = this->send_cmd_("MKD " + this->remote_path_(path));
  if (c == 257)
    return storage::StorageError::STORAGE_ERROR_OK;
  return c == 550 ? storage::StorageError::STORAGE_ERROR_ALREADY_EXISTS : storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
}

storage::StorageError FTPClient::rmdir(const char *path) {
#ifdef USE_FTP_TFTP_CLIENT
  if (this->tftp_)
    return storage::StorageError::STORAGE_ERROR_NOT_SUPPORTED;
#endif
  if (!this->ensure_connected_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  int c = this->send_cmd_("RMD " + this->remote_path_(path));
  return c == 250 ? storage::StorageError::STORAGE_ERROR_OK : storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
}

storage::StorageError FTPClient::remove(const char *path) {
#ifdef USE_FTP_TFTP_CLIENT
  if (this->tftp_)
    return storage::StorageError::STORAGE_ERROR_NOT_SUPPORTED;
#endif
  if (!this->ensure_connected_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  int c = this->send_cmd_("DELE " + this->remote_path_(path));
  if (c == 250)
    return storage::StorageError::STORAGE_ERROR_OK;
  return c == 550 ? storage::StorageError::STORAGE_ERROR_NOT_FOUND : storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
}

storage::StorageError FTPClient::write_done(const char *path, uint64_t size) {
#ifdef USE_FTP_TFTP_CLIENT
  if (this->tftp_)
    return this->tftp_finish_(path, size);
#endif
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError FTPClient::rename(const char *old_path, const char *new_path) {
#ifdef USE_FTP_TFTP_CLIENT
  if (this->tftp_)
    return storage::StorageError::STORAGE_ERROR_NOT_SUPPORTED;
#endif
  if (!this->ensure_connected_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  int c = this->send_cmd_("RNFR " + this->remote_path_(old_path));
  if (c != 350)
    return c == 550 ? storage::StorageError::STORAGE_ERROR_NOT_FOUND : storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
  c = this->send_cmd_("RNTO " + this->remote_path_(new_path));
  return c == 250 ? storage::StorageError::STORAGE_ERROR_OK : storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
}

void FtpShares::setup() {
  if (this->shares_ == nullptr) {
    ESP_LOGE(TAG, "No network shares");
    return;
  }
  this->shares_->register_type(this);
  this->registered_ = true;
}

bool FtpShares::teardown() {
  if (!this->registered_ || this->shares_ == nullptr)
    return true;
  if (!this->shares_->unregister_type(this))
    return !package_stopping;
  this->registered_ = false;
  return true;
}

void FtpShares::dump_config() { ESP_LOGCONFIG(TAG, "FTP / TFTP share driver"); }

bool FtpShares::handles(const char *type) const {
  return std::strcmp(type, "ftp") == 0 || std::strcmp(type, "tftp") == 0;
}

const char *FtpShares::check(network_shares::NetworkShares &shares, const char *share) {
  char value[storage::STORAGE_PATH_MAX + 1];
  if (shares.field(share, "host", value, sizeof(value)) <= 0)
    return "no host";
  if (shares.field(share, "mount", value, sizeof(value)) <= 0 || value[0] != '/')
    return "no mount point";
  char type[8];
  shares.field(share, "type", type, sizeof(type));
  const bool tls = shares.flag(share, "tls", false);
  if (std::strcmp(type, "tftp") == 0) {
#ifndef USE_FTP_TFTP_CLIENT
    return "TFTP needs the ESP32";
#endif
    if (tls)
      return "TFTP has no TLS";
  }
#ifndef USE_FTP_CLIENT_TLS
  if (tls)
    return "TLS needs ESP-IDF";
#endif
  return nullptr;
}

storage::Storage *FtpShares::make(network_shares::NetworkShares &shares, const char *share) {
  void *mem = RAMAllocator<FTPClient>(RAMAllocator<FTPClient>::ALLOC_INTERNAL).allocate(1);
  if (mem == nullptr)
    return nullptr;
  auto *client = new (mem) FTPClient();
  char value[storage::STORAGE_PATH_MAX + 1];
  char type[8];
  shares.field(share, "type", type, sizeof(type));
  const bool tftp = std::strcmp(type, "tftp") == 0;
  shares.field(share, "host", value, sizeof(value));
  client->set_server(value);
  client->set_port(shares.field(share, "port", value, sizeof(value)) > 0 ? static_cast<uint16_t>(std::atoi(value))
                                                                        : (tftp ? 69 : 21));
  shares.field(share, "user", value, sizeof(value));
  client->set_username(value);
  shares.field(share, "secret", value, sizeof(value));
  client->set_password(value);
  shares.field(share, "path", value, sizeof(value));
  client->set_base_path(value);
  shares.field(share, "mount", value, sizeof(value));
  client->set_mount_path(value);
  client->set_auto_connect(shares.flag(share, "auto", true));
#ifdef USE_FTP_TFTP_CLIENT
  client->set_tftp(tftp);
#endif
#ifdef USE_FTP_CLIENT_TLS
  client->set_auth_tls(shares.flag(share, "tls", false));
  char ca[cert_store::CertStore::CERT_NAME_MAX + 1];
  char cl[cert_store::CertStore::CERT_NAME_MAX + 1];
  shares.field(share, "tls_ca", ca, sizeof(ca));
  shares.field(share, "tls_client_certificate", cl, sizeof(cl));
  client->set_tls_names(ca, cl);
  client->set_cert_store(this->cert_store_);
#endif
  client->set_idle_listener(&FtpShares::idle_, &shares);
  return client;
}

bool FtpShares::stop(storage::Storage *instance) { return static_cast<FTPClient *>(instance)->stop(true); }

void FtpShares::destroy(storage::Storage *instance) {
  auto *client = static_cast<FTPClient *>(instance);
  client->~FTPClient();
  RAMAllocator<FTPClient>(RAMAllocator<FTPClient>::ALLOC_INTERNAL).deallocate(client, 1);
}

void FtpShares::idle_(void *ctx, FTPClient *client) {
  static_cast<network_shares::NetworkShares *>(ctx)->instance_idle(client);
}

}
}

#endif
