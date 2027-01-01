#pragma once

// WARNING: This component is EXPERIMENTAL. The API may change at any time
// without following the normal breaking changes policy. Use at your own risk.

#include "esphome/core/defines.h"
#ifdef USE_ESP_IDF

#include "esphome/components/network/util.h"
#include "esphome/components/socket/socket.h"
#include "esphome/components/storage/storage.h"
#include "esphome/components/network_shares/network_shares.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#ifdef USE_S3_CLIENT_TLS
#include "esphome/components/cert_store/cert_store.h"
#include "mbedtls/build_info.h"
#if MBEDTLS_VERSION_MAJOR < 4
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#endif
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#endif

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

namespace esphome {
namespace s3_client {

// Response of one HTTP exchange: status plus the small subset of headers the client acts on.
// Bodies are streamed into caller storage (read_chunk) or a bounded accumulator (list/stat).
struct HttpResponse {
  int status{0};
  uint64_t content_length{0};
  bool has_content_length{false};
  bool chunked{false};
  uint32_t date_epoch{0};  // Date: header, parsed; 0 if absent/unparsable
  uint64_t last_modified_epoch{0};
  bool close_requested{false};  // server sent Connection: close -> do not reuse the socket
};

// One TCP (optionally TLS) connection to the endpoint. It is kept open across requests
// (keep-alive) and reused by S3Client; a full TLS handshake happens only on the first request or
// after the server closes the connection, and a saved TLS session lets even a reconnect resume
// with an abbreviated handshake. All blocking I/O runs under the storage worker's serialization
// (task-safe), so the single shared connection is only ever touched from one context at a time.
class S3Connection {
 public:
  bool open(const char *host, uint16_t port, uint32_t timeout_ms);
#ifdef USE_S3_CLIENT_TLS
  bool start_tls(const char *host, const mbedtls_ssl_config *conf);
#endif
  // Fully sends `len` bytes; false on any socket/TLS error.
  bool send_all(const uint8_t *data, size_t len);
  // Reads up to `len` bytes; returns <0 on error, 0 on orderly close.
  int recv_some(uint8_t *buf, size_t len);
  void close();
  ~S3Connection() { this->close(); }

  // True while the socket (and TLS session, if any) is open and usable for another request. A
  // request that reads a keep-alive response leaves this true; a Connection: close, an error, or a
  // dead socket clears it so the caller reconnects.
  bool is_open() const { return this->sock_ != nullptr; }
  bool is_tls() const {
#ifdef USE_S3_CLIENT_TLS
    return this->tls_active_;
#else
    return false;
#endif
  }
  // Endpoint identity this connection was opened for, so the client can tell a reusable connection
  // from one that must be torn down because the target changed.
  const std::string &opened_host() const { return this->opened_host_; }
  uint16_t opened_port() const { return this->opened_port_; }

 private:
  std::unique_ptr<esphome::socket::Socket> sock_;
  uint32_t timeout_ms_{10000};
  std::string opened_host_;
  uint16_t opened_port_{0};
#ifdef USE_S3_CLIENT_TLS
  bool tls_active_{false};
  mbedtls_ssl_context ssl_{};
  static int tls_send_(void *ctx, const unsigned char *buf, size_t len);
  static int tls_recv_(void *ctx, unsigned char *buf, size_t len);

 public:
  // Save this connection's TLS session (after a full handshake) into `out`, and seed the next
  // handshake from a previously saved session for an abbreviated (resumed) handshake -- the
  // expensive asymmetric step is skipped when the server honours the ticket/id. Ownership of the
  // mbedtls_ssl_session stays with the caller (the S3Client, which persists it across reconnects).
  bool save_session(mbedtls_ssl_session *out) const;
  void set_resume_session(mbedtls_ssl_session *sess) { this->resume_session_ = sess; }

 private:
  mbedtls_ssl_session *resume_session_{nullptr};
#endif
};

// NetworkStorage already derives from Component via storage::Storage -- adding Component
// directly again would create an ambiguous (diamond) base.
class S3Client final : public storage::NetworkStorage, public storage::MountableStorage {
 public:
  using IdleFn = void (*)(void *ctx, S3Client *client);

  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }
  bool stop(bool wait);
  void set_idle_listener(IdleFn fn, void *ctx) {
    this->idle_fn_ = fn;
    this->idle_ctx_ = ctx;
  }

