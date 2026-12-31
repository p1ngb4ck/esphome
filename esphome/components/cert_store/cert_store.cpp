#include "cert_store.h"

#ifdef USE_ESP_IDF

#include "esphome/core/log.h"
#include "esphome/core/commands.h"
#ifdef USE_JSON
#include "esphome/components/json/json_util.h"
#endif
#ifdef USE_ESP32_PREFERENCES_STORAGE
#include "esphome/components/preferences/preferences_store.h"
#endif

#if defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE)
#include "esp_crt_bundle.h"
#endif

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

namespace esphome::cert_store {

static const char *const TAG = "cert_store";
static const char *const NVS_NS = "cert_store";
static const char *const INDEX_COUNT_KEY = "idxn";
static constexpr uint8_t INDEX_CHUNKS = 10;

CertStore *global_cert_store = nullptr;

using storage::StorageError;

CertStore *CertStore::create() {
  void *mem = RAMAllocator<CertStore>(RAMAllocator<CertStore>::ALLOC_EXTERNAL).allocate(1);
  return mem != nullptr ? new (mem) CertStore() : new CertStore();
}

bool CertStore::valid_name(const char *name) {
  if (name == nullptr || name[0] == '\0')
    return false;
  size_t n = 0;
  for (const char *c = name; *c != '\0'; c++, n++) {
    const bool ok = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_' ||
                    *c == '-';
    if (!ok || n >= CERT_NAME_MAX)
      return false;
  }
  return true;
}

void CertStore::free_pem(char *pem) {
  if (pem != nullptr)
    RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(pem, 0);
}

#ifdef USE_JSON
struct CertCommand {
  const char *name;
  const char *args[3];
  uint8_t count;
};

static constexpr CertCommand CERT_COMMANDS[] = {
    {"cert_list", {}, 0},
    {"cert_add", {"name", "certificate", "key"}, 3},
    {"cert_remove", {"name"}, 1},
};
static constexpr uint16_t CERT_COMMAND_COUNT = sizeof(CERT_COMMANDS) / sizeof(CERT_COMMANDS[0]);

static size_t copy_command_text(const char *text, char *buffer, size_t size) {
  if (size == 0)
    return 0;
  const size_t length = std::min<size_t>(std::strlen(text), size - 1);
  std::memcpy(buffer, text, length);
  buffer[length] = '\0';
  return length;
}

static void answer_error(uint32_t call_id, StorageError err) {
  if (err == StorageError::STORAGE_ERROR_OK) {
    global_commands.finish(call_id);
  } else {
    global_commands.respond(call_id, false,
                            err == StorageError::STORAGE_ERROR_NOT_READY ? "the certificate store is busy"
                                                                        : storage::error_to_string(err));
  }
}

class CertCommands final : public CommandProvider {
 public:
  CertStore *store{nullptr};

  uint16_t command_count() const override { return CERT_COMMAND_COUNT; }
  size_t command_name(uint16_t index, char *buffer, size_t size) const override {
    return copy_command_text(index < CERT_COMMAND_COUNT ? CERT_COMMANDS[index].name : "", buffer, size);
  }
  uint8_t command_arg_count(uint16_t index) const override {
    return index < CERT_COMMAND_COUNT ? CERT_COMMANDS[index].count : 0;
  }
  size_t command_arg_name(uint16_t index, uint8_t arg, char *buffer, size_t size) const override {
    const bool known = index < CERT_COMMAND_COUNT && arg < CERT_COMMANDS[index].count;
    return copy_command_text(known ? CERT_COMMANDS[index].args[arg] : "", buffer, size);
  }

