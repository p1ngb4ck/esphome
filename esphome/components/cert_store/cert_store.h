#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP_IDF

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/storage/storage.h"
#include "esphome/components/storage/storage_worker.h"
#ifdef USE_CERT_STORE_LINK
#include "esphome/components/relay_link/relay_link.h"
#endif

#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace esphome::cert_store {

enum class CertSource : uint8_t { NONE, EMBEDDED, STORAGE, NAMED };

enum class PemKind : char { CERT = 'c', KEY = 'k' };

struct CertRef {
  CertSource source{CertSource::NONE};
  const char *data{nullptr};
  size_t len{0};
};

struct TlsRefs {
  CertRef ca;
  CertRef cert;
  CertRef key;
};

struct TlsMaterial {
  mbedtls_x509_crt ca;
  mbedtls_x509_crt cert;
  mbedtls_pk_context key;
  void init() {
    mbedtls_x509_crt_init(&this->ca);
    mbedtls_x509_crt_init(&this->cert);
    mbedtls_pk_init(&this->key);
  }
  void free() {
    mbedtls_x509_crt_free(&this->ca);
    mbedtls_x509_crt_free(&this->cert);
    mbedtls_pk_free(&this->key);
  }
};

class CertStore : public Component {
 public:
  using ApplyCallback = std::function<void(storage::StorageError)>;
  using PemCallback = std::function<void(storage::StorageError, char *pem, size_t len)>;
  using NamesCallback = std::function<void(storage::StorageError, const char *names)>;
  using Rng = int (*)(void *, unsigned char *, size_t);

  static constexpr size_t CERT_NAME_MAX = 31;

  static CertStore *create();
  static bool valid_name(const char *name);
  static void free_pem(char *pem);

  void setup() override;
  bool teardown() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  void set_directory(const char *directory) { this->directory_ = directory; }
#ifdef USE_CERT_STORE_LINK
  void set_relay_link(relay_link::RelayLink *link) { this->link_ = link; }
  void set_relay(bool relay) { this->relay_source_ = relay; }
  void add_http_source(const char *url) {
    if (this->http_count_ < MAX_HTTP)
      this->http_sources_[this->http_count_++] = url;
  }
#endif

  bool busy() const { return this->op_ != OP_NONE; }
  void when_idle(const void *owner, std::function<void()> &&callback);
  void cancel_idle(const void *owner);

  void apply_async(mbedtls_ssl_config *conf, TlsMaterial *out, const TlsRefs &refs, Rng rng, void *rng_ctx,
                   ApplyCallback &&done);
  void read_pem(const char *name, PemKind kind, PemCallback &&done);
  void import_files(const char *name, const char *cert_path, const char *key_path, ApplyCallback &&done);
  void remove(const char *name, ApplyCallback &&done);
  void list_names(NamesCallback &&done);

 protected:
  static constexpr size_t MAX_BYTES = 10240;
  static constexpr size_t NVS_CHUNK = 3800;
  static constexpr uint8_t PEM_CHUNKS = (MAX_BYTES + NVS_CHUNK - 1) / NVS_CHUNK;
  static constexpr uint8_t MAX_HTTP = 4;
  static constexpr uint8_t NO_SOURCE = 0xFF;
  static constexpr size_t KEY_SIZE = 16;
  enum Step : uint8_t { STEP_CA, STEP_CERT, STEP_KEY, STEP_DONE };
  enum Op : uint8_t { OP_NONE, OP_APPLY, OP_READ, OP_IMPORT, OP_REMOVE, OP_LIST };

  struct NvsJob {
    char name[CERT_NAME_MAX + 1];
    PemKind kind;
    char meta_key[KEY_SIZE];
    char meta[16];
    char count_key[KEY_SIZE];
    char count[12];
    uint8_t index_chunks;
    char *index;
    char *index_keys;
    storage::KvRead *index_reads;
    char *cert_pem;
    size_t cert_len;
    char *key_pem;
    size_t key_len;
    char pem_keys[PEM_CHUNKS][KEY_SIZE];
    storage::KvRead pem_reads[PEM_CHUNKS];
    char key_path[storage::STORAGE_VFS_PATH_MAX + 1];
    uint8_t old_index_chunks;
    storage::KvItem *items;
    char *item_keys;
    size_t item_count;
    size_t item_cap;
    char *chunk_text;
    size_t text_off;
    size_t text_cap;
  };

