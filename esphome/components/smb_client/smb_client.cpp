#include "smb_client.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/core/main_task.h"
#include "esphome/components/network/util.h"
#include "esphome/components/md5/md5.h"
#include "esphome/components/hmac_sha256/hmac_sha256.h"
#ifdef USE_STORAGE_WORKER
#include "esphome/components/storage/storage_worker.h"
#endif

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <new>
#include <vector>

#include "lwip/sockets.h"
#include "lwip/netdb.h"

namespace esphome::smb_client {

static const char *const TAG = "smb_client";

static constexpr uint32_t SMB2_MAGIC = 0x424D53FE;
static constexpr uint32_t ST_SUCCESS = 0x00000000;
static constexpr uint32_t ST_PENDING = 0x00000103;
static constexpr uint32_t ST_MORE_PROCESSING = 0xC0000016;
static constexpr uint32_t ST_NO_MORE_FILES = 0x80000006;
static constexpr uint32_t ST_END_OF_FILE = 0xC0000011;
static constexpr uint32_t ST_TRANSPORT = 0xFFFFFFFF;

static constexpr uint16_t CMD_NEGOTIATE = 0x0000;
static constexpr uint16_t CMD_SESSION_SETUP = 0x0001;
static constexpr uint16_t CMD_LOGOFF = 0x0002;
static constexpr uint16_t CMD_TREE_CONNECT = 0x0003;
static constexpr uint16_t CMD_TREE_DISCONNECT = 0x0004;
static constexpr uint16_t CMD_CREATE = 0x0005;
static constexpr uint16_t CMD_CLOSE = 0x0006;
static constexpr uint16_t CMD_READ = 0x0008;
static constexpr uint16_t CMD_WRITE = 0x0009;
static constexpr uint16_t CMD_QUERY_DIRECTORY = 0x000E;
static constexpr uint16_t CMD_QUERY_INFO = 0x0010;
static constexpr uint16_t CMD_SET_INFO = 0x0011;

static constexpr uint32_t FLAG_RESPONSE = 0x00000001;
static constexpr uint32_t FLAG_ASYNC = 0x00000002;
static constexpr uint32_t FLAG_SIGNED = 0x00000008;

static constexpr uint32_t ACC_READ_DATA = 0x00000001;
static constexpr uint32_t ACC_WRITE_DATA = 0x00000002;
static constexpr uint32_t ACC_READ_ATTRIBUTES = 0x00000080;
static constexpr uint32_t ACC_WRITE_ATTRIBUTES = 0x00000100;
static constexpr uint32_t ACC_DELETE = 0x00010000;
static constexpr uint32_t ACC_SYNCHRONIZE = 0x00100000;

static constexpr uint32_t DISP_OPEN = 1;
static constexpr uint32_t DISP_CREATE = 2;
static constexpr uint32_t DISP_OPEN_IF = 3;
static constexpr uint32_t DISP_OVERWRITE_IF = 5;

static constexpr uint32_t OPT_DIRECTORY = 0x00000001;
static constexpr uint32_t OPT_NON_DIRECTORY = 0x00000040;

static constexpr uint32_t ATTR_DIRECTORY = 0x00000010;
static constexpr uint32_t ATTR_NORMAL = 0x00000080;

static constexpr uint32_t NTLM_UNICODE = 0x00000001;
static constexpr uint32_t NTLM_REQUEST_TARGET = 0x00000004;
static constexpr uint32_t NTLM_SIGN = 0x00000010;
static constexpr uint32_t NTLM_NTLM = 0x00000200;
static constexpr uint32_t NTLM_ALWAYS_SIGN = 0x00008000;
static constexpr uint32_t NTLM_EXTENDED_SESSION = 0x00080000;
static constexpr uint32_t NTLM_128 = 0x20000000;
static constexpr uint32_t NTLM_56 = 0x80000000;
static constexpr uint32_t NTLM_FLAGS = NTLM_UNICODE | NTLM_REQUEST_TARGET | NTLM_SIGN | NTLM_NTLM | NTLM_ALWAYS_SIGN |
                                       NTLM_EXTENDED_SESSION | NTLM_128 | NTLM_56;

static constexpr uint64_t FILETIME_UNIX_OFFSET = 11644473600ULL;

static void put16(uint8_t *p, uint16_t v) {
  p[0] = v & 0xFF;
  p[1] = (v >> 8) & 0xFF;
}
static void put32(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; i++)
    p[i] = (v >> (8 * i)) & 0xFF;
}
static void put64(uint8_t *p, uint64_t v) {
  for (int i = 0; i < 8; i++)
    p[i] = (v >> (8 * i)) & 0xFF;
}
static uint16_t get16(const uint8_t *p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
static uint32_t get32(const uint8_t *p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
static uint64_t get64(const uint8_t *p) { return static_cast<uint64_t>(get32(p)) | (static_cast<uint64_t>(get32(p + 4)) << 32); }

static uint32_t md4_rotl(uint32_t x, int s) { return (x << s) | (x >> (32 - s)); }

static void md4_block(uint32_t st[4], const uint8_t *block) {
  uint32_t x[16];
  for (int i = 0; i < 16; i++)
    x[i] = get32(block + 4 * i);
  uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
  static const int R1[4] = {3, 7, 11, 19};
  for (int i = 0; i < 16; i++) {
    const uint32_t f = (b & c) | (~b & d);
    const uint32_t t = md4_rotl(a + f + x[i], R1[i % 4]);
    a = d;
    d = c;
    c = b;
    b = t;
  }
  static const int K2[16] = {0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15};
  static const int R2[4] = {3, 5, 9, 13};
  for (int i = 0; i < 16; i++) {
    const uint32_t g = (b & c) | (b & d) | (c & d);
    const uint32_t t = md4_rotl(a + g + x[K2[i]] + 0x5A827999, R2[i % 4]);
    a = d;
    d = c;
    c = b;
    b = t;
  }
  static const int K3[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
  static const int R3[4] = {3, 9, 11, 15};
  for (int i = 0; i < 16; i++) {
    const uint32_t h = b ^ c ^ d;
    const uint32_t t = md4_rotl(a + h + x[K3[i]] + 0x6ED9EBA1, R3[i % 4]);
    a = d;
    d = c;
    c = b;
    b = t;
  }
  st[0] += a;
  st[1] += b;
  st[2] += c;
  st[3] += d;
}

static void md4(const uint8_t *data, size_t len, uint8_t out[16]) {
  uint32_t st[4] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476};
  size_t done = 0;
  for (; done + 64 <= len; done += 64)
    md4_block(st, data + done);
  uint8_t tail[128]{};
  const size_t rest = len - done;
  std::memcpy(tail, data + done, rest);
  tail[rest] = 0x80;
  const size_t tail_len = rest < 56 ? 64 : 128;
  put64(tail + tail_len - 8, static_cast<uint64_t>(len) * 8);
  md4_block(st, tail);
  if (tail_len == 128)
    md4_block(st, tail + 64);
  for (int i = 0; i < 4; i++)
    put32(out + 4 * i, st[i]);
}

static void hmac_md5(const uint8_t *key, size_t key_len, const uint8_t *a, size_t a_len, const uint8_t *b,
                     size_t b_len, uint8_t out[16]) {
  uint8_t pad[64];
  uint8_t inner[16];
  md5::MD5Digest md;
  std::memset(pad, 0x36, sizeof(pad));
  for (size_t i = 0; i < key_len && i < 64; i++)
    pad[i] ^= key[i];
  md.init();
  md.add(pad, 64);
  md.add(a, a_len);
  if (b != nullptr && b_len > 0)
    md.add(b, b_len);
  md.calculate();
  md.get_bytes(inner);
  std::memset(pad, 0x5C, sizeof(pad));
  for (size_t i = 0; i < key_len && i < 64; i++)
    pad[i] ^= key[i];
  md.init();
  md.add(pad, 64);
  md.add(inner, 16);
  md.calculate();
  md.get_bytes(out);
}

static size_t utf8_to_utf16(const char *in, uint8_t *out, size_t cap, bool path, bool upper) {
  size_t n = 0;
  const auto *s = reinterpret_cast<const uint8_t *>(in);
  while (*s != 0) {
    uint32_t cp;
    if (*s < 0x80) {
      cp = *s++;
    } else if ((*s & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
      cp = ((s[0] & 0x1F) << 6) | (s[1] & 0x3F);
      s += 2;
    } else if ((*s & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
      cp = ((s[0] & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
      s += 3;
    } else if ((*s & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
      cp = ((s[0] & 0x07) << 18) | ((s[1] & 0x3F) << 12) | ((s[2] & 0x3F) << 6) | (s[3] & 0x3F);
      s += 4;
    } else {
      cp = '?';
      s++;
    }
    if (path && cp == '/')
      cp = '\\';
    if (upper && cp >= 'a' && cp <= 'z')
      cp -= 32;
    if (cp >= 0x10000) {
      if (n + 4 > cap)
        return 0;
      const uint32_t v = cp - 0x10000;
      put16(out + n, static_cast<uint16_t>(0xD800 | (v >> 10)));
      put16(out + n + 2, static_cast<uint16_t>(0xDC00 | (v & 0x3FF)));
      n += 4;
    } else {
      if (n + 2 > cap)
        return 0;
      put16(out + n, static_cast<uint16_t>(cp));
      n += 2;
    }
  }
  return n;
}

static void utf16_to_utf8(const uint8_t *in, size_t len, char *out, size_t cap) {
  size_t n = 0;
  for (size_t i = 0; i + 1 < len;) {
    uint32_t cp = get16(in + i);
    i += 2;
    if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < len) {
      const uint32_t lo = get16(in + i);
      if (lo >= 0xDC00 && lo < 0xE000) {
        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
        i += 2;
      }
    }
    char buf[4];
    size_t k;
    if (cp < 0x80) {
      buf[0] = static_cast<char>(cp);
      k = 1;
    } else if (cp < 0x800) {
      buf[0] = static_cast<char>(0xC0 | (cp >> 6));
      buf[1] = static_cast<char>(0x80 | (cp & 0x3F));
      k = 2;
    } else if (cp < 0x10000) {
      buf[0] = static_cast<char>(0xE0 | (cp >> 12));
      buf[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      buf[2] = static_cast<char>(0x80 | (cp & 0x3F));
      k = 3;
    } else {
      buf[0] = static_cast<char>(0xF0 | (cp >> 18));
      buf[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
      buf[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      buf[3] = static_cast<char>(0x80 | (cp & 0x3F));
      k = 4;
    }
    if (n + k >= cap)
      break;
    std::memcpy(out + n, buf, k);
    n += k;
  }
  out[n] = '\0';
}

static uint32_t filetime_to_unix(uint64_t ft) {
  const uint64_t secs = ft / 10000000ULL;
  return secs > FILETIME_UNIX_OFFSET ? static_cast<uint32_t>(secs - FILETIME_UNIX_OFFSET) : 0;
}

SMBClient::CallLock::CallLock(SMBClient *client) : client_(client) {
#ifdef USE_ESP32
  xSemaphoreTakeRecursive(client->lock_, portMAX_DELAY);
#endif
}

SMBClient::CallLock::~CallLock() {
#ifdef USE_ESP32
  xSemaphoreGiveRecursive(this->client_->lock_);
#endif
}

SMBClient::~SMBClient() {
  RAMAllocator<uint8_t> chars(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  if (this->reply_ != nullptr)
    chars.deallocate(this->reply_, SMB_REPLY_CAP);
  if (this->req_ != nullptr)
    chars.deallocate(this->req_, SMB_REQUEST_CAP);
}

void SMBClient::set_share(const char *share) {
  while (share != nullptr && (*share == '/' || *share == '\\'))
    share++;
  copy_field_(this->share_, share);
  size_t n = std::strlen(this->share_);
  while (n > 0 && (this->share_[n - 1] == '/' || this->share_[n - 1] == '\\'))
    this->share_[--n] = '\0';
}

void SMBClient::setup() {
#ifdef USE_ESP32
  this->lock_ = xSemaphoreCreateRecursiveMutexStatic(&this->lock_storage_);
#endif
  if (storage::global_storage_registry != nullptr &&
      storage::global_storage_registry->register_storage(this) != storage::StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG, "%s: storage registration failed", this->mount_);
    this->mark_failed();
    return;
  }
  this->start_mount_(false);
}

void SMBClient::dump_config() {
  ESP_LOGCONFIG(TAG,
                "SMB share:\n"
                "  Server: %s:%u\n"
                "  Share: %s\n"
                "  Mount path: %s\n"
                "  Status: %s",
                this->server_, this->port_, this->share_, this->mount_, this->mounted_ ? "Mounted" : "Not mounted");
}

bool SMBClient::stop(bool wait) {
  if (!this->stopping_.exchange(true)) {
    const int sock = this->socket_;
    if (sock >= 0)
      ::shutdown(sock, SHUT_RDWR);
  }
  if (storage::global_storage_registry != nullptr)
    storage::global_storage_registry->unregister_storage(this);
  if (wait && this->mount_on_worker_.load())
    return false;
#ifdef USE_ESP32
  if (this->lock_ != nullptr && xSemaphoreTakeRecursive(this->lock_, 0) != pdTRUE)
    return false;
#endif
  this->drop_connection_();
  for (auto &file : this->files_)
    file.in_use = false;
#ifdef USE_ESP32
  if (this->lock_ != nullptr)
    xSemaphoreGiveRecursive(this->lock_);
#endif
  this->note_mount_change_();
  return true;
}

void SMBClient::note_mount_change_() {
#ifdef USE_STORAGE_CHANGE_FEED
  if (this->mount_changed_.exchange(false) && storage::global_storage_registry != nullptr)
    storage::global_storage_registry->note_dir_changed("");
#endif
}

void SMBClient::set_mounted_(bool mounted) {
  if (this->mounted_ == mounted)
    return;
  this->mounted_ = mounted;
  this->mount_changed_ = true;
}

bool SMBClient::ensure_mounted_() {
  if (this->mounted_ && this->connected_)
    return true;
  if (this->stopping_.load() || this->mount_on_worker_.load() || !this->configured_())
    return false;
  const uint32_t now = millis();
  if (now - this->last_inline_mount_ms_ < 3000)
    return false;
  this->last_inline_mount_ms_ = now;
#ifdef USE_ESP32
  if (xTaskGetCurrentTaskHandle() == esphome_main_task_handle) {
    this->start_mount_(true);
    return false;
  }
#endif
  return this->mount_blocking_() == storage::StorageError::STORAGE_ERROR_OK;
}

void SMBClient::start_mount_(bool requested) {
  if (this->stopping_.load() || this->mounted_ || this->mount_on_worker_.load() || !this->configured_() ||
      (!requested && !this->auto_connect_) || !network::is_connected())
    return;
#ifdef USE_STORAGE_WORKER
  if (storage::global_storage_worker != nullptr) {
    this->mount_on_worker_ = true;
    const storage::StorageError submitted =
        storage::global_storage_worker->async_mount(this, [this](storage::StorageError) {
          this->mount_on_worker_ = false;
          this->note_mount_change_();
          if (this->stopping_.load() && this->idle_fn_ != nullptr)
            this->idle_fn_(this->idle_ctx_, this);
        });
    if (submitted == storage::StorageError::STORAGE_ERROR_OK)
      return;
    this->mount_on_worker_ = false;
  }
#endif
  ESP_LOGW(TAG, "%s: no storage worker, mount not started", this->mount_);
}

storage::StorageError SMBClient::mount_blocking_() {
  CallLock lock(this);
  if (this->mounted_ && this->connected_)
    return storage::StorageError::STORAGE_ERROR_OK;
  if (this->stopping_.load())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  RAMAllocator<uint8_t> chars(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  if (this->reply_ == nullptr)
    this->reply_ = chars.allocate(SMB_REPLY_CAP);
  if (this->req_ == nullptr)
    this->req_ = chars.allocate(SMB_REQUEST_CAP);
  if (this->reply_ == nullptr || this->req_ == nullptr) {
    ESP_LOGE(TAG, "%s: no PSRAM for the %u KB SMB buffers", this->mount_, (unsigned) ((SMB_REPLY_CAP + SMB_REQUEST_CAP) / 1024));
    this->failed_ = true;
    return storage::StorageError::STORAGE_ERROR_NO_SPACE;
  }
  this->drop_connection_();
  if (!this->connect_socket_() || !this->negotiate_() || !this->session_setup_() || !this->tree_connect_()) {
    this->drop_connection_();
    this->failed_ = true;
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  }
  this->failed_ = false;
  this->set_mounted_(true);
  ESP_LOGI(TAG, "Mounted \\\\%s\\%s at %s (dialect 0x%04X%s)", this->server_, this->share_, this->mount_,
           this->dialect_, this->signing_ ? ", signed" : "");
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SMBClient::mount() {
  if (this->mounted_ && this->connected_)
    return storage::StorageError::STORAGE_ERROR_OK;
  if (!this->configured_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
#ifdef USE_ESP32
  if (xTaskGetCurrentTaskHandle() != esphome_main_task_handle)
    return this->mount_blocking_();
#endif
  if (this->mount_on_worker_.load())
    return this->mount_blocking_();
  this->start_mount_(true);
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SMBClient::unmount() {
  if (!this->mounted_ && !this->connected_)
    return storage::StorageError::STORAGE_ERROR_OK;
  if (storage::global_storage_registry != nullptr)
    storage::global_storage_registry->quiesce_storage(this);
  {
    CallLock lock(this);
    for (auto &file : this->files_) {
      if (file.in_use && this->connected_)
        this->close_(file.id);
      file.in_use = false;
    }
    if (this->connected_) {
      this->tree_disconnect_();
      this->logoff_();
    }
    this->drop_connection_();
    RAMAllocator<uint8_t> chars(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
    if (this->reply_ != nullptr)
      chars.deallocate(this->reply_, SMB_REPLY_CAP);
    if (this->req_ != nullptr)
      chars.deallocate(this->req_, SMB_REQUEST_CAP);
    this->reply_ = nullptr;
    this->req_ = nullptr;
  }
  ESP_LOGI(TAG, "%s unmounted", this->mount_);
  this->note_mount_change_();
  return storage::StorageError::STORAGE_ERROR_OK;
}

void SMBClient::drop_connection_() {
  this->close_socket_();
  this->connected_ = false;
  this->signing_ = false;
  this->session_id_ = 0;
  this->tree_id_ = 0;
  this->message_id_ = 0;
  std::memset(this->session_key_, 0, sizeof(this->session_key_));
  this->set_mounted_(false);
}

bool SMBClient::connect_socket_() {
  struct addrinfo hints {};
  struct addrinfo *result = nullptr;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  char port[8];
  std::snprintf(port, sizeof(port), "%u", this->port_);
  if (getaddrinfo(this->server_, port, &hints, &result) != 0 || result == nullptr) {
    ESP_LOGW(TAG, "%s: cannot resolve %s", this->mount_, this->server_);
    if (result != nullptr)
      freeaddrinfo(result);
    return false;
  }
  const int sock = ::socket(result->ai_family, result->ai_socktype, 0);
  if (sock < 0) {
    freeaddrinfo(result);
    return false;
  }
  struct timeval timeout {};
  timeout.tv_sec = 10;
  setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
  const int one = 1;
  setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  if (::connect(sock, result->ai_addr, result->ai_addrlen) < 0) {
    ESP_LOGW(TAG, "%s: connect to %s:%u failed (%d)", this->mount_, this->server_, this->port_, errno);
    ::close(sock);
    freeaddrinfo(result);
    return false;
  }
  freeaddrinfo(result);
  this->socket_ = sock;
  this->connected_ = true;
  return true;
}

void SMBClient::close_socket_() {
  if (this->socket_ >= 0) {
    ::close(this->socket_);
    this->socket_ = -1;
  }
}

bool SMBClient::send_all_(const uint8_t *data, size_t len) {
  while (len > 0) {
    const int sent = ::send(this->socket_, data, len, 0);
    if (sent <= 0)
      return false;
    data += sent;
    len -= sent;
  }
  return true;
}

bool SMBClient::recv_all_(uint8_t *data, size_t len) {
  while (len > 0) {
    const int got = ::recv(this->socket_, data, len, 0);
    if (got <= 0)
      return false;
    data += got;
    len -= got;
  }
  return true;
}

void SMBClient::begin_(uint16_t command) {
  uint8_t *h = this->req_;
  std::memset(h, 0, SMB2_HEADER_SIZE);
  put32(h, SMB2_MAGIC);
  put16(h + 4, SMB2_HEADER_SIZE);
  put16(h + 12, command);
  put16(h + 14, 8);
  put32(h + 36, this->tree_id_);
  put64(h + 40, this->session_id_);
}

void SMBClient::sign_(uint8_t *header, const uint8_t *rest, size_t rest_len, const uint8_t *payload,
                      size_t payload_len, uint8_t *out) {
  uint8_t digest[32];
  hmac_sha256::HmacSHA256 mac;
  uint8_t saved[16];
  std::memcpy(saved, header + 48, 16);
  std::memset(header + 48, 0, 16);
  mac.init(this->session_key_, sizeof(this->session_key_));
  mac.add(header, SMB2_HEADER_SIZE);
  if (rest_len > 0)
    mac.add(rest, rest_len);
  if (payload != nullptr && payload_len > 0)
    mac.add(payload, payload_len);
  mac.calculate();
  mac.get_bytes(digest);
  std::memcpy(header + 48, saved, 16);
  std::memcpy(out, digest, 16);
}

bool SMBClient::transact_(size_t body_len, Reply &reply, const uint8_t *payload, size_t payload_len) {
  if (!this->connected_ || this->req_ == nullptr || this->reply_ == nullptr)
    return false;
  uint8_t *h = this->req_;
  const uint64_t mid = this->message_id_++;
  put64(h + 24, mid);
  const uint16_t command = get16(h + 12);
  if (this->signing_) {
    put32(h + 16, get32(h + 16) | FLAG_SIGNED);
    this->sign_(h, h + SMB2_HEADER_SIZE, body_len, payload, payload_len, h + 48);
  }
  const uint32_t total = SMB2_HEADER_SIZE + body_len + payload_len;
  const uint8_t nb[4] = {0, static_cast<uint8_t>(total >> 16), static_cast<uint8_t>(total >> 8),
                         static_cast<uint8_t>(total)};
  if (!this->send_all_(nb, 4) || !this->send_all_(h, SMB2_HEADER_SIZE + body_len) ||
      (payload_len > 0 && !this->send_all_(payload, payload_len))) {
    ESP_LOGW(TAG, "%s: send failed", this->mount_);
    this->drop_connection_();
    return false;
  }
  while (true) {
    uint8_t head[4];
    if (!this->recv_all_(head, 4)) {
      ESP_LOGW(TAG, "%s: no reply", this->mount_);
      this->drop_connection_();
      return false;
    }
    const uint32_t len = (static_cast<uint32_t>(head[1]) << 16) | (static_cast<uint32_t>(head[2]) << 8) | head[3];
    if (head[0] != 0)
      continue;
    if (len < SMB2_HEADER_SIZE || len > SMB_REPLY_CAP) {
      ESP_LOGW(TAG, "%s: reply of %u bytes refused", this->mount_, (unsigned) len);
      this->drop_connection_();
      return false;
    }
    uint8_t *m = this->reply_;
    if (!this->recv_all_(m, len)) {
      this->drop_connection_();
      return false;
    }
    if (get32(m) != SMB2_MAGIC) {
      this->drop_connection_();
      return false;
    }
    const uint32_t status = get32(m + 8);
    const uint32_t flags = get32(m + 16);
    if (get16(m + 12) != command || get64(m + 24) != mid || (flags & FLAG_RESPONSE) == 0)
      continue;
    if (status == ST_PENDING && (flags & FLAG_ASYNC) != 0)
      continue;
    if (this->signing_ && (flags & FLAG_SIGNED) != 0) {
      uint8_t expect[16];
      this->sign_(m, m + SMB2_HEADER_SIZE, len - SMB2_HEADER_SIZE, nullptr, 0, expect);
      if (std::memcmp(expect, m + 48, 16) != 0) {
        ESP_LOGW(TAG, "%s: reply signature mismatch", this->mount_);
        this->drop_connection_();
        return false;
      }
    }
    reply.status = status;
    reply.msg = m;
    reply.msg_len = len;
    reply.body = m + SMB2_HEADER_SIZE;
    reply.body_len = len - SMB2_HEADER_SIZE;
    return true;
  }
}

bool SMBClient::negotiate_() {
  this->begin_(CMD_NEGOTIATE);
  uint8_t *b = this->body_();
  std::memset(b, 0, 40);
  put16(b, 36);
  put16(b + 2, 2);
  put16(b + 4, 1);
  random_bytes(b + 12, 16);
  put16(b + 36, 0x0202);
  put16(b + 38, 0x0210);
  Reply r;
  if (!this->transact_(40, r))
    return false;
  if (r.status != ST_SUCCESS || r.body_len < 64) {
    ESP_LOGW(TAG, "%s: negotiate refused (0x%08X)", this->mount_, (unsigned) r.status);
    return false;
  }
  this->dialect_ = get16(r.body + 4);
  this->max_read_ = std::min<uint32_t>(get32(r.body + 32), SMB_IO_MAX);
  this->max_write_ = std::min<uint32_t>(get32(r.body + 36), SMB_IO_MAX);
  if (this->max_read_ == 0)
    this->max_read_ = SMB_IO_MAX;
  if (this->max_write_ == 0)
    this->max_write_ = SMB_IO_MAX;
  return true;
}

size_t SMBClient::ntlm_negotiate_(uint8_t *out, size_t cap) {
  if (cap < 32)
    return 0;
  std::memset(out, 0, 32);
  std::memcpy(out, "NTLMSSP", 8);
  put32(out + 8, 1);
  put32(out + 12, NTLM_FLAGS);
  return 32;
}

size_t SMBClient::ntlm_authenticate_(const uint8_t *challenge, size_t challenge_len, uint8_t *out, size_t cap) {
  if (challenge_len < 48 || std::memcmp(challenge, "NTLMSSP", 8) != 0 || get32(challenge + 8) != 2)
    return 0;
  const uint8_t *server_challenge = challenge + 24;
  const uint16_t info_len = get16(challenge + 40);
  const uint32_t info_off = get32(challenge + 44);
  const uint8_t *info = nullptr;
  size_t info_size = 0;
  if (info_len > 0 && info_off + info_len <= challenge_len) {
    info = challenge + info_off;
    info_size = info_len;
  }
  uint64_t timestamp = 0;
  bool server_time = false;
  for (size_t at = 0; info != nullptr && at + 4 <= info_size;) {
    const uint16_t id = get16(info + at);
    const uint16_t len = get16(info + at + 2);
    if (id == 0 || at + 4 + len > info_size)
      break;
    if (id == 7 && len == 8) {
      timestamp = get64(info + at + 4);
      server_time = true;
    }
    at += 4 + len;
  }
  if (!server_time)
    timestamp = (static_cast<uint64_t>(::time(nullptr)) + FILETIME_UNIX_OFFSET) * 10000000ULL;

  uint8_t scratch[2 * SMB_FIELD_MAX * 2];
  uint8_t nt_hash[16];
  const size_t pw_len = utf8_to_utf16(this->password_, scratch, sizeof(scratch), false, false);
  md4(scratch, pw_len, nt_hash);
  std::memset(scratch, 0, sizeof(scratch));
  size_t ud_len = utf8_to_utf16(this->user_, scratch, sizeof(scratch), false, true);
  ud_len += utf8_to_utf16(this->domain_, scratch + ud_len, sizeof(scratch) - ud_len, false, false);
  uint8_t ntowf[16];
  hmac_md5(nt_hash, 16, scratch, ud_len, nullptr, 0, ntowf);
  std::memset(nt_hash, 0, sizeof(nt_hash));

  uint8_t client_challenge[8];
  random_bytes(client_challenge, sizeof(client_challenge));

  uint8_t domain16[2 * SMB_FIELD_MAX];
  uint8_t user16[2 * SMB_FIELD_MAX];
  const size_t domain_len = utf8_to_utf16(this->domain_, domain16, sizeof(domain16), false, false);
  const size_t user_len = utf8_to_utf16(this->user_, user16, sizeof(user16), false, false);
  const size_t temp_len = 28 + info_size + 4;
  const size_t nt_len = 16 + temp_len;
  const size_t lm_len = 24;
  const size_t total = 64 + lm_len + nt_len + domain_len + user_len;
  if (total > cap)
    return 0;

  std::memset(out, 0, 64);
  uint8_t *lm = out + 64;
  uint8_t *nt = lm + lm_len;
  uint8_t *temp = nt + 16;
  std::memset(temp, 0, temp_len);
  temp[0] = 1;
  temp[1] = 1;
  put64(temp + 8, timestamp);
  std::memcpy(temp + 16, client_challenge, 8);
  if (info_size > 0)
    std::memcpy(temp + 28, info, info_size);
  hmac_md5(ntowf, 16, server_challenge, 8, temp, temp_len, nt);
  if (server_time) {
    std::memset(lm, 0, lm_len);
  } else {
    hmac_md5(ntowf, 16, server_challenge, 8, client_challenge, 8, lm);
    std::memcpy(lm + 16, client_challenge, 8);
  }
  hmac_md5(ntowf, 16, nt, 16, nullptr, 0, this->session_key_);
  std::memset(ntowf, 0, sizeof(ntowf));

  uint8_t *dom = nt + nt_len;
  std::memcpy(dom, domain16, domain_len);
  uint8_t *usr = dom + domain_len;
  std::memcpy(usr, user16, user_len);

  std::memcpy(out, "NTLMSSP", 8);
  put32(out + 8, 3);
  const auto field = [out](size_t at, size_t len, size_t offset) {
    put16(out + at, static_cast<uint16_t>(len));
    put16(out + at + 2, static_cast<uint16_t>(len));
    put32(out + at + 4, static_cast<uint32_t>(offset));
  };
  field(12, lm_len, 64);
  field(20, nt_len, 64 + lm_len);
  field(28, domain_len, 64 + lm_len + nt_len);
  field(36, user_len, 64 + lm_len + nt_len + domain_len);
  field(44, 0, total);
  field(52, 0, total);
  put32(out + 60, NTLM_FLAGS & get32(challenge + 20));
  return total;
}

bool SMBClient::session_setup_() {
  static constexpr size_t FIXED = 24;
  const size_t room = SMB_REQUEST_CAP - SMB2_HEADER_SIZE - FIXED;
  this->begin_(CMD_SESSION_SETUP);
  uint8_t *b = this->body_();
  size_t token = this->ntlm_negotiate_(b + FIXED, room);
  std::memset(b, 0, FIXED);
  put16(b, 25);
  b[3] = 1;
  put16(b + 12, SMB2_HEADER_SIZE + FIXED);
  put16(b + 14, static_cast<uint16_t>(token));
  Reply r;
  if (!this->transact_(FIXED + token, r))
    return false;
  if (r.status != ST_MORE_PROCESSING || r.body_len < 8) {
    ESP_LOGW(TAG, "%s: session setup refused (0x%08X)", this->mount_, (unsigned) r.status);
    return false;
  }
  this->session_id_ = get64(r.msg + 40);
  const uint16_t off = get16(r.body + 4);
  const uint16_t len = get16(r.body + 6);
  if (off + len > r.msg_len)
    return false;

  this->begin_(CMD_SESSION_SETUP);
  b = this->body_();
  token = this->ntlm_authenticate_(r.msg + off, len, b + FIXED, room);
  if (token == 0) {
    ESP_LOGW(TAG, "%s: NTLM challenge not usable", this->mount_);
    return false;
  }
  std::memset(b, 0, FIXED);
  put16(b, 25);
  b[3] = 1;
  put16(b + 12, SMB2_HEADER_SIZE + FIXED);
  put16(b + 14, static_cast<uint16_t>(token));
  if (!this->transact_(FIXED + token, r))
    return false;
  if (r.status != ST_SUCCESS || r.body_len < 8) {
    ESP_LOGW(TAG, "%s: login refused (0x%08X)", this->mount_, (unsigned) r.status);
    return false;
  }
  const uint16_t session_flags = get16(r.body + 2);
  this->signing_ = (session_flags & 0x0003) == 0;
  return true;
}

bool SMBClient::tree_connect_() {
  this->begin_(CMD_TREE_CONNECT);
  uint8_t *b = this->body_();
  char unc[2 * SMB_FIELD_MAX + 4];
  std::snprintf(unc, sizeof(unc), "\\\\%s\\%s", this->server_, this->share_);
  const size_t len = utf8_to_utf16(unc, b + 8, SMB_REQUEST_CAP - SMB2_HEADER_SIZE - 8, false, false);
  if (len == 0)
    return false;
  put16(b, 9);
  put16(b + 2, 0);
  put16(b + 4, SMB2_HEADER_SIZE + 8);
  put16(b + 6, static_cast<uint16_t>(len));
  Reply r;
  if (!this->transact_(8 + len, r))
    return false;
  if (r.status != ST_SUCCESS) {
    ESP_LOGW(TAG, "%s: share %s refused (0x%08X)", this->mount_, this->share_, (unsigned) r.status);
    return false;
  }
  this->tree_id_ = get32(r.msg + 36);
  return true;
}

void SMBClient::tree_disconnect_() {
  this->begin_(CMD_TREE_DISCONNECT);
  uint8_t *b = this->body_();
  put16(b, 4);
  put16(b + 2, 0);
  Reply r;
  this->transact_(4, r);
}

void SMBClient::logoff_() {
  this->begin_(CMD_LOGOFF);
  uint8_t *b = this->body_();
  put16(b, 4);
  put16(b + 2, 0);
  Reply r;
  this->transact_(4, r);
}

size_t SMBClient::put_path_(uint8_t *out, size_t cap, const char *path) {
  while (path != nullptr && *path == '/')
    path++;
  if (path == nullptr || *path == '\0')
    return 0;
  size_t len = utf8_to_utf16(path, out, cap, true, false);
  while (len >= 2 && get16(out + len - 2) == '\\')
    len -= 2;
  return len;
}

uint32_t SMBClient::create_(const char *path, uint32_t access, uint32_t disposition, uint32_t options, SmbFileId &id,
                            SmbAttrs *attrs) {
  static constexpr size_t FIXED = 56;
  this->begin_(CMD_CREATE);
  uint8_t *b = this->body_();
  std::memset(b, 0, FIXED + 2);
  size_t name_len = this->put_path_(b + FIXED, SMB_REQUEST_CAP - SMB2_HEADER_SIZE - FIXED, path);
  const bool has_name = path != nullptr && path[0] != '\0' && !(path[0] == '/' && path[1] == '\0');
  if (has_name && name_len == 0)
    return 0xC0000033;
  put16(b, 57);
  put32(b + 4, 2);
  put32(b + 24, access);
  put32(b + 28, (options & OPT_DIRECTORY) != 0 ? ATTR_DIRECTORY : ATTR_NORMAL);
  put32(b + 32, 7);
  put32(b + 36, disposition);
  put32(b + 40, options);
  put16(b + 44, SMB2_HEADER_SIZE + FIXED);
  put16(b + 46, static_cast<uint16_t>(name_len));
  Reply r;
  if (!this->transact_(FIXED + std::max<size_t>(name_len, 1), r))
    return ST_TRANSPORT;
  if (r.status != ST_SUCCESS)
    return r.status;
  if (r.body_len < 80)
    return ST_TRANSPORT;
  if (attrs != nullptr) {
    attrs->mtime_ft = get64(r.body + 24);
    attrs->size = get64(r.body + 48);
    attrs->attributes = get32(r.body + 56);
  }
  std::memcpy(id.bytes, r.body + 64, 16);
  return ST_SUCCESS;
}

uint32_t SMBClient::close_(const SmbFileId &id) {
  this->begin_(CMD_CLOSE);
  uint8_t *b = this->body_();
  std::memset(b, 0, 24);
  put16(b, 24);
  std::memcpy(b + 8, id.bytes, 16);
  Reply r;
  if (!this->transact_(24, r))
    return ST_TRANSPORT;
  return r.status;
}

uint32_t SMBClient::read_(const SmbFileId &id, uint64_t offset, uint8_t *buf, size_t len, size_t *got) {
  *got = 0;
  this->begin_(CMD_READ);
  uint8_t *b = this->body_();
  std::memset(b, 0, 49);
  put16(b, 49);
  b[2] = 0x50;
  put32(b + 4, static_cast<uint32_t>(len));
  put64(b + 8, offset);
  std::memcpy(b + 16, id.bytes, 16);
  Reply r;
  if (!this->transact_(49, r))
    return ST_TRANSPORT;
  if (r.status == ST_END_OF_FILE)
    return ST_SUCCESS;
  if (r.status != ST_SUCCESS)
    return r.status;
  if (r.body_len < 16)
    return ST_TRANSPORT;
  const uint8_t data_off = r.body[2];
  const uint32_t data_len = get32(r.body + 4);
  if (data_off + static_cast<size_t>(data_len) > r.msg_len || data_len > len)
    return ST_TRANSPORT;
  std::memcpy(buf, r.msg + data_off, data_len);
  *got = data_len;
  return ST_SUCCESS;
}

uint32_t SMBClient::write_(const SmbFileId &id, uint64_t offset, const uint8_t *buf, size_t len, size_t *done) {
  *done = 0;
  this->begin_(CMD_WRITE);
  uint8_t *b = this->body_();
  std::memset(b, 0, 48);
  put16(b, 49);
  put16(b + 2, SMB2_HEADER_SIZE + 48);
  put32(b + 4, static_cast<uint32_t>(len));
  put64(b + 8, offset);
  std::memcpy(b + 16, id.bytes, 16);
  Reply r;
  if (!this->transact_(48, r, buf, len))
    return ST_TRANSPORT;
  if (r.status != ST_SUCCESS)
    return r.status;
  if (r.body_len < 8)
    return ST_TRANSPORT;
  *done = std::min<size_t>(get32(r.body + 4), len);
  return ST_SUCCESS;
}

uint32_t SMBClient::set_end_of_file_(const SmbFileId &id, uint64_t size) {
  this->begin_(CMD_SET_INFO);
  uint8_t *b = this->body_();
  std::memset(b, 0, 40);
  put16(b, 33);
  b[2] = 1;
  b[3] = 20;
  put32(b + 4, 8);
  put16(b + 8, SMB2_HEADER_SIZE + 32);
  std::memcpy(b + 16, id.bytes, 16);
  put64(b + 32, size);
  Reply r;
  if (!this->transact_(40, r))
    return ST_TRANSPORT;
  return r.status;
}

uint32_t SMBClient::rename_(const SmbFileId &id, const char *new_path) {
  static constexpr size_t FIXED = 32;
  static constexpr size_t INFO = 20;
  this->begin_(CMD_SET_INFO);
  uint8_t *b = this->body_();
  std::memset(b, 0, FIXED + INFO);
  const size_t name_len = this->put_path_(b + FIXED + INFO, SMB_REQUEST_CAP - SMB2_HEADER_SIZE - FIXED - INFO, new_path);
  if (name_len == 0)
    return 0xC0000033;
  put16(b, 33);
  b[2] = 1;
  b[3] = 10;
  put32(b + 4, static_cast<uint32_t>(INFO + name_len));
  put16(b + 8, SMB2_HEADER_SIZE + FIXED);
  std::memcpy(b + 16, id.bytes, 16);
  put32(b + FIXED + 16, static_cast<uint32_t>(name_len));
  Reply r;
  if (!this->transact_(FIXED + INFO + name_len, r))
    return ST_TRANSPORT;
  return r.status;
}

bool SMBClient::space_(uint64_t &total, uint64_t &free_bytes) {
  SmbFileId id;
  if (this->create_("", ACC_READ_ATTRIBUTES | ACC_SYNCHRONIZE, DISP_OPEN, OPT_DIRECTORY, id, nullptr) != ST_SUCCESS)
    return false;
  this->begin_(CMD_QUERY_INFO);
  uint8_t *b = this->body_();
  std::memset(b, 0, 41);
  put16(b, 41);
  b[2] = 2;
  b[3] = 7;
  put32(b + 4, 32);
  std::memcpy(b + 24, id.bytes, 16);
  Reply r;
  bool ok = this->transact_(41, r) && r.status == ST_SUCCESS && r.body_len >= 8;
  if (ok) {
    const uint16_t off = get16(r.body + 2);
    const uint32_t len = get32(r.body + 4);
    ok = len >= 32 && off + static_cast<size_t>(len) <= r.msg_len;
    if (ok) {
      const uint8_t *p = r.msg + off;
      const uint64_t unit = static_cast<uint64_t>(get32(p + 24)) * get32(p + 28);
      total = get64(p) * unit;
      free_bytes = get64(p + 8) * unit;
    }
  }
  if (this->connected_)
    this->close_(id);
  return ok;
}

storage::StorageError SMBClient::map_status_(uint32_t status, storage::StorageError fallback) {
  switch (status) {
    case ST_SUCCESS:
      return storage::StorageError::STORAGE_ERROR_OK;
    case 0xC0000034:
    case 0xC000003A:
    case 0xC000000F:
    case 0xC00000CC:
      return storage::StorageError::STORAGE_ERROR_NOT_FOUND;
    case 0xC0000035:
      return storage::StorageError::STORAGE_ERROR_ALREADY_EXISTS;
    case 0xC0000022:
    case 0xC0000043:
    case 0xC0000056:
    case 0xC00000A2:
      return storage::StorageError::STORAGE_ERROR_PERMISSION_DENIED;
    case 0xC0000101:
      return storage::StorageError::STORAGE_ERROR_NOT_EMPTY;
    case 0xC000007F:
      return storage::StorageError::STORAGE_ERROR_NO_SPACE;
    case 0xC00000BA:
    case 0xC0000103:
    case 0xC0000033:
      return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
    case ST_TRANSPORT:
      return storage::StorageError::STORAGE_ERROR_NOT_READY;
    default:
      return fallback;
  }
}

SmbFileHandle *SMBClient::handle_for_(storage::FileHandle *handle) {
  for (auto &file : this->files_) {
    if (&file == handle && file.in_use)
      return &file;
  }
  return nullptr;
}

storage::StorageError SMBClient::get_info(storage::StorageInfo *info) {
  if (info == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  info->id = this->mount_path_;
  info->name = "SMB";
  info->kind = "smb";
  info->block_size = 4096;
  info->is_removable = false;
  info->is_read_only = false;
  info->is_mounted = this->mounted_;
  info->total_bytes = 0;
  info->free_bytes = 0;
  if (this->mounted_) {
    CallLock lock(this);
    uint64_t total = 0, free_bytes = 0;
    if (this->connected_ && this->space_(total, free_bytes)) {
      info->total_bytes = total;
      info->free_bytes = free_bytes;
    }
  }
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SMBClient::open(const char *path, storage::FileHandle *&handle, storage::OpenMode mode) {
  handle = nullptr;
  if (path == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  CallLock lock(this);
  if (!this->ensure_mounted_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  SmbFileHandle *file = nullptr;
  for (auto &f : this->files_) {
    if (!f.in_use) {
      file = &f;
      break;
    }
  }
  if (file == nullptr)
    return storage::StorageError::STORAGE_ERROR_TOO_MANY_OPEN_FILES;
  uint32_t access = ACC_READ_DATA | ACC_READ_ATTRIBUTES | ACC_SYNCHRONIZE;
  uint32_t disposition = DISP_OPEN;
  bool writable = false;
  switch (mode) {
    case storage::OpenMode::OPEN_MODE_READ:
      break;
    case storage::OpenMode::OPEN_MODE_WRITE:
      access |= ACC_WRITE_DATA | ACC_WRITE_ATTRIBUTES;
      disposition = DISP_OVERWRITE_IF;
      writable = true;
      break;
    case storage::OpenMode::OPEN_MODE_APPEND:
      access |= ACC_WRITE_DATA | ACC_WRITE_ATTRIBUTES;
      disposition = DISP_OPEN_IF;
      writable = true;
      break;
    case storage::OpenMode::OPEN_MODE_READ_WRITE:
      access |= ACC_WRITE_DATA | ACC_WRITE_ATTRIBUTES;
      writable = true;
      break;
  }
  SmbAttrs attrs;
  const uint32_t status = this->create_(path, access, disposition, OPT_NON_DIRECTORY, file->id, &attrs);
  if (status != ST_SUCCESS)
    return map_status_(status, storage::StorageError::STORAGE_ERROR_READ_ERROR);
  file->in_use = true;
  file->storage = this;
  file->file = nullptr;
  file->writable = writable;
  file->size = attrs.size;
  file->pos = mode == storage::OpenMode::OPEN_MODE_APPEND ? attrs.size : 0;
  copy_field_(file->path_buf, path);
  file->path = file->path_buf;
  handle = file;
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SMBClient::close(storage::FileHandle *handle) {
  CallLock lock(this);
  SmbFileHandle *file = this->handle_for_(handle);
  if (file == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  file->in_use = false;
  if (!this->connected_)
    return storage::StorageError::STORAGE_ERROR_OK;
  const uint32_t status = this->close_(file->id);
  return status == ST_TRANSPORT ? storage::StorageError::STORAGE_ERROR_OK
                                : map_status_(status, storage::StorageError::STORAGE_ERROR_WRITE_ERROR);
}

storage::StorageError SMBClient::read(storage::FileHandle *handle, uint8_t *buf, size_t len,
                                      size_t *bytes_transferred) {
  if (buf == nullptr || bytes_transferred == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  *bytes_transferred = 0;
  CallLock lock(this);
  SmbFileHandle *file = this->handle_for_(handle);
  if (file == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  if (!this->connected_)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  size_t total = 0;
  while (total < len) {
    const size_t want = std::min<size_t>(len - total, this->max_read_);
    size_t got = 0;
    const uint32_t status = this->read_(file->id, file->pos, buf + total, want, &got);
    if (status != ST_SUCCESS) {
      *bytes_transferred = total;
      return map_status_(status, storage::StorageError::STORAGE_ERROR_READ_ERROR);
    }
    file->pos += got;
    total += got;
    if (got < want)
      break;
  }
  *bytes_transferred = total;
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SMBClient::write(storage::FileHandle *handle, const uint8_t *buf, size_t len,
                                       size_t *bytes_transferred) {
  if (buf == nullptr || bytes_transferred == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  *bytes_transferred = 0;
  CallLock lock(this);
  SmbFileHandle *file = this->handle_for_(handle);
  if (file == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  if (!file->writable)
    return storage::StorageError::STORAGE_ERROR_PERMISSION_DENIED;
  if (!this->connected_)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  size_t total = 0;
  while (total < len) {
    const size_t want = std::min<size_t>(len - total, this->max_write_);
    size_t done = 0;
    const uint32_t status = this->write_(file->id, file->pos, buf + total, want, &done);
    if (status != ST_SUCCESS) {
      *bytes_transferred = total;
      return map_status_(status, storage::StorageError::STORAGE_ERROR_WRITE_ERROR);
    }
    file->pos += done;
    total += done;
    file->size = std::max(file->size, file->pos);
    if (done == 0) {
      *bytes_transferred = total;
      return storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
    }
  }
  *bytes_transferred = total;
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SMBClient::seek(storage::FileHandle *handle, int64_t offset, storage::SeekMode mode) {
  CallLock lock(this);
  SmbFileHandle *file = this->handle_for_(handle);
  if (file == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  int64_t base = 0;
  if (mode == storage::SeekMode::SEEK_MODE_CUR)
    base = static_cast<int64_t>(file->pos);
  else if (mode == storage::SeekMode::SEEK_MODE_END)
    base = static_cast<int64_t>(file->size);
  const int64_t target = base + offset;
  if (target < 0)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  file->pos = static_cast<uint64_t>(target);
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SMBClient::tell(storage::FileHandle *handle, uint64_t *position) {
  CallLock lock(this);
  SmbFileHandle *file = this->handle_for_(handle);
  if (file == nullptr || position == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  *position = file->pos;
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SMBClient::stat(const char *path, storage::FileStat *stat) {
  if (path == nullptr || stat == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  CallLock lock(this);
  if (!this->ensure_mounted_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  SmbFileId id;
  SmbAttrs attrs;
  const uint32_t status = this->create_(path, ACC_READ_ATTRIBUTES | ACC_SYNCHRONIZE, DISP_OPEN, 0, id, &attrs);
  if (status != ST_SUCCESS)
    return map_status_(status, storage::StorageError::STORAGE_ERROR_READ_ERROR);
  this->close_(id);
  const char *name = std::strrchr(path, '/');
  name = name != nullptr ? name + 1 : path;
  std::strncpy(stat->name, name, storage::STORAGE_NAME_MAX);
  stat->name[storage::STORAGE_NAME_MAX] = '\0';
  stat->is_dir = (attrs.attributes & ATTR_DIRECTORY) != 0;
  stat->size = stat->is_dir ? 0 : attrs.size;
  stat->mtime = filetime_to_unix(attrs.mtime_ft);
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SMBClient::list_dir(const char *path, bool (*callback)(const storage::FileStat *entry, void *ctx),
                                          void *ctx) {
  if (path == nullptr || callback == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  std::vector<storage::FileStat, RAMAllocator<storage::FileStat>> entries{
      RAMAllocator<storage::FileStat>(RAMAllocator<storage::FileStat>::ALLOC_EXTERNAL)};
  {
    CallLock lock(this);
    if (!this->ensure_mounted_())
      return storage::StorageError::STORAGE_ERROR_NOT_READY;
    SmbFileId id;
    uint32_t status = this->create_(path, ACC_READ_DATA | ACC_READ_ATTRIBUTES | ACC_SYNCHRONIZE, DISP_OPEN,
                                    OPT_DIRECTORY, id, nullptr);
    if (status != ST_SUCCESS)
      return map_status_(status, storage::StorageError::STORAGE_ERROR_READ_ERROR);
    bool first = true;
    while (true) {
      static constexpr size_t FIXED = 32;
      this->begin_(CMD_QUERY_DIRECTORY);
      uint8_t *b = this->body_();
      std::memset(b, 0, FIXED + 2);
      put16(b, 33);
      b[2] = 37;
      b[3] = first ? 0x01 : 0x00;
      first = false;
      std::memcpy(b + 8, id.bytes, 16);
      put16(b + 24, SMB2_HEADER_SIZE + FIXED);
      put16(b + 26, 2);
      put32(b + 28, this->max_read_ - 512);
      put16(b + FIXED, '*');
      Reply r;
      if (!this->transact_(FIXED + 2, r)) {
        status = ST_TRANSPORT;
        break;
      }
      if (r.status == ST_NO_MORE_FILES) {
        status = ST_SUCCESS;
        break;
      }
      if (r.status != ST_SUCCESS || r.body_len < 8) {
        status = r.status != ST_SUCCESS ? r.status : ST_TRANSPORT;
        break;
      }
      const uint16_t off = get16(r.body + 2);
      const uint32_t len = get32(r.body + 4);
      if (off + static_cast<size_t>(len) > r.msg_len) {
        status = ST_TRANSPORT;
        break;
      }
      const uint8_t *p = r.msg + off;
      for (size_t at = 0; at + 104 <= len;) {
        const uint32_t next = get32(p + at);
        const uint32_t name_len = get32(p + at + 60);
        if (at + 104 + name_len > len)
          break;
        storage::FileStat entry{};
        utf16_to_utf8(p + at + 104, name_len, entry.name, sizeof(entry.name));
        if (std::strcmp(entry.name, ".") != 0 && std::strcmp(entry.name, "..") != 0) {
          entry.is_dir = (get32(p + at + 56) & ATTR_DIRECTORY) != 0;
          entry.size = entry.is_dir ? 0 : get64(p + at + 40);
          entry.mtime = filetime_to_unix(get64(p + at + 24));
          entries.push_back(entry);
        }
        if (next == 0)
          break;
        at += next;
      }
    }
    if (this->connected_)
      this->close_(id);
    if (status != ST_SUCCESS)
      return map_status_(status, storage::StorageError::STORAGE_ERROR_READ_ERROR);
  }
  for (const auto &entry : entries) {
    if (!callback(&entry, ctx))
      break;
  }
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SMBClient::mkdir(const char *path) {
  if (path == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  CallLock lock(this);
  if (!this->ensure_mounted_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  SmbFileId id;
  const uint32_t status =
      this->create_(path, ACC_READ_ATTRIBUTES | ACC_SYNCHRONIZE, DISP_CREATE, OPT_DIRECTORY, id, nullptr);
  if (status != ST_SUCCESS)
    return map_status_(status, storage::StorageError::STORAGE_ERROR_WRITE_ERROR);
  this->close_(id);
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SMBClient::rmdir(const char *path) {
  if (path == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  CallLock lock(this);
  if (!this->ensure_mounted_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  SmbFileId id;
  uint32_t status = this->create_(path, ACC_DELETE | ACC_READ_ATTRIBUTES | ACC_SYNCHRONIZE, DISP_OPEN, OPT_DIRECTORY,
                                  id, nullptr);
  if (status != ST_SUCCESS)
    return map_status_(status, storage::StorageError::STORAGE_ERROR_WRITE_ERROR);
  this->begin_(CMD_SET_INFO);
  uint8_t *b = this->body_();
  std::memset(b, 0, 33);
  put16(b, 33);
  b[2] = 1;
  b[3] = 13;
  put32(b + 4, 1);
  put16(b + 8, SMB2_HEADER_SIZE + 32);
  std::memcpy(b + 16, id.bytes, 16);
  b[32] = 1;
  Reply r;
  status = this->transact_(33, r) ? r.status : ST_TRANSPORT;
  if (this->connected_)
    this->close_(id);
  return map_status_(status, storage::StorageError::STORAGE_ERROR_WRITE_ERROR);
}

storage::StorageError SMBClient::remove(const char *path) {
  if (path == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  CallLock lock(this);
  if (!this->ensure_mounted_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  SmbFileId id;
  uint32_t status = this->create_(path, ACC_DELETE | ACC_READ_ATTRIBUTES | ACC_SYNCHRONIZE, DISP_OPEN,
                                  OPT_NON_DIRECTORY, id, nullptr);
  if (status != ST_SUCCESS)
    return map_status_(status, storage::StorageError::STORAGE_ERROR_WRITE_ERROR);
  this->begin_(CMD_SET_INFO);
  uint8_t *b = this->body_();
  std::memset(b, 0, 33);
  put16(b, 33);
  b[2] = 1;
  b[3] = 13;
  put32(b + 4, 1);
  put16(b + 8, SMB2_HEADER_SIZE + 32);
  std::memcpy(b + 16, id.bytes, 16);
  b[32] = 1;
  Reply r;
  status = this->transact_(33, r) ? r.status : ST_TRANSPORT;
  if (this->connected_)
    this->close_(id);
  return map_status_(status, storage::StorageError::STORAGE_ERROR_WRITE_ERROR);
}

storage::StorageError SMBClient::rename(const char *old_path, const char *new_path) {
  if (old_path == nullptr || new_path == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  CallLock lock(this);
  if (!this->ensure_mounted_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  SmbFileId id;
  uint32_t status =
      this->create_(old_path, ACC_DELETE | ACC_READ_ATTRIBUTES | ACC_SYNCHRONIZE, DISP_OPEN, 0, id, nullptr);
  if (status != ST_SUCCESS)
    return map_status_(status, storage::StorageError::STORAGE_ERROR_WRITE_ERROR);
  status = this->rename_(id, new_path);
  if (this->connected_)
    this->close_(id);
  return map_status_(status, storage::StorageError::STORAGE_ERROR_WRITE_ERROR);
}

void SmbShares::setup() {
  if (this->shares_ == nullptr) {
    ESP_LOGE(TAG, "No network shares");
    return;
  }
  this->shares_->register_type(this);
  this->registered_ = true;
}

bool SmbShares::teardown() {
  if (!this->registered_ || this->shares_ == nullptr)
    return true;
  if (!this->shares_->unregister_type(this))
    return !package_stopping;
  this->registered_ = false;
  return true;
}

void SmbShares::dump_config() { ESP_LOGCONFIG(TAG, "SMB share driver"); }

bool SmbShares::handles(const char *type) const { return std::strcmp(type, "smb") == 0; }

const char *SmbShares::check(network_shares::NetworkShares &shares, const char *share) {
  char value[storage::STORAGE_PATH_MAX + 1];
  if (shares.field(share, "host", value, sizeof(value)) <= 0)
    return "no host";
  if (shares.field(share, "path", value, sizeof(value)) <= 0)
    return "no share name";
  if (shares.field(share, "mount", value, sizeof(value)) <= 0 || value[0] != '/')
    return "no mount point";
  return nullptr;
}

storage::Storage *SmbShares::make(network_shares::NetworkShares &shares, const char *share) {
  void *mem = RAMAllocator<SMBClient>(RAMAllocator<SMBClient>::ALLOC_EXTERNAL).allocate(1);
  if (mem == nullptr)
    return nullptr;
  auto *client = new (mem) SMBClient();
  char value[storage::STORAGE_PATH_MAX + 1];
  shares.field(share, "host", value, sizeof(value));
  client->set_server(value);
  client->set_port(shares.field(share, "port", value, sizeof(value)) > 0 ? static_cast<uint16_t>(std::atoi(value))
                                                                        : SMB_DEFAULT_PORT);
  shares.field(share, "path", value, sizeof(value));
  client->set_share(value);
  client->set_username(shares.field(share, "user", value, sizeof(value)) > 0 ? value : "");
  client->set_password(shares.field(share, "secret", value, sizeof(value)) > 0 ? value : "");
  client->set_domain(shares.field(share, "domain", value, sizeof(value)) > 0 ? value : "");
  shares.field(share, "mount", value, sizeof(value));
  client->set_mount_path(value);
  client->set_auto_connect(shares.flag(share, "auto", true));
  client->set_idle_listener(&SmbShares::idle_, &shares);
  std::memset(value, 0, sizeof(value));
  return client;
}

bool SmbShares::stop(storage::Storage *instance) { return static_cast<SMBClient *>(instance)->stop(true); }

void SmbShares::destroy(storage::Storage *instance) {
  auto *client = static_cast<SMBClient *>(instance);
  client->~SMBClient();
  RAMAllocator<SMBClient>(RAMAllocator<SMBClient>::ALLOC_EXTERNAL).deallocate(client, 1);
}

void SmbShares::idle_(void *ctx, SMBClient *client) {
  static_cast<network_shares::NetworkShares *>(ctx)->instance_idle(client);
}

}  // namespace esphome::smb_client