  bool run_command(const char *name, const char *args, size_t length, uint32_t call_id,
                   const char **problem) override {
    uint16_t index = 0;
    while (index < CERT_COMMAND_COUNT && std::strcmp(CERT_COMMANDS[index].name, name) != 0)
      index++;
    if (index >= CERT_COMMAND_COUNT)
      return false;
    if (this->store == nullptr) {
      *problem = "no certificate store";
      return false;
    }
    JsonDocument document;
    if (args != nullptr && length != 0)
      document = json::parse_json(reinterpret_cast<const uint8_t *>(args), length);
    const JsonObjectConst root = document.as<JsonObjectConst>();
    const auto text = [&root](const char *key) {
      const char *value = root[key].as<const char *>();
      return std::string(value != nullptr ? value : "");
    };
    if (index == 0) {
      this->store->list_names([call_id](StorageError err, const char *names) {
        if (err != StorageError::STORAGE_ERROR_OK) {
          answer_error(call_id, err);
          return;
        }
        json::JsonBuilder builder;
        JsonArray list = builder.root()["certificates"].to<JsonArray>();
        for (const char *at = names != nullptr ? names : ""; *at != '\0';) {
          const char *comma = std::strchr(at, ',');
          list.add(std::string(at, comma != nullptr ? static_cast<size_t>(comma - at) : std::strlen(at)));
          if (comma == nullptr)
            break;
          at = comma + 1;
        }
        auto out = builder.serialize();
        global_commands.respond(call_id, true, "", reinterpret_cast<const uint8_t *>(out.data()), out.size());
      });
    } else if (index == 1) {
      const std::string cert_name = text("name");
      const std::string cert = text("certificate");
      const std::string key = text("key");
      this->store->import_files(cert_name.c_str(), cert.c_str(), key.empty() ? nullptr : key.c_str(),
                                [call_id](StorageError err) { answer_error(call_id, err); });
    } else {
      const std::string cert_name = text("name");
      this->store->remove(cert_name.c_str(), [call_id](StorageError err) { answer_error(call_id, err); });
    }
    return true;
  }
};

static CertCommands cert_commands;
#endif

void CertStore::setup() {
  global_cert_store = this;
#ifdef USE_JSON
  cert_commands.store = this;
  global_commands.add_provider(&cert_commands);
#endif
}

bool CertStore::teardown() {
  if (package_stopping && this->op_ != OP_NONE)
    return false;
  decltype(this->idle_waiters_)(this->idle_waiters_.get_allocator()).swap(this->idle_waiters_);
  if (global_cert_store == this)
    global_cert_store = nullptr;
  return true;
}

void CertStore::dump_config() {
  ESP_LOGCONFIG(TAG, "Cert store:\n  Store: %s\n  Directory: %s", YESNO(this->nvs_ready_()),
                this->directory_ != nullptr ? this->directory_ : "none");
#ifdef USE_CERT_STORE_LINK
  ESP_LOGCONFIG(TAG, "  Relay: %s\n  HTTP sources: %u", YESNO(this->relay_source_), this->http_count_);
#endif
}

void CertStore::when_idle(const void *owner, std::function<void()> &&callback) {
  if (this->op_ == OP_NONE) {
    callback();
    return;
  }
  this->idle_waiters_.push_back(IdleWaiter{owner, std::move(callback)});
}

void CertStore::cancel_idle(const void *owner) {
  for (auto it = this->idle_waiters_.begin(); it != this->idle_waiters_.end();) {
    if (it->owner == owner) {
      it = this->idle_waiters_.erase(it);
    } else {
      ++it;
    }
  }
  if (this->idle_waiters_.empty())
    this->idle_waiters_.shrink_to_fit();
}

bool CertStore::begin_(Op op) {
  if (this->op_ != OP_NONE)
    return false;
  this->op_ = op;
  return true;
}

const CertRef &CertStore::ref_(uint8_t step) const {
  return step == STEP_CA ? this->refs_.ca : step == STEP_CERT ? this->refs_.cert : this->refs_.key;
}

void CertStore::apply_async(mbedtls_ssl_config *conf, TlsMaterial *out, const TlsRefs &refs, Rng rng, void *rng_ctx,
                            ApplyCallback &&done) {
  if (!this->begin_(OP_APPLY)) {
    done(StorageError::STORAGE_ERROR_NOT_READY);
    return;
  }
  this->conf_ = conf;
  this->out_ = out;
  this->refs_ = refs;
  this->rng_ = rng;
  this->rng_ctx_ = rng_ctx;
  this->done_ = std::move(done);
  this->step_ = STEP_CA;
  this->next_();
}

void CertStore::read_pem(const char *name, PemKind kind, PemCallback &&done) {
  if (!valid_name(name)) {
    done(StorageError::STORAGE_ERROR_INVALID_ARGS, nullptr, 0);
    return;
  }
  if (!this->nvs_ready_()) {
    done(StorageError::STORAGE_ERROR_NOT_SUPPORTED, nullptr, 0);
    return;
  }
  if (!this->begin_(OP_READ)) {
    done(StorageError::STORAGE_ERROR_NOT_READY, nullptr, 0);
    return;
  }
  this->pem_done_ = std::move(done);
  if (!this->job_alloc_(name, kind)) {
    this->finish_(StorageError::STORAGE_ERROR_NO_SPACE);
    return;
  }
  this->nvs_read_meta_();
}

void CertStore::import_files(const char *name, const char *cert_path, const char *key_path, ApplyCallback &&done) {
  if (!valid_name(name) || cert_path == nullptr || cert_path[0] == '\0' ||
      std::strlen(cert_path) >= sizeof(this->path_) || (key_path != nullptr && std::strlen(key_path) >= sizeof(this->path_))) {
    done(StorageError::STORAGE_ERROR_INVALID_ARGS);
    return;
  }
  if (!this->nvs_ready_()) {
    done(StorageError::STORAGE_ERROR_NOT_SUPPORTED);
    return;
  }
  if (!this->begin_(OP_IMPORT)) {
    done(StorageError::STORAGE_ERROR_NOT_READY);
    return;
  }
  this->done_ = std::move(done);
  if (!this->job_alloc_(name, PemKind::CERT)) {
    this->finish_(StorageError::STORAGE_ERROR_NO_SPACE);
    return;
  }
  if (key_path != nullptr)
    std::strcpy(this->job_->key_path, key_path);
  this->import_key_step_ = false;
  std::strcpy(this->path_, cert_path);
  if (!this->read_path_(this->path_))
    this->finish_(StorageError::STORAGE_ERROR_NOT_FOUND);
}

void CertStore::remove(const char *name, ApplyCallback &&done) {
  if (!valid_name(name)) {
    done(StorageError::STORAGE_ERROR_INVALID_ARGS);
    return;
  }
  if (!this->nvs_ready_()) {
    done(StorageError::STORAGE_ERROR_NOT_SUPPORTED);
    return;
  }
  if (!this->begin_(OP_REMOVE)) {
    done(StorageError::STORAGE_ERROR_NOT_READY);
    return;
  }
  this->done_ = std::move(done);
  if (!this->job_alloc_(name, PemKind::CERT)) {
    this->finish_(StorageError::STORAGE_ERROR_NO_SPACE);
    return;
  }
  this->nvs_read_meta_();
}

void CertStore::list_names(NamesCallback &&done) {
  if (!this->nvs_ready_()) {
    done(StorageError::STORAGE_ERROR_NOT_SUPPORTED, "");
    return;
  }
  if (!this->begin_(OP_LIST)) {
    done(StorageError::STORAGE_ERROR_NOT_READY, "");
    return;
  }
  this->names_done_ = std::move(done);
  if (!this->job_alloc_("", PemKind::CERT)) {
    this->finish_(StorageError::STORAGE_ERROR_NO_SPACE);
    return;
  }
  this->nvs_read_index_();
}

void CertStore::next_() {
  while (this->step_ != STEP_DONE) {
    const CertRef &ref = this->ref_(this->step_);
    if (ref.source != CertSource::NONE) {
      this->load_(ref, this->step_ == STEP_KEY ? PemKind::KEY : PemKind::CERT);
      return;
    }
    if (this->step_ == STEP_CA) {
#if defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE)
      if (esp_crt_bundle_attach(this->conf_) != 0) {
        ESP_LOGE(TAG, "Attaching the CA bundle failed");
        this->finish_(StorageError::STORAGE_ERROR_READ_ERROR);
        return;
      }
#else
      this->finish_(StorageError::STORAGE_ERROR_NOT_SUPPORTED);
      return;
#endif
    }
    this->step_++;
  }
  if (this->refs_.cert.source != CertSource::NONE &&
      mbedtls_ssl_conf_own_cert(this->conf_, &this->out_->cert, &this->out_->key) != 0) {
    ESP_LOGE(TAG, "Client certificate and key not taken");
    this->finish_(StorageError::STORAGE_ERROR_INVALID_ARGS);
    return;
  }
  this->finish_(StorageError::STORAGE_ERROR_OK);
}

void CertStore::load_(const CertRef &ref, PemKind kind) {
  this->from_directory_ = false;
  switch (ref.source) {
    case CertSource::EMBEDDED:
      this->loaded_(reinterpret_cast<const uint8_t *>(ref.data), ref.len);
      return;
    case CertSource::STORAGE:
      if (!this->read_path_(ref.data))
        this->finish_(StorageError::STORAGE_ERROR_READ_ERROR);
      return;
    default:
      break;
  }
  if (this->nvs_ready_() && valid_name(ref.data) && this->job_alloc_(ref.data, kind)) {
    this->nvs_read_meta_();
    return;
  }
  this->named_fallback_();
}

void CertStore::named_fallback_() {
  const CertRef &ref = this->ref_(this->step_);
  if (this->directory_ != nullptr &&
      snprintf(this->path_, sizeof(this->path_), "%s/%s", this->directory_, ref.data) < static_cast<int>(sizeof(this->path_))) {
    this->from_directory_ = true;
    if (this->read_path_(this->path_))
      return;
  }
#ifdef USE_CERT_STORE_LINK
  if (this->fetch_remote_(0))
    return;
#endif
  ESP_LOGW(TAG, "Certificate '%s' not found", ref.data);
  this->finish_(StorageError::STORAGE_ERROR_NOT_FOUND);
}

void CertStore::loaded_(const uint8_t *data, size_t len) {
  int ret;
  if (this->step_ == STEP_CA) {
    ret = mbedtls_x509_crt_parse(&this->out_->ca, data, len + 1);
    if (ret == 0)
      mbedtls_ssl_conf_ca_chain(this->conf_, &this->out_->ca, nullptr);
  } else if (this->step_ == STEP_CERT) {
    ret = mbedtls_x509_crt_parse(&this->out_->cert, data, len + 1);
  } else {
#if MBEDTLS_VERSION_MAJOR >= 4
    ret = mbedtls_pk_parse_key(&this->out_->key, data, len + 1, nullptr, 0);
#else
    ret = mbedtls_pk_parse_key(&this->out_->key, data, len + 1, nullptr, 0, this->rng_, this->rng_ctx_);
#endif
  }
  this->release_buffer_();
  if (ret != 0) {
    ESP_LOGE(TAG, "%s not parsed (-0x%04X)",
             this->step_ == STEP_CA ? "CA" : this->step_ == STEP_CERT ? "Client certificate" : "Client key",
             static_cast<unsigned>(-ret));
    this->finish_(StorageError::STORAGE_ERROR_READ_ERROR);
    return;
  }
  this->step_++;
  this->next_();
}

void CertStore::deliver_pem_() {
  size_t len = 0;
  char *pem = this->take_buffer_(&len);
  PemCallback done = std::move(this->pem_done_);
  this->pem_done_ = nullptr;
  this->finish_(StorageError::STORAGE_ERROR_OK);
  if (done)
    done(StorageError::STORAGE_ERROR_OK, pem, len);
  else
    free_pem(pem);
}

void CertStore::finish_(StorageError err) {
  if (this->stream_open_ && storage::global_storage_worker != nullptr) {
    storage::global_storage_worker->end_read(this->stream_, [](StorageError) {});
    this->stream_open_ = false;
  }
  this->release_buffer_();
  this->job_free_();
  ApplyCallback done = std::move(this->done_);
  PemCallback pem_done = std::move(this->pem_done_);
  NamesCallback names_done = std::move(this->names_done_);
  this->done_ = nullptr;
  this->pem_done_ = nullptr;
  this->names_done_ = nullptr;
  this->conf_ = nullptr;
  this->out_ = nullptr;
  this->step_ = STEP_DONE;
  this->import_key_step_ = false;
  this->op_ = OP_NONE;
  if (done)
    done(err);
  if (pem_done)
    pem_done(err, nullptr, 0);
  if (names_done)
    names_done(err, "");
  while (this->op_ == OP_NONE && !this->idle_waiters_.empty()) {
    std::function<void()> next = std::move(this->idle_waiters_.front().callback);
    this->idle_waiters_.erase(this->idle_waiters_.begin());
    next();
  }
  if (this->idle_waiters_.empty())
    this->idle_waiters_.shrink_to_fit();
}

bool CertStore::grow_(size_t need) {
  if (need <= this->buf_cap_)
    return true;
  this->release_buffer_();
  this->buf_ = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(need);
  if (this->buf_ == nullptr)
    return false;
  this->buf_cap_ = need;
  return true;
}

void CertStore::release_buffer_() {
  if (this->buf_ != nullptr)
    RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(this->buf_, this->buf_cap_);
  this->buf_ = nullptr;
  this->buf_cap_ = 0;
  this->buf_off_ = 0;
}

char *CertStore::take_buffer_(size_t *len) {
  char *out = reinterpret_cast<char *>(this->buf_);
  *len = this->buf_off_;
  this->buf_ = nullptr;
  this->buf_cap_ = 0;
  this->buf_off_ = 0;
  return out;
}

bool CertStore::read_path_(const char *path) {
  if (storage::global_storage_worker == nullptr || storage::global_storage_registry == nullptr)
    return false;
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(path, &rel);
  if (ps == nullptr)
    return false;
  this->buf_off_ = 0;
  this->last_read_ = 0;
  this->stream_open_ = false;
  this->stat_ = {};
  const std::string name = rel;
  return storage::global_storage_worker->async_stat(ps, name.c_str(), &this->stat_, [this, ps, name](StorageError e) {
           this->on_stat_(ps, name, e);
         }) == StorageError::STORAGE_ERROR_OK;
}

void CertStore::on_stat_(storage::PathStorage *ps, const std::string &name, StorageError err) {
  if (err != StorageError::STORAGE_ERROR_OK || this->stat_.is_dir) {
    this->read_failed_(err != StorageError::STORAGE_ERROR_OK ? err : StorageError::STORAGE_ERROR_NOT_FOUND);
    return;
  }
  if (this->stat_.size > MAX_BYTES)
    ESP_LOGE(TAG, "Certificate over %u bytes", static_cast<unsigned>(MAX_BYTES));
  if (this->stat_.size > MAX_BYTES || !this->grow_(static_cast<size_t>(this->stat_.size) + 1)) {
    this->finish_(StorageError::STORAGE_ERROR_NO_SPACE);
    return;
  }
  const StorageError e = storage::global_storage_worker->begin_read(
      ps, name.c_str(), &this->stream_, [this](StorageError oe) { this->on_open_(oe); });
  if (e != StorageError::STORAGE_ERROR_OK)
    this->read_failed_(e);
}

void CertStore::on_open_(StorageError err) {
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->read_failed_(err);
    return;
  }
  this->stream_open_ = true;
  this->issue_read_();
}