  const CertRef &ref_(uint8_t step) const;
  bool begin_(Op op);
  void next_();
  void load_(const CertRef &ref, PemKind kind);
  void named_fallback_();
  void loaded_(const uint8_t *data, size_t len);
  void deliver_pem_();
  void finish_(storage::StorageError err);
  bool read_path_(const char *path);
  void on_stat_(storage::PathStorage *ps, const std::string &name, storage::StorageError err);
  void issue_read_();
  void on_open_(storage::StorageError err);
  void on_read_(storage::StorageError err);
  void on_closed_(storage::StorageError err);
  void file_loaded_();
  void read_failed_(storage::StorageError err);
  bool grow_(size_t need);
  void release_buffer_();
  char *take_buffer_(size_t *len);

  bool nvs_ready_() const;
  bool job_alloc_(const char *name, PemKind kind);
  void job_free_();
  void key_for_(char *out, char prefix, const char *name, int chunk) const;
  void nvs_read_meta_();
  void nvs_meta_read_(storage::StorageError err);
  uint8_t meta_chunks_(PemKind kind) const;
  void nvs_read_pem_(uint8_t chunks);
  void nvs_pem_read_(storage::StorageError err, uint8_t chunks);
  void nvs_not_found_();
  void nvs_read_index_();
  void nvs_index_count_read_(storage::StorageError err);
  void nvs_index_read_(storage::StorageError err);
  bool index_has_(const char *name) const;
  void index_put_(const char *name, bool add);
  void index_done_();
  bool prepare_items_(size_t items, size_t text);
  bool add_item_(const char *key, const char *value, size_t len, char type);
  bool add_pem_items_(char prefix, const char *pem, size_t len, uint8_t *chunks);
  bool add_index_items_();
  void import_write_();
  void remove_write_();
  void write_items_();
  void nvs_written_(storage::StorageError err);

#ifdef USE_CERT_STORE_LINK
  uint8_t next_source_(uint8_t from) const;
  bool fetch_remote_(uint8_t from);
  static void fetch_job_(void *ctx, uint16_t source);
#endif

  const char *directory_{nullptr};
#ifdef USE_CERT_STORE_LINK
  relay_link::RelayLink *link_{nullptr};
  bool relay_source_{false};
  const char *http_sources_[MAX_HTTP]{};
  uint8_t http_count_{0};
#endif

  Op op_{OP_NONE};
  uint8_t step_{STEP_DONE};
  PemKind step_kind_{PemKind::CERT};
  bool from_directory_{false};
  bool import_key_step_{false};
  mbedtls_ssl_config *conf_{nullptr};
  TlsMaterial *out_{nullptr};
  TlsRefs refs_{};
  Rng rng_{nullptr};
  void *rng_ctx_{nullptr};
  ApplyCallback done_;
  PemCallback pem_done_;
  NamesCallback names_done_;
  struct IdleWaiter {
    const void *owner;
    std::function<void()> callback;
  };
  std::vector<IdleWaiter, RAMAllocator<IdleWaiter>> idle_waiters_{
      RAMAllocator<IdleWaiter>(RAMAllocator<IdleWaiter>::ALLOC_EXTERNAL)};
  NvsJob *job_{nullptr};
  char path_[storage::STORAGE_VFS_PATH_MAX + 1]{};
  storage::FileStat stat_{};
  storage::StreamHandle stream_{};
  bool stream_open_{false};
  uint8_t *buf_{nullptr};
  size_t buf_cap_{0};
  size_t buf_off_{0};
  size_t last_read_{0};
};

extern CertStore *global_cert_store;

class CertPending {
 public:
  CertPending() {
    note_registration(
        [](void *target, void *, void *) {
          if (static_cast<CertPending *>(target)->pending_ > 0)
            retry_registration_undo();
        },
        this, nullptr, nullptr);
  }

 protected:
  uint16_t pending_{0};
};

