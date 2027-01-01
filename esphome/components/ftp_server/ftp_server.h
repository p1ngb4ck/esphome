#pragma once

#include "esphome/core/defines.h"

#ifdef USE_FTP_SERVER

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/static_task.h"
#include "esphome/components/storage/storage.h"
#include "esphome/components/storage/storage_worker.h"
#include "esphome/components/package_manager/package_manager.h"
#ifdef USE_FTP_SERVER_TLS
#include "esphome/components/cert_store/cert_store.h"
#include "mbedtls/build_info.h"
#if MBEDTLS_VERSION_MAJOR < 4
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#endif
#include "mbedtls/ssl.h"
#endif

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <functional>
#include <vector>

namespace esphome::ftp {

class FtpServer : public Component {
 public:
  static FtpServer *create();

  void setup() override;
  bool teardown() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void set_port(uint16_t port) { this->port_ = port; }
  void set_root(const char *root) { this->root_ = root; }
  void set_max_sessions(uint8_t count) { this->max_sessions_ = count; }
  void set_package_manager(package_manager::PackageManager *pm) { this->pm_ = pm; }
#ifdef USE_FTP_TFTP_SERVER
  void set_tftp(bool enabled, uint16_t port, bool write, uint32_t max_file_size) {
    this->tftp_enabled_ = enabled;
    this->tftp_port_ = port;
    this->tftp_write_ = write;
    this->tftp_max_ = max_file_size;
  }
#endif
#ifdef USE_FTP_SERVER_TLS
  void set_tls(bool tls) { this->tls_ = tls; }
  void set_tls_certificate(const char *name) { this->tls_name_ = name != nullptr ? name : ""; }
  void set_cert_store(cert_store::CertStore *store) { this->cert_store_ = store; }
#endif

 protected:
  static constexpr uint8_t MAX_SESSIONS = 4;
  static constexpr size_t PATH_MAX_LEN = 256;
  static constexpr size_t LINE_MAX_LEN = 512;
  static constexpr size_t CHUNK = 4096;
  static constexpr size_t LIST_MAX = 2000;

  struct Session {
    int ctrl{-1};
    int pasv{-1};
    bool write{false};
    bool logged{false};
    bool prot_p{false};
    uint64_t rest{0};
    size_t line_len{0};
#ifdef USE_FTP_SERVER_TLS
    mbedtls_ssl_context *ctrl_tls{nullptr};
#endif
    char cwd[PATH_MAX_LEN]{};
    char root[PATH_MAX_LEN]{};
    char rnfr[PATH_MAX_LEN]{};
    char name[64]{};
    char line[LINE_MAX_LEN]{};
  };
  using Entries = std::vector<storage::FileStat, RAMAllocator<storage::FileStat>>;
#ifdef USE_FTP_SERVER_TLS
  using Tls = mbedtls_ssl_context;
  enum class TlsState : uint8_t { NONE, LOADING, READY, FAILED };
#else
  using Tls = void;
#endif

  static void task_entry_(void *arg);
  void run_();
  void park_();
  bool open_listener_(int *fd, uint16_t port, int type);
  bool open_wake_();
  void accept_();
  void close_session_(Session &s);
  void input_(Session &s);
  void command_(Session &s, char *line);
  void reply_(Session &s, const char *text);
  bool path_of_(const Session &s, const char *arg, char *out) const;
  storage::PathStorage *resolve_(const char *full, const char **rel) const;
  void on_loop_(std::function<void()> &&op);
  void note_changed_(const char *full);
  storage::StorageError await_(std::function<storage::StorageError(storage::CompletionCallback &&)> &&start);
  bool may_write_(const Session &s) const { return s.logged && s.write; }
  bool login_(Session &s, const char *password);
  void pasv_(Session &s, bool extended);
  int data_accept_(Session &s, Tls **tls);
  void data_close_(int fd, Tls *tls);
  void list_(Session &s, const char *arg, uint8_t style);
  void retr_(Session &s, const char *arg);
  void stor_(Session &s, const char *arg);
  storage::StorageError read_piece_(const storage::StreamHandle &handle, uint8_t *buf, size_t len, size_t *got);
  storage::StorageError write_piece_(const storage::StreamHandle &handle, const uint8_t *data, size_t len);
  storage::StorageError stat_(const char *full, storage::FileStat *st);
  storage::StorageError list_dir_(const char *full, Entries *entries, size_t max);
  storage::StorageError remove_(const char *full, bool recursive);
  storage::StorageError remove_dir_(const char *full);
  storage::StorageError make_dir_(const char *full);
  uint8_t *take_buffer_();
  void give_buffer_();
  static bool send_all_(int fd, Tls *tls, const void *data, size_t len);
  static ssize_t recv_(int fd, Tls *tls, void *buf, size_t len);
#ifdef USE_FTP_SERVER_TLS
  void start_tls_load_();
  void tls_free_();
  bool tls_ready_() const { return this->tls_state_.load() == TlsState::READY; }
  Tls *tls_accept_(int fd);
  static void tls_close_(Tls *&tls);
  void auth_tls_(Session &s);
#endif
#ifdef USE_FTP_TFTP_SERVER
  void tftp_request_();
  void tftp_error_(int fd, const void *to, uint32_t to_len, uint16_t code, const char *text);
  void tftp_send_file_(int fd, const void *to, uint32_t to_len, const char *full);
  void tftp_receive_file_(int fd, const void *to, uint32_t to_len, const char *full);
#endif

  uint16_t port_{21};
  const char *root_{"/"};
  uint8_t max_sessions_{2};
  package_manager::PackageManager *pm_{nullptr};
  Session *sessions_{nullptr};
  int listen_fd_{-1};
  int wake_fd_{-1};
  uint16_t wake_port_{0};
  std::atomic<bool> stop_{false};
  std::atomic<bool> parked_{false};
  bool wake_sent_{false};
  StaticTask task_;
  storage::StorageError cb_err_{storage::StorageError::STORAGE_ERROR_OK};
  uint8_t *buf_{nullptr};
#ifdef USE_FTP_TFTP_SERVER
  bool tftp_enabled_{false};
  uint16_t tftp_port_{69};
  bool tftp_write_{false};
  uint32_t tftp_max_{0};
  int tftp_fd_{-1};
#endif
#ifdef USE_FTP_SERVER_TLS
  bool tls_{false};
  const char *tls_name_{""};
  cert_store::CertStore *cert_store_{nullptr};
  std::atomic<TlsState> tls_state_{TlsState::NONE};
  bool tls_init_{false};
  mbedtls_ssl_config conf_{};
  cert_store::TlsMaterial tls_material_{};
#if MBEDTLS_VERSION_MAJOR < 4
  mbedtls_ctr_drbg_context drbg_{};
  mbedtls_entropy_context entropy_{};
#endif
#endif
};

}

#endif