void CertStore::issue_read_() {
  this->last_read_ = 0;
  const StorageError e = storage::global_storage_worker->read_chunk(
      this->stream_, this->buf_ + this->buf_off_, static_cast<size_t>(this->stat_.size) - this->buf_off_,
      &this->last_read_, [this](StorageError re) { this->on_read_(re); });
  if (e != StorageError::STORAGE_ERROR_OK)
    this->finish_(e);
}

void CertStore::on_read_(StorageError err) {
  if (this->op_ == OP_NONE)
    return;
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->finish_(err);
    return;
  }
  this->buf_off_ += this->last_read_;
  // A network storage may give less than asked for
  if (this->last_read_ != 0 && this->buf_off_ < this->stat_.size) {
    this->issue_read_();
    return;
  }
  const StorageError e =
      storage::global_storage_worker->end_read(this->stream_, [this](StorageError ce) { this->on_closed_(ce); });
  if (e != StorageError::STORAGE_ERROR_OK)
    this->finish_(e);
}

void CertStore::on_closed_(StorageError err) {
  if (this->op_ == OP_NONE)
    return;
  this->stream_open_ = false;
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->finish_(err);
    return;
  }
  this->buf_[this->buf_off_] = 0;
  this->file_loaded_();
}

void CertStore::file_loaded_() {
  if (this->op_ != OP_IMPORT) {
    this->loaded_(this->buf_, this->buf_off_);
    return;
  }
  if (!this->import_key_step_) {
    this->job_->cert_pem = this->take_buffer_(&this->job_->cert_len);
    if (this->job_->key_path[0] != '\0') {
      this->import_key_step_ = true;
      std::strcpy(this->path_, this->job_->key_path);
      if (!this->read_path_(this->path_))
        this->finish_(StorageError::STORAGE_ERROR_NOT_FOUND);
      return;
    }
  } else {
    this->job_->key_pem = this->take_buffer_(&this->job_->key_len);
  }
  this->nvs_read_index_();
}