template<typename... Ts> class ListAction : public Action<Ts...>, public Parented<CertStore>, public CertPending {
 public:
  using TextFn = const char *(*) ();
  TEMPLATABLE_VALUE(std::string, current)
  TEMPLATABLE_VALUE(int, offset)
  void add_row(Trigger<std::string> *row) { this->rows_.push_back(row); }
  void set_first(TextFn first) { this->first_ = first; }
  void set_last(TextFn last) { this->last_ = last; }
  Trigger<std::string, int, int> *get_list_trigger() { return &this->list_trigger_; }
  Trigger<std::string> *get_error_trigger() { return &this->error_trigger_; }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr) {
      this->error_trigger_.trigger(std::string(storage::error_to_string(storage::StorageError::STORAGE_ERROR_NOT_READY)));
      this->list_trigger_.trigger(this->options_(std::string(), 0), 0, 0);
      return;
    }
    std::string current = this->current_.value_or(x..., std::string());
    const int offset = std::max(0, this->offset_.value_or(x..., 0));
    this->pending_++;
    this->parent_->list_names([this, current, offset](storage::StorageError err, const char *names) {
      this->pending_--;
      if (err != storage::StorageError::STORAGE_ERROR_OK) {
        this->error_trigger_.trigger(std::string(storage::error_to_string(err)));
        this->list_trigger_.trigger(this->options_(std::string(), 0), 0, 0);
        return;
      }
      std::string joined;
      int count = 0;
      int selected = 0;
      for (const char *at = names != nullptr ? names : ""; *at != '\0';) {
        const char *comma = std::strchr(at, ',');
        const size_t len = comma != nullptr ? static_cast<size_t>(comma - at) : std::strlen(at);
        if (len != 0) {
          if (count != 0)
            joined += '\n';
          joined.append(at, len);
          if (count >= offset && static_cast<size_t>(count - offset) < this->rows_.size())
            this->rows_[count - offset]->trigger(std::string(at, len));
          count++;
          if (current.size() == len && current.compare(0, len, at, len) == 0)
            selected = count;
        }
        if (comma == nullptr)
          break;
        at = comma + 1;
      }
      this->list_trigger_.trigger(this->options_(joined, count), count, selected);
    });
  }

 protected:
  std::string options_(const std::string &joined, int count) const {
    if (this->first_ == nullptr && this->last_ == nullptr)
      return joined;
    std::string options = this->first_ != nullptr ? this->first_() : "";
    if (count > 0) {
      if (this->first_ != nullptr)
        options += '\n';
      options += joined;
    }
    if (this->last_ != nullptr) {
      if (!options.empty())
        options += '\n';
      options += this->last_();
    }
    return options;
  }

  TextFn first_{nullptr};
  TextFn last_{nullptr};
  std::vector<Trigger<std::string> *> rows_;
  Trigger<std::string, int, int> list_trigger_;
  Trigger<std::string> error_trigger_;
};

template<typename... Ts> class ChoiceAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, count)
  TEMPLATABLE_VALUE(std::string, name)
  Trigger<> *get_none_trigger() { return &this->none_trigger_; }
  Trigger<std::string> *get_name_trigger() { return &this->name_trigger_; }
  Trigger<> *get_add_trigger() { return &this->add_trigger_; }
  void play(const Ts &...x) override {
    const int index = this->index_.value_or(x..., 0);
    const int count = std::max(0, this->count_.value_or(x..., 0));
    if (index <= 0)
      this->none_trigger_.trigger();
    else if (index > count)
      this->add_trigger_.trigger();
    else
      this->name_trigger_.trigger(this->name_.value_or(x..., std::string()));
  }

 protected:
  Trigger<> none_trigger_;
  Trigger<std::string> name_trigger_;
  Trigger<> add_trigger_;
};

template<typename... Ts> class ImportAction : public Action<Ts...>, public Parented<CertStore>, public CertPending {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(std::string, certificate)
  TEMPLATABLE_VALUE(std::string, key)
  Trigger<> *get_start_trigger() { return &this->start_trigger_; }
  Trigger<> *get_invalid_trigger() { return &this->invalid_trigger_; }
  Trigger<> *get_done_trigger() { return &this->done_trigger_; }
  Trigger<std::string> *get_error_trigger() { return &this->error_trigger_; }
  void play(const Ts &...x) override {
    const std::string name = this->name_.value(x...);
    const std::string cert = this->certificate_.value(x...);
    const std::string key = this->key_.value_or(x..., std::string());
    if (this->parent_ == nullptr) {
      this->error_trigger_.trigger(std::string(storage::error_to_string(storage::StorageError::STORAGE_ERROR_NOT_READY)));
      return;
    }
    if (!CertStore::valid_name(name.c_str()) || cert.empty()) {
      this->invalid_trigger_.trigger();
      return;
    }
    this->start_trigger_.trigger();
    this->pending_++;
    this->parent_->import_files(name.c_str(), cert.c_str(), key.empty() ? nullptr : key.c_str(),
                                [this](storage::StorageError err) {
                                  this->pending_--;
                                  if (err == storage::StorageError::STORAGE_ERROR_OK)
                                    this->done_trigger_.trigger();
                                  else
                                    this->error_trigger_.trigger(std::string(storage::error_to_string(err)));
                                });
  }

 protected:
  Trigger<> start_trigger_;
  Trigger<> invalid_trigger_;
  Trigger<> done_trigger_;
  Trigger<std::string> error_trigger_;
};

template<typename... Ts> class ValidNameCondition : public Condition<Ts...> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  bool check(const Ts &...x) override { return CertStore::valid_name(this->name_.value(x...).c_str()); }
};

}

#endif
