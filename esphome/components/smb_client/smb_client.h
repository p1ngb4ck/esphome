#pragma once

#include "esphome/core/defines.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/storage/storage.h"
#include "esphome/components/network_shares/network_shares.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

#ifdef USE_ESP32
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#endif

namespace esphome::smb_client {

static constexpr uint16_t SMB_DEFAULT_PORT = 445;
static constexpr size_t SMB2_HEADER_SIZE = 64;
static constexpr size_t SMB_IO_MAX = 65536;
static constexpr size_t SMB_REPLY_CAP = SMB_IO_MAX + 512;
static constexpr size_t SMB_REQUEST_CAP = 1536;
static constexpr size_t SMB_MAX_OPEN_FILES = 4;
static constexpr size_t SMB_FIELD_MAX = 128;

struct SmbFileId {
  uint8_t bytes[16]{};
};

struct SmbFileHandle : public storage::FileHandle {
  SmbFileId id;
  uint64_t pos{0};
  uint64_t size{0};
  bool writable{false};
  char path_buf[storage::STORAGE_PATH_MAX + 1]{};
};

struct SmbAttrs {
  uint64_t size{0};
  uint64_t mtime_ft{0};
  uint32_t attributes{0};
};

class SMBClient final : public storage::FilesystemStorage, public storage::MountableStorage {
 public:
  using IdleFn = void (*)(void *ctx, SMBClient *client);

  SMBClient() = default;
  ~SMBClient() override;

  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }
  bool mount_settled() const override { return this->mounted_ || this->failed_; }
  bool stop(bool wait);
  void set_idle_listener(IdleFn fn, void *ctx) {
    this->idle_fn_ = fn;
    this->idle_ctx_ = ctx;
  }

  void set_server(const char *server) { copy_field_(this->server_, server); }
  void set_port(uint16_t port) { this->port_ = port; }
  void set_share(const char *share);
  void set_username(const char *user) { copy_field_(this->user_, user); }
  void set_password(const char *password) { copy_field_(this->password_, password); }
  void set_domain(const char *domain) { copy_field_(this->domain_, domain); }
  void set_mount_path(const char *mount_path) {
    std::strncpy(this->mount_, mount_path, sizeof(this->mount_) - 1);
    this->set_mount_path_(this->mount_);
  }
  void set_auto_connect(bool auto_connect) { this->auto_connect_ = auto_connect; }
  bool is_mounted() const { return this->mounted_; }

  storage::MountableStorage *as_mountable() override { return this; }
  uint8_t get_capabilities() const override {
    return storage::STORAGE_CAP_IO_TASK_SAFE | storage::STORAGE_CAP_RENAME;
  }

  storage::StorageError get_info(storage::StorageInfo *info) override;
  storage::StorageError mount() override;
  storage::StorageError unmount() override;
  storage::StorageError sync() override { return storage::StorageError::STORAGE_ERROR_OK; }
  storage::StorageError open(const char *path, storage::FileHandle *&handle, storage::OpenMode mode) override;
  storage::StorageError close(storage::FileHandle *handle) override;
  storage::StorageError read(storage::FileHandle *handle, uint8_t *buf, size_t len, size_t *bytes_transferred) override;
  storage::StorageError write(storage::FileHandle *handle, const uint8_t *buf, size_t len,
                              size_t *bytes_transferred) override;
  storage::StorageError seek(storage::FileHandle *handle, int64_t offset, storage::SeekMode mode) override;
  using storage::FilesystemStorage::seek;
  storage::StorageError tell(storage::FileHandle *handle, uint64_t *position) override;
  storage::StorageError stat(const char *path, storage::FileStat *stat) override;
  storage::StorageError list_dir(const char *path, bool (*callback)(const storage::FileStat *entry, void *ctx),
                                 void *ctx) override;
  storage::StorageError mkdir(const char *path) override;
  storage::StorageError rmdir(const char *path) override;
  storage::StorageError remove(const char *path) override;
  storage::StorageError rename(const char *old_path, const char *new_path) override;

 protected:
  class CallLock {
   public:
    explicit CallLock(SMBClient *client);
    ~CallLock();
    CallLock(const CallLock &) = delete;
    CallLock &operator=(const CallLock &) = delete;

   private:
    SMBClient *client_;
  };