void CertStore::read_failed_(StorageError err) {
#ifdef USE_CERT_STORE_LINK
  if (this->op_ == OP_APPLY && this->from_directory_ && this->fetch_remote_(0))
    return;
#endif
  this->finish_(err);
}

bool CertStore::nvs_ready_() const {
#ifdef USE_ESP32_PREFERENCES_STORAGE
  return storage::global_storage_worker != nullptr && preferences::settings_store() != nullptr;
#else
  return false;
#endif
}

bool CertStore::job_alloc_(const char *name, PemKind kind) {
  this->job_free_();
  void *mem = RAMAllocator<NvsJob>(RAMAllocator<NvsJob>::ALLOC_EXTERNAL).allocate(1);
  if (mem == nullptr)
    return false;
  std::memset(mem, 0, sizeof(NvsJob));
  this->job_ = static_cast<NvsJob *>(mem);
  std::strncpy(this->job_->name, name, CERT_NAME_MAX);
  this->job_->kind = kind;
  this->key_for_(this->job_->meta_key, 'm', name, -1);
  std::strcpy(this->job_->count_key, INDEX_COUNT_KEY);
  return true;
}

void CertStore::job_free_() {
  NvsJob *job = this->job_;
  if (job == nullptr)
    return;
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  if (job->index != nullptr)
    chars.deallocate(job->index, 0);
  if (job->index_keys != nullptr)
    chars.deallocate(job->index_keys, 0);
  if (job->index_reads != nullptr)
    RAMAllocator<storage::KvRead>(RAMAllocator<storage::KvRead>::ALLOC_EXTERNAL).deallocate(job->index_reads, 0);
  free_pem(job->cert_pem);
  free_pem(job->key_pem);
  if (job->items != nullptr)
    RAMAllocator<storage::KvItem>(RAMAllocator<storage::KvItem>::ALLOC_EXTERNAL).deallocate(job->items, 0);
  if (job->item_keys != nullptr)
    chars.deallocate(job->item_keys, 0);
  if (job->chunk_text != nullptr)
    chars.deallocate(job->chunk_text, 0);
  RAMAllocator<NvsJob>(RAMAllocator<NvsJob>::ALLOC_EXTERNAL).deallocate(job, 1);
  this->job_ = nullptr;
}