  void set_endpoint(const std::string &endpoint) { this->endpoint_ = endpoint; }
  // Optional path prefix the endpoint sits behind (a reverse proxy exposing the bucket under a
  // location, e.g. "/shop-files"). Normalised to start with '/' and not end with one; "/" means
  // no prefix. The endpoint stays a bare host.
  void set_base_path(const std::string &base_path) { this->base_path_ = base_path; }
  void set_port(uint16_t port) { this->port_ = port; }
  void set_bucket(const std::string &bucket) { this->bucket_ = bucket; }
  void set_region(const std::string &region) { this->region_ = region; }
  void set_access_key(const std::string &k) { this->access_key_ = k; }
  void set_secret_key(const std::string &k) { this->secret_key_ = k; }
  void set_path_style(bool v) { this->path_style_ = v; }
  void set_auto_connect(bool v) { this->auto_connect_ = v; }
#ifdef USE_S3_CLIENT_TLS
  void set_tls(bool v) { this->tls_ = v; }
  void set_tls_names(const char *ca, const char *client);
  void set_cert_store(cert_store::CertStore *store) { this->cert_store_ = store; }
#endif

  void set_mount_path(const char *mount_path) {
    std::strncpy(this->mount_, mount_path, sizeof(this->mount_) - 1);
    this->set_mount_path_(this->mount_);
  }
  bool is_mounted() const { return this->mounted_; }
  // No-RTTI downcast hook -- see PathStorage::as_mountable().
  storage::MountableStorage *as_mountable() override { return this; }

  // ---- MountableStorage ----
  uint8_t get_mount_caps() const override { return MOUNT_CAP_MOUNT | MOUNT_CAP_UNMOUNT; }
  storage::StorageError mount() override;
  storage::StorageError unmount() override;

  // ---- NetworkStorage / PathStorage ----
  storage::StorageError connect() override { return this->mount(); }
  storage::StorageError disconnect() override { return this->unmount(); }
  storage::StorageError get_info(storage::StorageInfo *info) override;
  uint8_t get_capabilities() const override { return storage::STORAGE_CAP_IO_TASK_SAFE; }
  storage::StorageError stat(const char *path, storage::FileStat *st) override;
  storage::StorageError list_dir(const char *path, bool (*callback)(const storage::FileStat *entry, void *ctx),
                                 void *ctx) override;
  storage::StorageError mkdir(const char *path) override;
  storage::StorageError rmdir(const char *path) override;
  storage::StorageError remove(const char *path) override;
  storage::StorageError rename(const char *old_path, const char *new_path) override;
  storage::StorageError read_chunk(const char *path, uint8_t *buf, uint64_t offset, size_t len,
                                   size_t *bytes_transferred) override;
  storage::StorageError write_chunk(const char *path, const uint8_t *buf, uint64_t offset, size_t len,
                                    size_t *bytes_transferred) override;
  storage::StorageError truncate(const char *path, uint64_t size) override;
  storage::StorageError write_done(const char *path, uint64_t size) override;

 protected:
  struct WriteEpisode {
    bool active{false};
    char key[storage::STORAGE_PATH_MAX]{};
    uint8_t *data{nullptr};
    size_t size{0};
    size_t cap{0};
    uint32_t last_ms{0};
  };
  storage::StorageError flush_episode_();
  void drop_episode_();
  bool episode_matches_(const char *key) const;
  bool episode_reserve_(size_t need);
  storage::StorageError flush_if_key_(const char *key);

  // ---- request plumbing ----
  // Performs one signed request. `body`/`body_len` is the payload (PUT); the response body is
  // either copied into `out` (up to out_cap, rest drained), streamed nowhere (out == nullptr),
  // or appended to `accum` when non-null (bounded by accum_limit). Exactly one of out/accum.
  storage::StorageError request_(const char *method, const std::string &key_enc, const std::string &query,
                                 const uint8_t *body, size_t body_len, const char *extra_header, uint8_t *out,
                                 size_t out_cap, size_t *out_len, std::string *accum, size_t accum_limit,
                                 HttpResponse *resp, bool retrying_skew = false);
  storage::StorageError map_status_(int status) const;
  std::string host_() const;
  std::string uri_for_(const std::string &key_enc) const;
  static std::string uri_encode_(const char *s, bool keep_slash);
  std::string key_of_(const char *path) const;  // strips the leading '/'