  struct Reply {
    uint32_t status{0};
    const uint8_t *body{nullptr};
    size_t body_len{0};
    const uint8_t *msg{nullptr};
    size_t msg_len{0};
  };

  template<size_t N> static void copy_field_(char (&out)[N], const char *in) {
    std::strncpy(out, in != nullptr ? in : "", N - 1);
    out[N - 1] = '\0';
  }
  bool configured_() const { return this->server_[0] != '\0' && this->share_[0] != '\0'; }

  bool ensure_mounted_();
  void start_mount_(bool requested);
  storage::StorageError mount_blocking_();
  void set_mounted_(bool mounted);
  void note_mount_change_();
  void drop_connection_();

  bool connect_socket_();
  void close_socket_();
  bool send_all_(const uint8_t *data, size_t len);
  bool recv_all_(uint8_t *data, size_t len);
  void begin_(uint16_t command);
  uint8_t *body_() { return this->req_ + SMB2_HEADER_SIZE; }
  bool transact_(size_t body_len, Reply &reply, const uint8_t *payload = nullptr, size_t payload_len = 0);
  void sign_(uint8_t *header, const uint8_t *rest, size_t rest_len, const uint8_t *payload, size_t payload_len,
             uint8_t *out);

  bool negotiate_();
  bool session_setup_();
  bool tree_connect_();
  void tree_disconnect_();
  void logoff_();

  size_t put_path_(uint8_t *out, size_t cap, const char *path);
  uint32_t create_(const char *path, uint32_t access, uint32_t disposition, uint32_t options, SmbFileId &id,
                   SmbAttrs *attrs);
  uint32_t close_(const SmbFileId &id);
  uint32_t read_(const SmbFileId &id, uint64_t offset, uint8_t *buf, size_t len, size_t *got);
  uint32_t write_(const SmbFileId &id, uint64_t offset, const uint8_t *buf, size_t len, size_t *done);
  uint32_t set_end_of_file_(const SmbFileId &id, uint64_t size);
  uint32_t rename_(const SmbFileId &id, const char *new_path);
  bool space_(uint64_t &total, uint64_t &free_bytes);

  size_t ntlm_negotiate_(uint8_t *out, size_t cap);
  size_t ntlm_authenticate_(const uint8_t *challenge, size_t challenge_len, uint8_t *out, size_t cap);

  static storage::StorageError map_status_(uint32_t status, storage::StorageError fallback);
  SmbFileHandle *handle_for_(storage::FileHandle *handle);

  char server_[SMB_FIELD_MAX]{};
  char share_[SMB_FIELD_MAX]{};
  char user_[SMB_FIELD_MAX]{};
  char password_[SMB_FIELD_MAX]{};
  char domain_[SMB_FIELD_MAX]{};
  char mount_[storage::STORAGE_PATH_MAX + 1]{};
  uint16_t port_{SMB_DEFAULT_PORT};
  bool auto_connect_{true};

  int socket_{-1};
  bool connected_{false};
  bool mounted_{false};
  bool failed_{false};
  uint64_t message_id_{0};
  uint64_t session_id_{0};
  uint32_t tree_id_{0};
  uint16_t dialect_{0};
  uint32_t max_read_{SMB_IO_MAX};
  uint32_t max_write_{SMB_IO_MAX};
  bool signing_{false};
  uint8_t session_key_[16]{};

  uint8_t *reply_{nullptr};
  uint8_t *req_{nullptr};

  SmbFileHandle files_[SMB_MAX_OPEN_FILES];

  uint32_t last_inline_mount_ms_{0};
  std::atomic<bool> mount_on_worker_{false};
  std::atomic<bool> mount_changed_{false};
  std::atomic<bool> stopping_{false};
  IdleFn idle_fn_{nullptr};
  void *idle_ctx_{nullptr};

#ifdef USE_ESP32
  StaticSemaphore_t lock_storage_;
  SemaphoreHandle_t lock_{nullptr};
#endif
};

class SmbShares : public Component, public network_shares::ShareType {
 public:
  void set_network_shares(network_shares::NetworkShares *shares) { this->shares_ = shares; }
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
    return static_cast<SMBClient *>(instance)->is_mounted();
  }

 protected:
  static void idle_(void *ctx, SMBClient *client);
  network_shares::NetworkShares *shares_{nullptr};
  bool registered_{false};
};

}  // namespace esphome::smb_client