void CertStore::key_for_(char *out, char prefix, const char *name, int chunk) const {
  const uint32_t hash = fnv1_hash(name);
  if (chunk < 0) {
    snprintf(out, KEY_SIZE, "%c%08" PRIx32, prefix, hash);
  } else {
    snprintf(out, KEY_SIZE, "%c%08" PRIx32 "%d", prefix, hash, chunk);
  }
}

void CertStore::nvs_read_meta_() {
#ifdef USE_ESP32_PREFERENCES_STORAGE
  storage::KvRead &r = this->job_->pem_reads[0];
  r = storage::KvRead{this->job_->meta_key, this->job_->meta, sizeof(this->job_->meta), 0, 's'};
  if (storage::global_storage_worker->async_kv_read(preferences::settings_store(), NVS_NS, &r, 1, [this](StorageError e) {
        this->nvs_meta_read_(e);
      }) != StorageError::STORAGE_ERROR_OK)
    this->finish_(StorageError::STORAGE_ERROR_READ_ERROR);
#else
  this->finish_(StorageError::STORAGE_ERROR_NOT_SUPPORTED);
#endif
}

uint8_t CertStore::meta_chunks_(PemKind kind) const {
  const char *at = std::strchr(this->job_->meta, static_cast<char>(kind));
  if (at == nullptr || at[1] < '0' || at[1] > '9')
    return 0;
  return static_cast<uint8_t>(at[1] - '0');
}

void CertStore::nvs_meta_read_(StorageError err) {
  if (this->job_ == nullptr)
    return;
  const bool found = err == StorageError::STORAGE_ERROR_OK && this->job_->pem_reads[0].len != 0;
  if (this->op_ == OP_REMOVE) {
    this->nvs_read_index_();
    return;
  }
  const uint8_t chunks = found ? this->meta_chunks_(this->job_->kind) : 0;
  if (chunks == 0 || chunks > PEM_CHUNKS) {
    this->nvs_not_found_();
    return;
  }
  this->nvs_read_pem_(chunks);
}