  // ---- SigV4 ----
  void signing_key_(const char *yyyymmdd, uint8_t out[32]);
  std::string authorization_(const char *method, const std::string &canonical_uri, const std::string &query,
                             const std::string &host, const char *amz_date, const char *yyyymmdd,
                             const char *amz_name = nullptr, const char *amz_value = nullptr);
  uint32_t now_epoch_() const;

  std::string endpoint_;
  std::string base_path_;  // normalised prefix, empty for "/" (no prefix)
  uint16_t port_{443};
  std::string bucket_;
  std::string region_{"us-east-1"};
  std::string access_key_;
  std::string secret_key_;
  bool path_style_{true};
  bool auto_connect_{true};
#ifdef USE_S3_CLIENT_TLS
  enum class TlsState : uint8_t { NONE, LOADING, READY, FAILED };
  void start_tls_load_();
  void tls_free_();
  bool tls_{false};
  cert_store::CertStore *cert_store_{nullptr};
  cert_store::TlsRefs tls_refs_{};
  char tls_ca_name_[cert_store::CertStore::CERT_NAME_MAX + 1]{};
  char tls_client_name_[cert_store::CertStore::CERT_NAME_MAX + 1]{};
  std::atomic<TlsState> tls_state_{TlsState::NONE};
  bool tls_init_{false};
  mbedtls_ssl_config conf_{};
  cert_store::TlsMaterial tls_material_{};
#if MBEDTLS_VERSION_MAJOR < 4
  mbedtls_ctr_drbg_context drbg_{};
  mbedtls_entropy_context entropy_{};
#endif
#endif

  bool ensure_mounted_();
  void start_mount_(bool requested);

  std::atomic<bool> mount_on_worker_{false};
  std::atomic<bool> stopping_{false};
  bool mounted_{false};
  char mount_[storage::STORAGE_PATH_MAX + 1]{};
  IdleFn idle_fn_{nullptr};
  void *idle_ctx_{nullptr};

  // Persistent connection reused across requests to avoid a fresh TCP+TLS handshake every call.
  // Owned here, driven only from the worker context (all S3 ops are serialised through the worker),
  // torn down and rebuilt transparently when the server closes it or it goes stale. conn_valid_
  // tracks whether conn_ currently holds a usable open connection.
  S3Connection conn_;
  bool conn_valid_{false};
#ifdef USE_S3_CLIENT_TLS
  // Saved TLS session for resumption: after the first full handshake we keep the session so a
  // later reconnect can resume it (abbreviated handshake) instead of paying the full asymmetric
  // cost again. Valid only while have_session_ is true.
  mbedtls_ssl_session saved_session_{};
  bool have_session_{false};
#endif
  int32_t clock_offset_{0};    // server Date minus local time(), learned at mount()
  char signing_day_[9]{};      // cached key derivation, one HMAC chain per UTC day
  uint8_t signing_key_cache_[32]{};
  WriteEpisode episode_{};
  RAMAllocator<uint8_t> episode_alloc_{};
};

class S3Shares : public Component, public network_shares::ShareType {
 public:
  void set_network_shares(network_shares::NetworkShares *shares) { this->shares_ = shares; }
#ifdef USE_S3_CLIENT_TLS
  void set_cert_store(cert_store::CertStore *store) { this->cert_store_ = store; }
#endif
  void setup() override;
  bool teardown() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  bool handles(const char *type) const override;
  const char *check(network_shares::NetworkShares &shares, const char *share) override;
  storage::Storage *make(network_shares::NetworkShares &shares, const char *share) override;
  bool stop(storage::Storage *instance) override;
  void destroy(storage::Storage *instance) override;
  bool mounted(storage::Storage *instance) const override {
    return static_cast<S3Client *>(instance)->is_mounted();
  }

 protected:
  static void idle_(void *ctx, S3Client *client);
  network_shares::NetworkShares *shares_{nullptr};
#ifdef USE_S3_CLIENT_TLS
  cert_store::CertStore *cert_store_{nullptr};
#endif
  bool registered_{false};
};

}
}

#endif