void CertStore::nvs_read_pem_(uint8_t chunks) {
#ifdef USE_ESP32_PREFERENCES_STORAGE
  this->release_buffer_();
  const size_t cap = static_cast<size_t>(chunks) * (NVS_CHUNK + 1);
  this->buf_ = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(cap);
  if (this->buf_ == nullptr) {
    this->finish_(StorageError::STORAGE_ERROR_NO_SPACE);
    return;
  }
  this->buf_cap_ = cap;
  for (uint8_t i = 0; i < chunks; i++) {
    this->key_for_(this->job_->pem_keys[i], static_cast<char>(this->job_->kind), this->job_->name, i);
    this->job_->pem_reads[i] = storage::KvRead{this->job_->pem_keys[i],
                                               reinterpret_cast<char *>(this->buf_) + i * (NVS_CHUNK + 1),
                                               NVS_CHUNK + 1, 0, 's'};
  }
  if (storage::global_storage_worker->async_kv_read(preferences::settings_store(), NVS_NS, this->job_->pem_reads, chunks,
                                                    [this, chunks](StorageError e) { this->nvs_pem_read_(e, chunks); }) !=
      StorageError::STORAGE_ERROR_OK)
    this->finish_(StorageError::STORAGE_ERROR_READ_ERROR);
#endif
}

void CertStore::nvs_pem_read_(StorageError err, uint8_t chunks) {
  if (this->job_ == nullptr)
    return;
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->finish_(err);
    return;
  }
  char *base = reinterpret_cast<char *>(this->buf_);
  size_t off = 0;
  for (uint8_t i = 0; i < chunks; i++) {
    const size_t len = this->job_->pem_reads[i].len;
    if (len == 0) {
      ESP_LOGE(TAG, "Certificate '%s' is damaged in the store", this->job_->name);
      this->finish_(StorageError::STORAGE_ERROR_READ_ERROR);
      return;
    }
    std::memmove(base + off, base + i * (NVS_CHUNK + 1), len);
    off += len;
  }
  base[off] = 0;
  this->buf_off_ = off;
  this->job_free_();
  if (this->op_ == OP_READ) {
    this->deliver_pem_();
    return;
  }
  this->loaded_(this->buf_, this->buf_off_);
}

void CertStore::nvs_not_found_() {
  this->job_free_();
  if (this->op_ == OP_APPLY) {
    this->named_fallback_();
    return;
  }
  this->finish_(StorageError::STORAGE_ERROR_NOT_FOUND);
}

void CertStore::nvs_read_index_() {
#ifdef USE_ESP32_PREFERENCES_STORAGE
  storage::KvRead &r = this->job_->pem_reads[0];
  r = storage::KvRead{this->job_->count_key, this->job_->count, sizeof(this->job_->count), 0, 'u'};
  if (storage::global_storage_worker->async_kv_read(preferences::settings_store(), NVS_NS, &r, 1, [this](StorageError e) {
        this->nvs_index_count_read_(e);
      }) != StorageError::STORAGE_ERROR_OK)
    this->finish_(StorageError::STORAGE_ERROR_READ_ERROR);
#else
  this->finish_(StorageError::STORAGE_ERROR_NOT_SUPPORTED);
#endif
}

void CertStore::nvs_index_count_read_(StorageError err) {
#ifdef USE_ESP32_PREFERENCES_STORAGE
  if (this->job_ == nullptr)
    return;
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->finish_(err);
    return;
  }
  const unsigned long n = this->job_->pem_reads[0].len != 0 ? std::strtoul(this->job_->count, nullptr, 10) : 0;
  const uint8_t chunks = n > INDEX_CHUNKS ? INDEX_CHUNKS : static_cast<uint8_t>(n);
  this->job_->index_chunks = chunks;
  this->job_->old_index_chunks = chunks;
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  const size_t cap = (static_cast<size_t>(chunks) + 1) * (NVS_CHUNK + 1) + CERT_NAME_MAX + 2;
  this->job_->index = chars.allocate(cap);
  if (this->job_->index == nullptr) {
    this->finish_(StorageError::STORAGE_ERROR_NO_SPACE);
    return;
  }
  this->job_->index[0] = '\0';
  if (chunks == 0) {
    this->index_done_();
    return;
  }
  this->job_->index_keys = chars.allocate(static_cast<size_t>(chunks) * KEY_SIZE);
  this->job_->index_reads = RAMAllocator<storage::KvRead>(RAMAllocator<storage::KvRead>::ALLOC_EXTERNAL).allocate(chunks);
  if (this->job_->index_keys == nullptr || this->job_->index_reads == nullptr) {
    this->finish_(StorageError::STORAGE_ERROR_NO_SPACE);
    return;
  }
  for (uint8_t i = 0; i < chunks; i++) {
    char *key = this->job_->index_keys + i * KEY_SIZE;
    snprintf(key, KEY_SIZE, "idx%u", i);
    this->job_->index_reads[i] =
        storage::KvRead{key, this->job_->index + i * (NVS_CHUNK + 1), NVS_CHUNK + 1, 0, 's'};
  }
  if (storage::global_storage_worker->async_kv_read(preferences::settings_store(), NVS_NS, this->job_->index_reads,
                                                    chunks, [this](StorageError e) { this->nvs_index_read_(e); }) !=
      StorageError::STORAGE_ERROR_OK)
    this->finish_(StorageError::STORAGE_ERROR_READ_ERROR);
#endif
}

void CertStore::nvs_index_read_(StorageError err) {
  if (this->job_ == nullptr)
    return;
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->finish_(err);
    return;
  }
  char *base = this->job_->index;
  size_t off = 0;
  for (uint8_t i = 0; i < this->job_->index_chunks; i++) {
    const size_t len = this->job_->index_reads[i].len;
    std::memmove(base + off, base + i * (NVS_CHUNK + 1), len);
    off += len;
  }
  base[off] = '\0';
  this->index_done_();
}

bool CertStore::index_has_(const char *name) const {
  const size_t n = std::strlen(name);
  const char *p = this->job_->index;
  while (*p != '\0') {
    const char *end = std::strchr(p, ',');
    const size_t len = end != nullptr ? static_cast<size_t>(end - p) : std::strlen(p);
    if (len == n && std::strncmp(p, name, n) == 0)
      return true;
    if (end == nullptr)
      break;
    p = end + 1;
  }
  return false;
}

void CertStore::index_put_(const char *name, bool add) {
  char *index = this->job_->index;
  const size_t n = std::strlen(name);
  char *p = index;
  while (*p != '\0') {
    char *end = std::strchr(p, ',');
    const size_t len = end != nullptr ? static_cast<size_t>(end - p) : std::strlen(p);
    if (len == n && std::strncmp(p, name, n) == 0) {
      if (add)
        return;
      if (end != nullptr) {
        std::memmove(p, end + 1, std::strlen(end + 1) + 1);
      } else if (p != index) {
        p[-1] = '\0';
      } else {
        p[0] = '\0';
      }
      return;
    }
    if (end == nullptr)
      break;
    p = end + 1;
  }
  if (!add)
    return;
  if (index[0] != '\0')
    std::strcat(index, ",");
  std::strcat(index, name);
}

void CertStore::index_done_() {
  switch (this->op_) {
    case OP_LIST: {
      NamesCallback done = std::move(this->names_done_);
      this->names_done_ = nullptr;
      if (done)
        done(StorageError::STORAGE_ERROR_OK, this->job_->index);
      this->finish_(StorageError::STORAGE_ERROR_OK);
      return;
    }
    case OP_IMPORT:
      this->import_write_();
      return;
    case OP_REMOVE:
      this->remove_write_();
      return;
    default:
      this->finish_(StorageError::STORAGE_ERROR_INVALID_ARGS);
      return;
  }
}

bool CertStore::prepare_items_(size_t items, size_t text) {
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  this->job_->items = RAMAllocator<storage::KvItem>(RAMAllocator<storage::KvItem>::ALLOC_EXTERNAL).allocate(items);
  this->job_->item_keys = chars.allocate(items * KEY_SIZE);
  this->job_->chunk_text = chars.allocate(text);
  if (this->job_->items == nullptr || this->job_->item_keys == nullptr || this->job_->chunk_text == nullptr)
    return false;
  this->job_->item_cap = items;
  this->job_->item_count = 0;
  this->job_->text_cap = text;
  this->job_->text_off = 0;
  return true;
}

bool CertStore::add_item_(const char *key, const char *value, size_t len, char type) {
  NvsJob *job = this->job_;
  if (job->item_count >= job->item_cap)
    return false;
  char *slot = job->item_keys + job->item_count * KEY_SIZE;
  std::strncpy(slot, key, KEY_SIZE - 1);
  slot[KEY_SIZE - 1] = '\0';
  const char *text = nullptr;
  if (value != nullptr) {
    if (job->text_off + len + 1 > job->text_cap)
      return false;
    char *copy = job->chunk_text + job->text_off;
    std::memcpy(copy, value, len);
    copy[len] = '\0';
    job->text_off += len + 1;
    text = copy;
  }
  job->items[job->item_count++] = storage::KvItem{slot, text, type};
  return true;
}

bool CertStore::add_pem_items_(char prefix, const char *pem, size_t len, uint8_t *chunks) {
  char key[KEY_SIZE];
  uint8_t n = 0;
  for (size_t off = 0; pem != nullptr && off < len; off += NVS_CHUNK, n++) {
    if (n >= PEM_CHUNKS)
      return false;
    this->key_for_(key, prefix, this->job_->name, n);
    const size_t part = len - off < NVS_CHUNK ? len - off : NVS_CHUNK;
    if (!this->add_item_(key, pem + off, part, 's'))
      return false;
  }
  for (uint8_t i = n; i < PEM_CHUNKS; i++) {
    this->key_for_(key, prefix, this->job_->name, i);
    if (!this->add_item_(key, nullptr, 0, 's'))
      return false;
  }
  *chunks = n;
  return true;
}

bool CertStore::add_index_items_() {
  const char *index = this->job_->index;
  const size_t len = std::strlen(index);
  char key[KEY_SIZE];
  uint8_t n = 0;
  for (size_t off = 0; off < len; off += NVS_CHUNK, n++) {
    if (n >= INDEX_CHUNKS)
      return false;
    snprintf(key, KEY_SIZE, "idx%u", n);
    const size_t part = len - off < NVS_CHUNK ? len - off : NVS_CHUNK;
    if (!this->add_item_(key, index + off, part, 's'))
      return false;
  }
  for (uint8_t i = n; i < this->job_->old_index_chunks; i++) {
    snprintf(key, KEY_SIZE, "idx%u", i);
    if (!this->add_item_(key, nullptr, 0, 's'))
      return false;
  }
  char count[4];
  snprintf(count, sizeof(count), "%u", n);
  return this->add_item_(INDEX_COUNT_KEY, count, std::strlen(count), 'u');
}

void CertStore::import_write_() {
  NvsJob *job = this->job_;
  if (job->cert_len == 0 || job->cert_len > MAX_BYTES || job->key_len > MAX_BYTES) {
    this->finish_(StorageError::STORAGE_ERROR_INVALID_ARGS);
    return;
  }
  this->index_put_(job->name, true);
  const size_t index_len = std::strlen(job->index);
  const size_t items = 2 * PEM_CHUNKS + 1 + (index_len / NVS_CHUNK + 1) + job->old_index_chunks + 1;
  const size_t text = job->cert_len + job->key_len + index_len + 2 * PEM_CHUNKS + 32;
  if (!this->prepare_items_(items, text)) {
    this->finish_(StorageError::STORAGE_ERROR_NO_SPACE);
    return;
  }
  uint8_t cert_chunks = 0;
  uint8_t key_chunks = 0;
  char meta[16];
  bool ok = this->add_pem_items_('c', job->cert_pem, job->cert_len, &cert_chunks) &&
            this->add_pem_items_('k', job->key_pem, job->key_len, &key_chunks);
  if (ok) {
    snprintf(meta, sizeof(meta), "c%uk%u", cert_chunks, key_chunks);
    ok = this->add_item_(job->meta_key, meta, std::strlen(meta), 's') && this->add_index_items_();
  }
  if (!ok) {
    this->finish_(StorageError::STORAGE_ERROR_NO_SPACE);
    return;
  }
  this->write_items_();
}

void CertStore::remove_write_() {
  NvsJob *job = this->job_;
  this->index_put_(job->name, false);
  const size_t index_len = std::strlen(job->index);
  const size_t items = 2 * PEM_CHUNKS + 1 + (index_len / NVS_CHUNK + 1) + job->old_index_chunks + 1;
  if (!this->prepare_items_(items, index_len + 32)) {
    this->finish_(StorageError::STORAGE_ERROR_NO_SPACE);
    return;
  }
  uint8_t unused = 0;
  const bool ok = this->add_pem_items_('c', nullptr, 0, &unused) && this->add_pem_items_('k', nullptr, 0, &unused) &&
                  this->add_item_(job->meta_key, nullptr, 0, 's') && this->add_index_items_();
  if (!ok) {
    this->finish_(StorageError::STORAGE_ERROR_NO_SPACE);
    return;
  }
  this->write_items_();
}

void CertStore::write_items_() {
#ifdef USE_ESP32_PREFERENCES_STORAGE
  if (storage::global_storage_worker->async_kv_batch(preferences::settings_store(), NVS_NS, this->job_->items,
                                                     this->job_->item_count, [this](StorageError e) {
                                                       this->nvs_written_(e);
                                                     }) != StorageError::STORAGE_ERROR_OK)
    this->finish_(StorageError::STORAGE_ERROR_WRITE_ERROR);
#else
  this->finish_(StorageError::STORAGE_ERROR_NOT_SUPPORTED);
#endif
}

void CertStore::nvs_written_(StorageError err) {
  if (this->job_ == nullptr)
    return;
  if (err == StorageError::STORAGE_ERROR_OK)
    ESP_LOGI(TAG, "Certificate '%s' %s", this->job_->name, this->op_ == OP_REMOVE ? "removed" : "stored");
  this->finish_(err);
}

#ifdef USE_CERT_STORE_LINK
uint8_t CertStore::next_source_(uint8_t from) const {
  if (this->link_ == nullptr)
    return NO_SOURCE;
  for (uint8_t s = from; s <= this->http_count_; s++) {
    if (s != 0 || (this->relay_source_ && this->link_->has_url()))
      return s;
  }
  return NO_SOURCE;
}

bool CertStore::fetch_remote_(uint8_t from) {
  const uint8_t source = this->next_source_(from);
  if (source == NO_SOURCE || !this->grow_(MAX_BYTES + 1))
    return false;
  return this->link_->submit(&CertStore::fetch_job_, this, source);
}

void CertStore::fetch_job_(void *ctx, uint16_t source) {
  auto *self = static_cast<CertStore *>(ctx);
  const std::string path = "/cert?name=" + relay_link::RelayLink::url_encoded(self->ref_(self->step_).data);
  size_t len = 0;
  const bool ok = source == 0 ? self->link_->http(path.c_str(), nullptr, nullptr, &len, self->buf_, MAX_BYTES)
                              : self->link_->http_at(self->http_sources_[source - 1], nullptr, path.c_str(), nullptr,
                                                     nullptr, &len, self->buf_, MAX_BYTES);
  if (ok && len != 0 && len <= MAX_BYTES) {
    self->buf_[len] = 0;
    self->loaded_(self->buf_, len);
    return;
  }
  if (!self->fetch_remote_(static_cast<uint8_t>(source + 1))) {
    ESP_LOGW(TAG, "Certificate '%s' not found", self->ref_(self->step_).data);
    self->finish_(StorageError::STORAGE_ERROR_NOT_FOUND);
  }
}
#endif

}

#endif
