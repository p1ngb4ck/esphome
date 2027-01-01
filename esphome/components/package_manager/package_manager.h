#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)

#include "ids.h"
#include "module_abi.h"
#include "package_loader.h"
#include "package_store.h"
#include "package_store_file.h"
#include "esphome/components/storage/storage.h"
#include "esphome/components/storage/storage_worker.h"
#include "esphome/components/sha256/sha256.h"
#include "update_chain.h"
#include "ipk_reader.h"
#ifdef USE_PACKAGE_MANAGER_HTTP
#include "esphome/components/http_request/http_request.h"
#endif
#ifdef USE_PACKAGE_MANAGER_NETWORK_RESTORE
#include "esphome/components/network/network_component.h"
#endif
#ifdef USE_JSON
#include "esphome/components/json/json_util.h"
#endif
#include "esphome/core/automation.h"
#include "esphome/core/commands.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include "esphome/core/static_task.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#ifdef USE_BINARY_STORAGE_PSRAM
namespace esphome::binary_storage {
class PsramDisk;
class LittleFSMount;
}
#endif

namespace esphome::package_manager {

class PackageManager;

bool coreinstall_pending();
void coreinstall_resume();
void coreinstall_start();

static constexpr size_t SELECTION_MAX = 255;

struct PackageFeature {
  const char *id;
  size_t id_len;
  bool on;
  const char *title;
  size_t title_len;
  const char *depends;
  size_t depends_len;
  const char *needs;
  size_t needs_len;
};

template<typename F> void each_feature(const char *text, F &&fn) {
  for (const char *p = text; p != nullptr && *p != '\0';) {
    const char *end = std::strchr(p, ';');
    if (end == nullptr)
      end = p + std::strlen(p);
    const char *on = static_cast<const char *>(std::memchr(p, '=', end - p));
    const char *title = on != nullptr ? static_cast<const char *>(std::memchr(on + 1, '=', end - on - 1)) : nullptr;
    const char *depends = title != nullptr ? static_cast<const char *>(std::memchr(title + 1, '=', end - title - 1)) : nullptr;
    if (depends != nullptr) {
      const char *needs = static_cast<const char *>(std::memchr(depends + 1, '=', end - depends - 1));
      const char *depends_end = needs != nullptr ? needs : end;
      const PackageFeature feature{p,
                                   static_cast<size_t>(on - p),
                                   on[1] == '1',
                                   title + 1,
                                   static_cast<size_t>(depends - title - 1),
                                   depends + 1,
                                   static_cast<size_t>(depends_end - depends - 1),
                                   needs != nullptr ? needs + 1 : end,
                                   needs != nullptr ? static_cast<size_t>(end - needs - 1) : 0};
      if (!fn(feature))
        return;
    }
    p = *end == ';' ? end + 1 : end;
  }
}

template<typename F> bool each_group(const char *list, size_t list_len, F &&fn) {
  bool soft = false;
  size_t start = 0;
  for (size_t i = 0; i <= list_len; i++) {
    if (i < list_len && list[i] != ',' && list[i] != ';')
      continue;
    if (i > start && !fn(list + start, i - start, soft))
      return false;
    soft = soft || (i < list_len && list[i] == ';');
    start = i + 1;
  }
  return true;
}

template<typename F> bool each_alternative(const char *group, size_t len, F &&fn) {
  char name[sizeof(StoreEntry::name)];
  size_t n = 0;
  for (size_t i = 0; i <= len; i++) {
    if (i == len || group[i] == '|') {
      name[n] = '\0';
      if (n > 0 && !fn(static_cast<const char *>(name)))
        return false;
      n = 0;
    } else if (n + 1 < sizeof(name)) {
      name[n++] = group[i];
    }
  }
  return true;
}

inline bool name_listed(const char *list, size_t list_len, const char *name, size_t name_len) {
  size_t start = 0;
  for (size_t i = 0; i <= list_len; i++) {
    if (i < list_len && list[i] != ',')
      continue;
    if (i - start == name_len && std::memcmp(list + start, name, name_len) == 0)
      return true;
    start = i + 1;
  }
  return false;
}

inline bool feature_selected(const PackageFeature &feature, const char *selection) {
  if (selection == nullptr)
    return feature.on;
  const char *end = std::strchr(selection, ';');
  return name_listed(selection, end != nullptr ? static_cast<size_t>(end - selection) : std::strlen(selection), feature.id,
                     feature.id_len);
}

inline bool feature_active(const char *definition, const PackageFeature &feature, const char *selection,
                           uint8_t depth = 0) {
  if (!feature_selected(feature, selection))
    return false;
  if (feature.needs_len == 0 || depth >= 12)
    return true;
  bool met = true;
  each_feature(definition, [&](const PackageFeature &other) {
    if (name_listed(feature.needs, feature.needs_len, other.id, other.id_len))
      met = feature_active(definition, other, selection, depth + 1);
    return met;
  });
  return met;
}

inline uint32_t features_allowed(const char *definition, uint32_t mask) {
  for (uint8_t pass = 0; pass < 12; pass++) {
    const uint32_t before = mask;
    uint8_t bit = 0;
    each_feature(definition, [&](const PackageFeature &feature) {
      uint8_t other_bit = 0;
      each_feature(definition, [&](const PackageFeature &other) {
        if (name_listed(feature.needs, feature.needs_len, other.id, other.id_len) && ((before >> other_bit) & 1) == 0)
          mask &= ~(static_cast<uint32_t>(1) << bit);
        other_bit++;
        return true;
      });
      bit++;
      return true;
    });
    if (mask == before)
      break;
  }
  return mask;
}

inline std::string feature_needs_missing(const char *definition, const PackageFeature &feature, uint32_t mask) {
  std::string titles;
  uint8_t bit = 0;
  each_feature(definition, [&](const PackageFeature &other) {
    if (name_listed(feature.needs, feature.needs_len, other.id, other.id_len) && ((mask >> bit) & 1) == 0) {
      if (!titles.empty())
        titles += ", ";
      titles.append(other.title, other.title_len);
    }
    bit++;
    return true;
  });
  return titles;
}

inline const char *selection_prefer(const char *selection) {
  const char *end = selection != nullptr ? std::strchr(selection, ';') : nullptr;
  return end != nullptr ? end + 1 : "";
}

enum class AfterStop : uint8_t { NONE, DISABLE, REMOVE, REPLACE, RESTART };

static const uint8_t RECOVERY_BIT = 0x01;
static const uint8_t HOLD_BIT = 0x02;
static const uint8_t FILE_BIT = 0x04;
static const uint8_t DEMAND_BIT = 0x08;
static const uint8_t SAFE_BIT = 0x40;
static const uint8_t CHOSEN_BIT = 0x80;
static const uint8_t DISK_RECORD_MASK = 0x30;
static const uint8_t DISK_RECORD_SHIFT = 4;
static constexpr uint32_t SLOT_UNPLACED = 0xFFFFFF;
static constexpr uint32_t DEFAULT_STORE_WAIT_MS = 30000;
static constexpr uint32_t DEFAULT_STORE_WAIT_ID = 0x50444653;
static constexpr uint32_t RESTORE_DISK_WAIT_ID = 0x50524457;
static constexpr uint8_t AFTER_STARTS = 1 << 0;
static constexpr uint8_t AFTER_RESTORE = 1 << 1;
static constexpr uint8_t AFTER_CORE = 1 << 2;
static constexpr uint8_t AFTER_ROOM = 1 << 3;

struct PackageRegistration {
  RegistrationUndo undo;
  void *target;
  void *first;
  void *second;
  void *scope;
};

struct PackageMetaRead;

struct Package : StoreEntry {
  LoadedPackage module;
  module_loop_fn loop;
  module_stop_fn stop;
  module_deinit_fn deinit;
  module_ready_fn ready;
  PackageRegistration *registrations;
  uint16_t registration_count;
  uint16_t registration_capacity;
  module_host_api_t api;
  PackageManager *manager;
  AfterStop after;
  bool stopping;
  bool stop_done;
  bool safe_kept;
  Package **bound;
  uint16_t bound_count;
  uint16_t bound_capacity;
  uint8_t store;
  uint32_t slot;
  uint8_t *code;
  bool code_loading;
  bool start_failed;
  bool code_failed;
  bool prepared;
  bool demanded;
  bool start_queued;
  char title_cache[64];
  char section_cache[16];
  char icon_cache[8];
  char tile_cache[24];
  char settings_cache[56];
  char *credits_cache;
  char *meta_text;
  uint32_t meta_len;
  uint8_t meta_known;
  uint32_t start_rank;
  uint16_t tree_node;
  bool core_dep;
  uint64_t pins;
  uint64_t claimed;
};

struct DepRef {
  Package *pkg;
  const char *name;
  size_t name_len;
  bool soft;
  bool first;
  bool last;
  bool after{false};
};

struct TreeNode {
  Package *pkg;
  uint32_t name;
  uint8_t name_len;
  uint16_t first;
  uint16_t soft;
  uint16_t after;
  uint16_t end;
};

static constexpr size_t DISK_MAX = 3;

struct PackageUnpack {
  IpkReader ipk;
  sha256::SHA256 sha;
  storage::StreamHandle in_stream{};
  StoreEntry entry{};
  char why[160]{};
  bool deps_unloaded{false};
  size_t read_len{0};
  size_t control_len{0};
  size_t sums_len{0};
  size_t options_len{0};
  bool read_end{false};
  bool data_done{false};
  bool file_kind{false};
  bool board{false};
  bool out_open{false};
  storage::StreamHandle out_stream{};
  char section[16]{};
  char icon[8]{};
  char tile[24]{};
  char settings[56]{};
  char *picture{nullptr};
  size_t picture_len{0};
  size_t picture_cap{0};
  char out_path[storage::STORAGE_VFS_PATH_MAX]{};
  uint8_t line_kind{0};
  size_t line_len{0};
  uint32_t missing{0};
  uint32_t written{0};
  uint32_t flash{0};
  const uint8_t *chunk{nullptr};
  size_t chunk_left{0};
  uint8_t *block{nullptr};
  size_t block_size{0};
  bool chunk_waits{false};
  bool room_tried{false};
  const char *fail{nullptr};
  storage::StorageError fail_err{storage::StorageError::STORAGE_ERROR_OK};
  const char *features{nullptr};
  char line[512];
  char control[4096];
  char sums[4096];
  char *options{nullptr};
  size_t options_cap{0};
  uint8_t read_buf[32 * 1024];
  void free_block() {
    if (this->block != nullptr)
      RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(this->block, this->block_size);
    this->block = nullptr;
  }
  ~PackageUnpack() {
    this->free_block();
    if (this->options != nullptr)
      RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(this->options, this->options_cap);
    if (this->picture != nullptr)
      RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(this->picture, this->picture_cap);
  }
};

struct ParkedOption;

struct InstallTail {
  Package *pkg{nullptr};
  char *files{nullptr};
  char *options{nullptr};
  size_t options_len{0};
  ParkedOption *parked{nullptr};
  storage::KvRead *parked_reads{nullptr};
  storage::KvRead *stored_reads{nullptr};
  storage::KvItem *parked_items{nullptr};
  size_t parked_count{0};
  size_t parked_write{0};
  bool parked_checked{false};
  bool meta_checked{false};
  char *features{nullptr};
  size_t features_size{0};
  const char *selection{nullptr};
  char *credits{nullptr};
  char title[64]{};
  char section[16]{};
  char icon[8]{};
  char tile[24]{};
  char settings[56]{};
  char dir[storage::STORAGE_VFS_PATH_MAX]{};
  bool held{false};
  bool file_kind{false};
  uint64_t pins{0};
  char pin_mask[20]{};
  uint8_t store{0};
  uint8_t count{0};
  storage::KvItem items[12]{};
  uint32_t offset{0};
  uint32_t size{0};
  char *picture{nullptr};
  uint32_t picture_len{0};
  size_t picture_cap{0};
};

struct InstallChoice {
  char name[sizeof(StoreEntry::name)];
  char text[SELECTION_MAX + 1];
  bool apply;
};

#ifdef USE_PACKAGE_MANAGER_HTTP
static const size_t REPO_MAX = 8;
static const size_t AVAILABLE_STEP = 16;
static const size_t INDEX_IN_SIZE = 1536;
static const size_t INDEX_LINE_SIZE = 1024;

enum class RepoState : uint8_t { NONE, OK, FAILED };

struct Repository {
  char name[24];
  char url[128];
  uint8_t key[40];
  uint8_t has_key;
  uint8_t signed_ok;
  uint8_t used;
  uint8_t enabled;
  uint8_t builtin;
  RepoState state;
  uint16_t count;
};

struct IndexInflate;
struct IndexSignature;

struct IndexReader {
  uint8_t in[INDEX_IN_SIZE];
  char line[INDEX_LINE_SIZE];
  size_t in_len;
  size_t line_len;
  IndexInflate *inflate;
  IndexSignature *signature;
  uint8_t gz_state;
  bool arch_ok;
  bool reading_signature;
  bool checking;
  uint8_t fetching;
};

struct AvailablePackage {
  char name[sizeof(StoreEntry::name)];
  char version[sizeof(StoreEntry::version)];
  StoreText depends;
  char filename[64];
  char description[64];
  char section[16];
  char *features;
  uint8_t file;
  uint8_t sha256[32];
  uint32_t size;
  uint32_t flash;
  uint32_t psram;
  uint32_t abi;
  uint8_t repo;
  uint8_t has_sha256;
  uint8_t blob[20];
  uint8_t has_blob;
  uint8_t core;
  uint8_t board;
};

struct PlanList;

struct PackageDownload {
  sha256::SHA256 sha;
  uint8_t expected[32]{};
  bool check{false};
  storage::PathStorage *dst{nullptr};
  char rel[160]{};
  uint8_t chunk[32 * 1024];
};

enum class PackStep : uint8_t { MORE, PACKAGE, FAILED };
struct GitPack;
#endif

// NVS blob, followed by the corepackage names
struct FirstStartNote {
  uint32_t magic;
  uint32_t abi;
  uint32_t tree;
  uint32_t bundle;
  uint32_t files;
  uint8_t sha256[32];
};

static constexpr uint32_t FIRST_START_MAGIC = 0x31535450;
static constexpr size_t CORE_NAMES_MAX = 3072;

enum class FirstStartStep : uint8_t { NONE, TREE, SETUP, BUNDLE, INSTALL };

class PackageManager : public Component,
                       public CommandProvider
#ifdef USE_PACKAGE_MANAGER_NETWORK_RESTORE
    ,
                       public network::ActiveInterfaceListener
#endif
{
 public:
  PackageManager();
#ifdef USE_PACKAGE_MANAGER_NETWORK_RESTORE
  void on_active_interface(network::NetworkInterface interface) override;
#endif
  bool set_defaults(const std::string &names, bool override);
  bool core_select(const std::string &names, uint32_t files);
  bool core_install(uint32_t call_id);
  bool core_booting() const { return this->core_waiting_; }
  bool core_pending();
  void core_resume();
  void core_start();
  bool put_chunk(const std::string &name, uint32_t size, uint32_t offset, const std::string &data, uint32_t call_id);
  bool core_bundle(uint32_t size, uint32_t call_id);
  void bundle_release();
  bool tree_store(const std::string &text, uint32_t call_id);
  bool restore_auto() const { return this->auto_restore_ && this->restore_auto_ != 0; }
  bool auto_restore() const { return this->auto_restore_; }
  bool set_auto_restore(bool enabled);
  bool restore_pending() const;
  void section_write(bool options, std::string &out, bool json);
  bool section_read(const char *section, const char *key, size_t key_len, const char *value, size_t value_len);
  void set_directory(const char *directory) { this->directory_ = directory; }
  bool download_folder_missing() const;
  bool download_override() const { return this->download_override_; }
  bool download_keep() const { return this->download_keep_; }
  bool set_download_override(bool enabled, bool keep);
  bool set_download_folder(const std::string &folder);
  const char *download_folder() const {
    return this->download_folder_ != nullptr ? this->download_folder_ : this->directory_;
  }
#ifdef USE_PACKAGE_MANAGER_HTTP
  void set_http_request_parent(http_request::HttpRequestComponent *http) { this->http_ = http; }
#endif
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  bool load();
  bool install(const std::string &source, const std::string &name, const std::string &version, uint32_t abi,
               SettingsTarget settings, const std::string &target);
  bool install_with_deps(const std::string &source, const std::string &name, const std::string &version, uint32_t abi,
                         const std::string &target);
  bool set_enabled(const std::string &name, bool enabled);
  bool is_core(const std::string &name) const {
    for (size_t i = 0; i < this->package_count_; i++) {
      if (name == this->packages_[i]->name)
        return this->is_core_(*this->packages_[i], 0);
    }
    return false;
  }
  void hold_start(const std::string &name, bool always = false);
  bool running(const std::string &name) {
    const Package *pkg = this->find_(name.c_str());
    return pkg != nullptr && pkg->module.ok();
  }
  std::string title(const Package &pkg);
  const char *credits(const Package &pkg);
  std::string section(const Package &pkg);
  std::string settings_entry(const Package &pkg);
  bool set_install_dir(const std::string &dir);
  const char *install_dir() const { return this->install_dir_; }
  bool installed_file(const char *name, const char *file, char *out, size_t len);
  bool load_image(uint8_t *block, size_t size, size_t capacity, LoadedPackage &pkg) {
    return this->loader_.load_block(block, size, capacity, pkg);
  }
  void unload_image(LoadedPackage &pkg) { this->loader_.unload(pkg); }
  bool disk_add(const std::string &path);
  bool disk_create(const std::string &path, uint32_t size_mb);
  bool disk_forget(const std::string &path);
  bool set_default_store(uint8_t store);
  bool set_default_store(const std::string &path);
  void set_install_store(uint8_t store) { this->install_store_ = store; }
  uint8_t default_store() const { return this->default_store_; }
  bool store_open(uint8_t store) const {
    return store == 0 ? this->store_.is_open() : store <= DISK_MAX && this->disks_[store - 1] != nullptr &&
                                                     this->disks_[store - 1]->is_open();
  }
  const char *store_path(uint8_t store) const {
    return store == 0 ? "internal" : store <= DISK_MAX && this->disks_[store - 1] != nullptr ? this->disks_[store - 1]->path() : "";
  }
  bool set_recovery(const std::string &name, bool recovery);
  bool set_hold(const std::string &name, bool hold);
  bool remove(const std::string &name);
  uint32_t firmware_id() const;
  const char *last_error() const { return this->last_error_; }
  bool is_installing() const { return this->installing_; }
  bool boot_settled() const { return this->boot_settled_; }
  uint16_t boot_issues() const { return this->boot_issues_; }
  uint8_t boot_progress() const;
  bool boot_complete() const;
  void blob_load(const char *name, std::function<void(const uint8_t *, uint32_t)> &&done);
  void blob_store(const char *name, const uint8_t *data, uint32_t len, std::function<void(bool)> &&done);
  void set_required(const char *names) { this->required_ = names; }
  bool reset_manager();
  bool format_internal();
  bool is_formatting() const { return this->formatting_; }
  bool store_space(uint8_t store, uint32_t &free_bytes, uint32_t &total_bytes);
  void restore_note(const char *name, bool marked = false, bool declined = false, uint8_t store = 0xFF);
  size_t restore_count() const { return this->restore_count_; }
  const char *restore_name(size_t index) const;
  std::string restore_title(size_t index);
  bool is_restoring() const { return this->restoring_; }
  uint16_t restore_total() const;
  uint16_t restore_done() const;
#ifdef USE_PACKAGE_MANAGER_HTTP
  uint16_t restore_fetched() const { return std::min(this->restore_fetched_, this->restore_total()); }
  bool is_downloading() const { return this->loading_ahead_ || this->dl_ != nullptr; }
#else
  uint16_t restore_fetched() const { return 0; }
  bool is_downloading() const { return false; }
#endif
  uint16_t restore_failed() const { return this->restore_failed_; }
  const char *restoring_name() const;
  bool first_install() const { return this->first_install_ != 0; }
  bool first_install_shown() const { return this->first_install_ != 0 || (this->starting_ && this->starting_first_); }
  bool is_starting() const { return this->starting_; }
  uint16_t start_total() const { return this->starting_total_; }
  uint16_t start_done() const { return this->starting_done_; }
  const char *starting_name() const { return this->starting_pkg_ != nullptr ? this->starting_pkg_->name : ""; }
  void restore_seen();
  void restore_dismiss();
  uint8_t install_store() const { return this->install_store_; }
  const char *installing_name() const { return this->installing_ ? this->pending_name_ : ""; }
  template<typename F> void add_on_change_callback(F &&callback) { this->on_change_.add(std::forward<F>(callback)); }
  template<typename F> void add_on_installed_change_callback(F &&callback) {
    this->on_installed_change_.add(std::forward<F>(callback));
  }
  bool installed_change_pending() const { return this->installed_sig_ != this->installed_seen_; }
  void installed_change_seen() {
    this->installed_seen_ = this->installed_sig_;
    if (this->starting_)
      this->defer([this]() { this->changed_(); });
  }
  template<typename F> void add_on_install_end_callback(F &&callback) {
    this->on_install_end_.add(std::forward<F>(callback));
  }
  bool on_demand(const Package &pkg) const { return (pkg.recovery & DEMAND_BIT) != 0; }
  std::string icon(const Package &pkg);
  std::string tile(const Package &pkg);
  std::string tile_picture(const Package &pkg) const;
  void tile_picture_read(const std::string &name, uint8_t *data, size_t cap, std::function<void(size_t)> &&done);
  bool app_open(const std::string &name);
  void apps_close();
#ifdef USE_JSON
  void dump_installed(JsonObject root);
  void dump_info(const std::string &name, JsonObject root);
  void dump_files(const std::string &name, JsonObject root);
  void dump_options(const std::string &name, JsonObject root);
  void dump_features(const std::string &name, JsonObject root);
  void dump_find(const std::string &query, JsonObject root);
  void dump_depends(const std::string &name, bool reverse, bool recursive, JsonObject root);
  void dump_architecture(JsonObject root);
#ifdef USE_PACKAGE_MANAGER_HTTP
  void dump_available(JsonObject root);
#endif
#endif
  uint16_t command_count() const override;
  size_t command_name(uint16_t index, char *buffer, size_t size) const override;
  uint8_t command_arg_count(uint16_t index) const override;
  size_t command_arg_name(uint16_t index, uint8_t arg, char *buffer, size_t size) const override;
  CommandArgType command_arg_type(uint16_t index, uint8_t arg) const override;
  bool run_command(const char *name, const char *args, size_t length, uint32_t call_id,
                   const char **problem) override;
  void start_mqtt();
#ifdef USE_PACKAGE_MANAGER_HTTP
  void add_repository(const char *name, const char *url, const char *public_key_hex);
  bool refresh();
  bool install_from_repo(const std::string &name);
  bool install_selected(const std::string &name, const std::string &features, const std::string &prefer);
  std::string plan_install(const std::string &depends, const std::string &prefer, bool *unavailable = nullptr,
                           bool roots = false);
  bool restore(const std::string &names);
  const char *last_chain() const { return this->chain_ != nullptr ? this->chain_ : ""; }
  void clear_chain();
  bool download(const std::string &name, const std::string &folder);
  bool repo_add(const std::string &name, const std::string &url, const std::string &public_key);
  bool repo_delete(const std::string &name);
  bool repo_enable(const std::string &name, bool enabled);
  bool is_refreshing() const { return this->refreshing_; }
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  bool firmware_update(const FirmwareOffer &offer);
  bool firmware_update_file(const std::string &path);
  bool firmware_file_check(const std::string &path, UpdateChain::FileChecked &&done);
  uint32_t update_target() const { return this->update_chain_ != nullptr ? this->update_chain_->target() : 0; }
  void on_shutdown() override;
  /// The packages are up and nothing runs that refuses an update
  bool update_possible() const { return this->boot_settled_ && !this->busy_(); }
  void set_update_listener(UpdateChain::Listener &&listener);
#endif
  int download_progress() const;
  template<typename F> void add_on_progress_callback(F &&callback) {
    this->on_progress_.add(std::forward<F>(callback));
  }
  bool cancel_install();
  uint16_t queue_left() const { return this->queue_count_ - this->queue_pos_; }

  template<typename F> void for_each_repository(F &&f) {
    if (this->repos_ == nullptr)
      return;
    for (size_t i = 0; i < REPO_MAX; i++) {
      if (this->repos_[i].used)
        f(static_cast<const Repository &>(this->repos_[i]));
    }
  }

  template<typename F> void for_each_available(F &&f) {
    if (this->available_ == nullptr)
      return;
    this->keep_available_();
    for (size_t i = 0; i < this->available_count_; i++) {
      const AvailablePackage &p = this->available_[i];
      if (p.core || this->board_excluded_(p.name))
        continue;
      f(p, static_cast<const Repository &>(this->repos_[p.repo]));
    }
  }
  bool is_offered(const char *name) { return this->find_available_(name) != nullptr; }
  bool is_board_choice(const char *name) {
    const AvailablePackage *pkg = this->find_available_(name);
    return pkg != nullptr && pkg->board;
  }
  bool group_open(const char *group, size_t len) { return this->group_open_(group, len, "", true); }
  bool feature_open(const PackageFeature &feature, const std::string &prefer) {
    return this->feature_open_(feature, prefer.c_str());
  }
#endif
  bool is_corepackage(const char *name);

  template<typename F> void for_each(F &&f) {
    if (!this->open_())
      return;
    for (size_t i = 0; i < this->package_count_; i++) {
      if (this->packages_[i]->used)
        f(static_cast<const Package &>(*this->packages_[i]));
    }
  }

  int setting_get(const Package &pkg, const char *key, char *out, size_t len);
  int setting_set(const Package &pkg, const char *key, const char *value);
  bool set_option(const std::string &name, const std::string &path, const std::string &value);
  using PendingText = std::basic_string<char, std::char_traits<char>, RAMAllocator<char>>;
  const PendingText *option_pending(const std::string &name, const std::string &path) const {
    for (const OptionPending &p : this->option_pending_) {
      if (std::string_view(p.name) == name && std::string_view(p.path) == path)
        return &p.value;
    }
    return nullptr;
  }
  void option_pending_set(const std::string &name, const std::string &path, const std::string &value) {
    for (OptionPending &p : this->option_pending_) {
      if (std::string_view(p.name) == name && std::string_view(p.path) == path) {
        p.value.assign(value.data(), value.size());
        return;
      }
    }
    this->option_pending_.push_back(OptionPending{PendingText(name.data(), name.size()),
                                                  PendingText(path.data(), path.size()),
                                                  PendingText(value.data(), value.size())});
  }
  void option_pending_drop(const std::string &name) {
    for (size_t i = this->option_pending_.size(); i-- > 0;) {
      if (name.empty() || std::string_view(this->option_pending_[i].name) == name)
        this->option_pending_.erase(this->option_pending_.begin() + i);
    }
    if (this->option_pending_.empty())
      this->option_pending_.shrink_to_fit();
  }
  struct DiskPlace {
    std::string root;
    std::string text;
  };
  using DiskPlaces = std::vector<DiskPlace, RAMAllocator<DiskPlace>>;
  DiskPlaces &disk_places() { return this->disk_places_; }
#ifdef USE_JSON
  JsonObject options_dump(const std::string &name) {
    if (this->opt_cache_ != nullptr && this->opt_cache_name_ == name)
      return this->opt_cache_->root();
    this->options_cache_drop();
    void *mem = RAMAllocator<json::JsonBuilder>(RAMAllocator<json::JsonBuilder>::ALLOC_EXTERNAL).allocate(1);
    if (mem == nullptr)
      return JsonObject();
    this->opt_cache_ = new (mem) json::JsonBuilder();
    this->opt_cache_name_ = name;
    this->dump_options(name, this->opt_cache_->root());
    this->defer("pm_opt_cache", [this]() { this->options_cache_drop(); });
    return this->opt_cache_->root();
  }
  void options_cache_drop() {
    if (this->opt_cache_ == nullptr)
      return;
    this->opt_cache_->~JsonBuilder();
    RAMAllocator<json::JsonBuilder>(RAMAllocator<json::JsonBuilder>::ALLOC_EXTERNAL).deallocate(this->opt_cache_, 1);
    this->opt_cache_ = nullptr;
    std::string().swap(this->opt_cache_name_);
  }
#endif
  using StepList = std::vector<std::string, RAMAllocator<std::string>>;
  StepList &option_steps() { return this->option_steps_; }
  std::string &option_steps_final() { return this->option_steps_final_; }
  void option_steps_hold(const std::string &name, bool change) {
    this->option_steps_held_ = name;
    this->option_steps_change_ = change;
  }
  std::string option_steps_take(bool &change) {
    change = this->option_steps_change_;
    this->option_steps_change_ = false;
    std::string held;
    held.swap(this->option_steps_held_);
    return held;
  }
  bool set_features(const std::string &name, const std::string &features, const std::string &prefer);
  using RecordListener = void (*)(void *ctx, const char *list, const char *record);
  static constexpr size_t RECORD_NAME_MAX = 31;
  struct RecordOp;
  bool set_record(const std::string &name, const std::string &list, const std::string &record,
                  const std::string &field, const std::string &value);
  bool remove_record(const std::string &name, const std::string &list, const std::string &record);
  bool add_record_listener(const char *name, RecordListener fn, void *ctx);
  void remove_record_listener(RecordListener fn, void *ctx);
  int record_names(const char *name, const char *list, char *out, size_t len);
  int record_get(const char *name, const char *list, const char *record, const char *field, char *out, size_t len);
  bool features_text(const std::string &name, std::string &definition, std::string &selection);
  uintptr_t find_symbol(const char *name, Package **provider = nullptr);
  uintptr_t bind_symbol(const char *name);
  void forget_registrations(void *target);
  void undo_registration_scope(void *scope);
  Package *code_owner(const void *address);
  Package *data_owner(const void *address);
  bool pin_claim(Package &pkg, const char *path, const char *value, bool shared);
  bool package_pin_held(int pin) const;
  bool pin_reserved(int pin) const;
  const char *pin_holder_(const Package *self, int pin, bool assign, const char **detail);
  void pins_board_set_(const char *text, size_t len);
  void meta_fetch_();
  void meta_done_(storage::StorageError err);
  void meta_chunk_();
  void meta_close_(storage::StorageError err);
  bool meta_folder_(const Package &pkg, char *out, size_t len) const;
  void meta_take_(Package &pkg, char *text, uint32_t len);
  void meta_save_(const Package &pkg);
  bool region_allocate_();
  void meta_store_(InstallTail *tail);
  void picture_store_(InstallTail *tail);
  bool region_read_(const Package &pkg, uint32_t position, uint8_t *data, size_t len, std::function<void(bool)> &&done);
  void picture_step_(const std::string &name, uint8_t *data, size_t cap, std::function<void(size_t)> &&done,
                     uint32_t len, uint32_t crc, uint8_t tries);
  void meta_region_read_(Package &pkg);
#ifdef USE_SAFE_MODE_SPLIT
  bool go_safe();
  const char *safe_refusal();
  bool safe_after_load();
  void hold_kept() { this->safe_hold_ = true; }
  void tier_started();
#endif

 protected:
  void changed_();
  void setup_mqtt_();
  void mqtt_command_(JsonObject root);
  void mqtt_state_();
  bool install_(const std::string &source, const std::string &name, const std::string &version, uint32_t abi,
                SettingsTarget settings, const std::string &target, const uint8_t *sha256);
  void install_ended_(bool ok);
  bool refuse_(const char *format, ...) __attribute__((format(printf, 2, 3)));
  bool update_refuses_();
  Package *installed_or_refuse_(const std::string &name);
  bool open_();
  Package *add_package_(uint8_t store, uint32_t slot);
  Package *slot_package_(uint8_t store, uint32_t slot);
  Package *disk_package_(uint8_t store, uint32_t slot, const char *name);
  void record_update_(const Package &pkg);
  void record_remove_(const char *name);
  void default_store_check_();
  bool default_disk_pending_() const;
  Package *default_provider_();
  bool provider_install_(const char *name, uint8_t store);
  bool disk_driver_(const char *name);
  bool disk_needs_(const char *user, const char *name, uint8_t depth);
  void queue_disk_resume_();
  void manual_start_();
  void manual_drop_();
  bool disk_starting_(uint8_t store);
  bool install_dir_starting_();
  void mounts_watch_();
  void disks_mounted_();
  void boot_settle_();
  bool mounts_watched_{false};
  bool default_disk_coming_();
  bool disks_coming_();
  bool meta_loading_() const;
  Package *find_(const char *name);
  bool kv_batch_(const char *ns, const storage::KvItem *items, size_t count,
                 std::function<void(storage::StorageError)> &&done);
  bool kv_waits_() const;
  void install_tail_(InstallTail *tail);
  void tail_store_(InstallTail *tail);
  void parked_store_(InstallTail *tail);
  void install_done_(InstallTail *tail);
  void title_load_(Package &pkg);
  bool parked_read_(InstallTail *tail);
  bool pins_stored_read_(InstallTail *tail);
  void parked_apply_(InstallTail *tail);
  bool selected_(const char *name) const;
  bool name_setting_(const char *name, const char *key, const char *value);
  bool option_store_(Package &pkg, const char *path, const char *value, bool restart);
  bool option_park_(const char *name, const char *path, const char *value);
  struct RecordListenerEntry {
    char name[RECORD_NAME_MAX + 1];
    RecordListener fn;
    void *ctx;
  };
  bool record_queue_(const char *name, const char *list, const char *record, const char *field, const char *value,
                     bool remove);
  void record_next_();
  bool record_apply_(RecordOp *op);
  void record_done_(RecordOp *op, bool ok);
  bool record_line_(const char *name, const char *key, size_t key_len, const char *value);
#ifdef USE_JSON
  void dump_records_(const Package &pkg, JsonObject root);
#endif
  std::vector<RecordOp *, RAMAllocator<RecordOp *>> record_ops_{
      RAMAllocator<RecordOp *>(RAMAllocator<RecordOp *>::ALLOC_EXTERNAL)};
  std::vector<RecordListenerEntry, RAMAllocator<RecordListenerEntry>> record_listeners_{
      RAMAllocator<RecordListenerEntry>(RAMAllocator<RecordListenerEntry>::ALLOC_EXTERNAL)};
  struct OptionPending {
    PendingText name;
    PendingText path;
    PendingText value;
  };
  std::vector<OptionPending, RAMAllocator<OptionPending>> option_pending_{
      RAMAllocator<OptionPending>(RAMAllocator<OptionPending>::ALLOC_EXTERNAL)};
  std::vector<OptionPending, RAMAllocator<OptionPending>> parked_values_{
      RAMAllocator<OptionPending>(RAMAllocator<OptionPending>::ALLOC_EXTERNAL)};
  const PendingText *parked_value_(const char *name, const char *key) const;
  void parked_set_(const char *name, const char *key, const char *value);
  void parked_drop_(const char *name);
  void parked_load_(uint32_t handle);
  void parked_keep_();
  uint32_t parked_sum_{0};
  DiskPlaces disk_places_{RAMAllocator<DiskPlace>(RAMAllocator<DiskPlace>::ALLOC_EXTERNAL)};
#ifdef USE_JSON
  json::JsonBuilder *opt_cache_{nullptr};
  std::string opt_cache_name_;
#endif
  StepList option_steps_{RAMAllocator<std::string>(RAMAllocator<std::string>::ALLOC_EXTERNAL)};
  std::string option_steps_final_;
  std::string option_steps_held_;
  bool option_steps_change_{false};
  bool selection_park_(const char *name, const char *text);
  bool restore_set_(const char *names, size_t len);
  void files_erase_(const Package &pkg, bool with_dir);
  bool files_read_(const Package &pkg, const char *key, storage::RamBuffer &data, size_t *size);
  bool text_read_(const char *name, const char *key, storage::RamBuffer &data, size_t *size);
  const char *selection_text_(const char *name, storage::RamBuffer &stored, size_t *size);
  bool group_installed_(const char *group, size_t len);
  bool depends_back_(const char *group, size_t len, const char *owner);
  const char *port_holder_(const char *name, const char *depends);
  bool features_merge_(const char *name, const char *features, const char *selection, StoreText &depends);
  void features_commit_();
  bool choice_set_(const std::string &name, const std::string &features, const std::string &prefer);
  bool features_known_(const char *name, const std::string &features);
  void choice_free_();
  int option_line_(const Package &pkg, const char *path, char *line, size_t len);
  bool write_entry_(Package &pkg);
  bool index_held_() const;
  bool index_commit_(uint8_t store, std::function<void(bool)> &&done);
  void index_changed_(uint8_t store);
  void index_flush_(uint8_t after);
  void index_flush_next_();
  uint8_t index_dirty_{0};
  uint8_t after_flush_{0};
  uint8_t index_failed_{0};
  bool flushing_{false};
  PendingText restore_held_;
  bool start_(Package &pkg);
  bool started_(Package &pkg, bool core);
  bool core_start_(Package &pkg);
  void enable_with_depends_(Package &pkg, uint8_t depth);
  void demand_(Package &pkg, uint8_t depth);
  void apps_close_pass_();
  bool closing_apps_{false};
  void default_wait_arm_();
  void enter_safe_mode_();
  bool is_required_(const char *name, uint8_t depth);
  const char *required_{""};
  bool formatting_{false};
  bool request_stop_(Package &pkg, AfterStop after);
  const Package *needed_by_(const Package &pkg) const;
  bool stop_overlaps_(const Package &pkg) const;
  void release_bindings_(Package &pkg);
  void restart_with_users_(Package &pkg);
  void restart_pass_();
  bool uses_(const Package &user, const Package &target, uint8_t depth);
  Package *restart_target_{nullptr};
  AfterStop restart_after_{AfterStop::RESTART};
  bool needs_name_(const Package &user, const char *name, uint8_t depth, bool start = false);
  bool follows_(const Package &user, const Package &target) const;
  bool backs_store_(const char *name, uint8_t store);
  uint8_t backed_disk_(const char *name);
  void mounts_note_(storage::Storage *storage);
  void mounts_save_();
  void mounts_load_();
  bool mount_provider_(const char *path, char *out, size_t out_size) const;
  void restore_first_();
  const char *download_dir_(uint32_t size);
  const char *ramdisk_open_(uint32_t size);
  void ramdisk_release_();
#ifdef USE_BINARY_STORAGE_PSRAM
  binary_storage::PsramDisk *ramdisk_dev_{nullptr};
  binary_storage::LittleFSMount *ramdisk_fs_{nullptr};
#endif
  bool bundle_hold_{false};
  bool bundle_last_{false};
  void core_next_(bool ok);
  void core_end_(bool ok);
  void core_finish_(bool ok);
  bool core_ok_{false};
  bool first_start_load_();
  void first_start_run_();
  void first_start_next_(bool ok);
  void first_start_drop_();
  FirstStartNote first_note_{};
  PendingText first_names_;
  FirstStartStep first_step_{FirstStartStep::NONE};
  uint8_t first_tries_{0};
  uint8_t early_prefs_{0};
  void core_list_set_(const char *names);
  void core_list_load_();
  void tree_read_();
  void tree_free_();
  void tree_bind_(Package &pkg);
  int tree_find_(const char *name, size_t len) const;
  void tree_order_();
  template<typename F> bool each_dep_(const Package &pkg, F &&fn, bool start = false) const;
  bool tree_dirty_{false};
  bool order_dirty_{false};
  bool in_loop_{false};
  uint8_t *tree_buf_{nullptr};
  uint32_t tree_len_{0};
  char *tree_text_{nullptr};
  uint32_t tree_text_len_{0};
  TreeNode *tree_nodes_{nullptr};
  uint16_t tree_node_count_{0};
  uint16_t tree_node_cap_{0};
  uint16_t tree_lines_{0};
  uint16_t *tree_edges_{nullptr};
  uint16_t tree_edge_cap_{0};
  uint16_t boot_issues_{0};
  bool core_listed_(const char *name) const;
  void board_only_set_(const char *text, size_t len);
  void board_options_(const char *name, const char *path, const char *value);
  bool board_only_has_(const char *name) const;
  bool board_excluded_(const char *name) const;
  PendingText board_only_;
  bool core_missing_();
  bool is_core_(const Package &pkg, uint8_t depth) const;
  void core_mark_() const;
  void core_mark_from_(Package &pkg, uint8_t depth) const;
  mutable bool core_dirty_{true};
  char *core_list_{nullptr};
  size_t core_list_size_{0};
  bool core_waiting_{false};
  bool core_marked_{false};
  void prefs_setup_();
  void early_pref_(uint8_t pref) { this->early_prefs_ |= this->core_waiting_ ? pref : 0; }
  char *core_names_{nullptr};
  size_t core_len_{0};
  size_t core_pos_{0};
  uint32_t core_call_{0};
  bool core_running_{false};
  bool put_accept_(const std::string &name, uint32_t size, uint32_t offset);
  bool put_begin_(const std::string &name, uint32_t offset, size_t n, uint32_t call_id);
  void put_write_();
  void put_done_(storage::StorageError err);
  void put_close_();
  const uint8_t *bundle_base_();
  void bundle_next_();
  void bundle_written_(storage::StorageError err);
  void bundle_end_(bool ok);
  uint8_t *put_buf_{nullptr};
  storage::StreamHandle put_stream_{};
  char put_name_[sizeof(StoreEntry::name)]{};
  uint32_t put_size_{0};
  uint32_t put_have_{0};
  size_t put_len_{0};
  uint32_t put_call_{0};
  bool put_busy_{false};
  ESPPreferenceObject download_pref_;
  ESPPreferenceObject auto_restore_pref_;
  ESPPreferenceObject pins_board_pref_;
  uint64_t pins_board_{0};
  bool auto_restore_{false};
  bool queue_disk_wait_{false};
  void *manual_{nullptr};
  uint32_t pending_size_{0};
  bool download_override_{false};
  bool download_keep_{true};
  bool download_temp_{false};
  char *mounts_{nullptr};
  size_t mounts_cap_{0};
  uint16_t restore_internal_{0};
  uint8_t restore_disk_{0};
#ifdef USE_SAFE_MODE_SPLIT
  void safe_stop_pass_();
  bool kept_in_safe_(const Package &pkg, uint8_t depth) const;
  bool going_safe_{false};
  bool safe_hold_{false};
  bool safe_after_load_{false};
#endif
  void finish_stop_(Package &pkg);
  void released_(Package &pkg);
  void after_stop_(Package &pkg);
  bool undo_registrations_(Package &pkg, bool retry);
  storage::PathStorage *storage_at_(const char *dir, char *rel, size_t len, const char *file);
  void installed_(storage::StorageError err, const char *why = nullptr);
  void unpack_start_(storage::PathStorage *ps, const char *rel);
  void unpack_read_();
  void unpack_step_();
  void unpack_event_(IpkReader::Event event);
  void unpack_open_();
  void unpack_store_();
  void unpack_free_();
  IpkReader::Event unpack_work_();
  bool unpack_fill_();
  bool unpack_control_();
  bool unpack_data_();
  bool unpack_file_end_();
  static void unpack_run_(void *arg);
  StaticTask unpack_worker_;
  void load_done_(bool loaded);
  static void load_run_(void *arg);
  StaticTask load_worker_;
  bool crash_checked_{false};
  bool crashed_{false};
  uint32_t crashed_id_{0};
  uint8_t crashed_count_{0};
  Package *load_pkg_{nullptr};
  const uint8_t *load_image_{nullptr};
  void unpack_finish_(storage::StorageError err, const char *why);
  void file_open_();
  void file_folder_(size_t from);
  void file_begin_();
  void file_write_();
  void file_close_();
  void commit_install_();
  bool control_check_();
  void need_lines_(const uint8_t *data, size_t len, bool end);

  PackageStore store_;
  FileStore *disks_[DISK_MAX]{};
  uint8_t default_store_{0};
  Package *install_wait_{nullptr};
  bool manual_follows_{false};
  void start_queued_();
  bool disks_waited_{false};
  bool default_disk_unavailable_{false};
  bool boot_settling_{false};
  bool boot_settled_{false};
  bool start_wait_{false};
  uint8_t install_store_{0xFF};
  uint8_t pending_store_{0};
  ESPPreferenceObject disks_pref_;
  void disks_load_();
  void disks_save_();
  void disk_opened_(uint8_t store, bool ok);
  void disk_lost_(uint8_t store);
  void storage_changed_(storage::Storage *storage, bool registered);
  PackageLoader loader_;
  Package **packages_{nullptr};
  uint32_t package_count_{0};
  uint32_t package_cap_{0};
  PackageUnpack *up_{nullptr};
  InstallChoice *choice_{nullptr};
  void restore_load_();
  void restore_save_(const std::function<void(bool)> &done = {});
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  friend class UpdateChain;
  void core_roots_(const std::function<void(const char *name, const char *selected)> &fn);
  void restore_for_update_(const std::function<void(bool)> &done);
  void restore_update_undo_();
  bool first_start_note_(const FirstStartNote &note, const std::string &names);
  enum class SetupState : uint8_t { IDLE, CALLING, ANSWERED, WAITING };
  enum class SetupResult : uint8_t { NO_WAIT, DONE, MISSING, LEFT_OVER };
  SetupResult setup_result_(const std::string &name, std::string_view args, std::string &value);
  bool setup_save_(const char *text, size_t size);
  void setup_load_(bool from_start);
  void setup_next_();
  bool setup_ready_(const std::string &name) const;
  void setup_rest_();
  void setup_store_();
  void setup_end_();
  static void setup_answer_(void *context, bool success, const char *error, const uint8_t *data, size_t length);
  PendingText setup_text_;
  size_t setup_pos_{0};
  SetupState setup_state_{SetupState::IDLE};
  enum class SetupWait : uint8_t { NONE, STORAGE, NETWORK };
  void setup_event_(SetupWait what);
  SetupWait setup_wait_{SetupWait::NONE};
  bool busy_() const;
  bool update_ready_();
  UpdateChain *update_chain_get_();
  UpdateChain *update_chain_{nullptr};
  uint8_t undo_first_install_{0};
  uint8_t undo_restore_auto_{0};
#endif
  void restore_free_();
  void restore_forget_(const char *name);
  using RestoreName = char[sizeof(StoreEntry::name)];
  struct RestoreEntry {
    RestoreName name;
    bool marked;
    bool declined;
    uint8_t store;
  };
  uint8_t restore_store_(const char *name) const;
  RestoreEntry *restore_list_{nullptr};
  PackageMetaRead *meta_read_{nullptr};
  uint16_t restore_count_{0};
  uint16_t restore_cap_{0};
  bool restore_loading_{false};
  bool restore_loaded_{false};
  bool restore_marked_ran_{false};
  bool restore_by_itself_() const;
  bool first_install_resume_{false};
  uint8_t first_install_{0};
  uint8_t restore_auto_{0};
  uint16_t restore_failed_{0};
  uint16_t restore_marked_{0};
  bool restoring_{false};
  bool starting_{false};
  bool starting_first_{false};
  uint16_t starting_total_{0};
  uint16_t starting_done_{0};
  const Package *starting_pkg_{nullptr};
  uint16_t start_left_() const;
  const char *restore_count_text_(char *out, size_t size, uint16_t done) const;
  bool installing_{false};
  bool web_restart_pending_{false};
#ifdef USE_PACKAGE_MANAGER_HTTP
  storage::StorageError download_(const std::string &url, storage::PathStorage *dst, const char *rel,
                                  const uint8_t *sha256);
  void read_download_();
  void download_chunk_(int n);
  void download_done_(storage::StorageError err);
  using HttpDone = void (PackageManager::*)(bool ok);
  using HttpRead = void (PackageManager::*)(int n);
  void http_begin_(const std::string &url, HttpDone done);
  void http_read_(uint8_t *buf, size_t len, HttpRead done);
  void http_finish_(bool ok);
  void http_end_();
  static void http_run_(void *arg);
  void small_opened_(bool ok);
  void index_opened_(bool ok);
  void download_opened_(bool ok);
  HttpDone http_done_{nullptr};
  HttpRead http_read_done_{nullptr};
  StaticTask http_worker_;
  char *http_url_{nullptr};
  size_t http_url_size_{0};
  std::shared_ptr<http_request::HttpContainer> http_opened_;
  uint8_t *http_buf_{nullptr};
  size_t http_len_{0};
  bool http_reading_{false};
  std::string package_url_(const AvailablePackage &pkg) const;
  bool ahead_start_();
  void ahead_next_();
  void ahead_loaded_(storage::StorageError err, const char *why);
  bool pack_start_();
  void pack_opened_(bool ok);
  void pack_next_();
  PackStep pack_read_();
  PackStep pack_parse_();
  void pack_step_(PackStep step);
  void pack_written_(storage::StorageError err);
  void pack_end_(bool ok);
  GitPack *pack_{nullptr};
  PendingText ahead_;
  PendingText loaded_;
  char ahead_for_[sizeof(StoreEntry::name)]{};
  uint8_t ahead_failures_{0};
  bool loading_ahead_{false};
  bool restore_early_{false};
  bool repos_alloc_();
  Repository *find_repo_(const char *name);
  Repository *free_repo_();
  void load_repositories_();
  bool save_repositories_();
  void refresh_next_();
  void open_repo_index_();
  void open_signature_();
  void open_small_(const std::string &url, uint8_t what);
  bool signature_read_();
  bool signature_ok_();
  void open_index_(bool gz);
  void read_index_();
  void signature_chunk_(int n);
  void signature_end_(bool readable);
  void index_chunk_(int n);
  bool index_input_(bool final);
  void index_bytes_(const uint8_t *data, size_t len);
  void index_line_();
  void index_read_(bool ok);
  void free_reader_();
  AvailablePackage *index_slot_();
  void end_paragraph_(bool arch_ok, uint8_t repo);
  void refresh_done_();
  void drop_available_(uint8_t repo);
  void keep_available_();
  void release_available_();
  AvailablePackage *find_available_(const char *name);
  bool queued_(const char *name);
  bool queue_add_(const char *name, uint16_t depth);
  bool chosen_(const char *name, const char *prefer, bool own = true) const;
  bool group_choice_(const char *group, size_t len);
  bool group_held_(const char *group, size_t len, const char *prefer);
  bool group_open_(const char *group, size_t len, const char *prefer, bool nested);
  bool feature_open_(const PackageFeature &feature, const char *prefer);
  bool queue_group_(const char *owner, const char *group, size_t len, const char *selection, uint16_t depth);
  bool queue_open_(const char *name);
  void plan_group_(const char *group, size_t len, const char *prefer, PlanList &plan, uint16_t depth);
  void plan_add_(const char *name, PlanList &plan, uint16_t depth);
  bool queue_next_();
  void queue_end_();
  void restore_next_();
  bool index_complete_() const;
  void restore_finish_();
  void first_install_end_();
  void restore_marked_start_();
  char *chain_{nullptr};
  size_t chain_size_{0};
  char *restore_queue_{nullptr};
  size_t restore_queue_len_{0};
  size_t restore_pos_{0};
  uint16_t restore_total_{0};
  uint16_t restore_installed_{0};
  uint16_t restore_fetched_{0};
  bool restore_busy_{false};
  bool restore_refresh_tried_{false};

  http_request::HttpRequestComponent *http_{nullptr};
  std::shared_ptr<http_request::HttpContainer> container_;
  storage::StreamHandle stream_{};
  PackageDownload *dl_{nullptr};
  uint32_t last_data_time_{0};
  Repository *repos_{nullptr};
  AvailablePackage *available_{nullptr};
  IndexReader *reader_{nullptr};
  ESPPreferenceObject repos_pref_;
  uint16_t available_count_{0};
  uint16_t available_cap_{0};
  uint8_t refresh_repo_{0};
  bool refreshing_{false};
  bool cancel_{false};
  bool download_only_{false};
  int8_t progress_shown_{-1};
  LazyCallbackManager<void(int)> on_progress_;
  uint16_t queue_count_{0};
  uint16_t queue_pos_{0};
  uint16_t queue_cap_{0};
  char (*queue_)[sizeof(StoreEntry::name)]{nullptr};
#endif

  const char *directory_{nullptr};
  char *download_folder_{nullptr};
  char *install_dir_{nullptr};
  ESPPreferenceObject install_dir_pref_;
  ESPPreferenceObject folder_pref_;
  uint8_t running_{0};
  uint8_t stopping_{0};
  bool held_always_{false};
  char pending_name_[sizeof(StoreEntry::name)]{};
  char held_name_[sizeof(StoreEntry::name)]{};
  char pending_version_[sizeof(StoreEntry::version)]{};
  char pending_file_[storage::STORAGE_VFS_PATH_MAX]{};
  uint32_t pending_abi_{0};
  char last_error_[96]{};
  SettingsTarget pending_settings_{SettingsTarget::PREFERENCES};
  LazyCallbackManager<void()> on_change_;
  LazyCallbackManager<void()> on_install_end_;
  LazyCallbackManager<void()> on_installed_change_;
  uint32_t installed_sig_{0};
  uint32_t installed_seen_{0};
};

template<typename... Ts> class LoadAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  void play(const Ts &...x) override { this->parent_->load(); }
};

template<typename... Ts> class InstallAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, source)
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(std::string, version)
  TEMPLATABLE_VALUE(uint32_t, abi)
  TEMPLATABLE_VALUE(std::string, target)
  void play(const Ts &...x) override {
    this->parent_->install(this->source_.value(x...), this->name_.value(x...), this->version_.value(x...),
                           this->abi_.value_or(x..., 0), SettingsTarget::PREFERENCES,
                           this->target_.value_or(x..., ""));
  }
};

template<typename... Ts> class EnableAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  void set_enabled(bool enabled) { this->enabled_ = enabled; }
  void play(const Ts &...x) override { this->parent_->set_enabled(this->name_.value(x...), this->enabled_); }

 protected:
  bool enabled_{true};
};

class InstalledChangeTrigger : public Trigger<> {
 public:
  explicit InstalledChangeTrigger(PackageManager *parent) {
    parent->add_on_installed_change_callback([this]() { this->trigger(); });
  }
};

template<typename... Ts> class InstalledChangePendingCondition : public Condition<Ts...>, public Parented<PackageManager> {
 public:
  bool check(const Ts &...x) override { return this->parent_->installed_change_pending(); }
};

template<typename... Ts> class BootSettledCondition : public Condition<Ts...>, public Parented<PackageManager> {
 public:
  bool check(const Ts &...x) override { return this->parent_->boot_settled(); }
};

template<typename... Ts> class BootCompleteCondition : public Condition<Ts...>, public Parented<PackageManager> {
 public:
  bool check(const Ts &...x) override { return this->parent_->boot_complete(); }
};

template<typename... Ts> class FirstInstallCondition : public Condition<Ts...>, public Parented<PackageManager> {
 public:
  bool check(const Ts &...x) override { return this->parent_->first_install(); }
};

template<typename... Ts> class RestoreReadAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  Trigger<bool, bool, int, int, std::string> *get_update_trigger() { return &this->update_trigger_; }
  Trigger<bool, bool, bool, int, int, std::string> *get_first_install_trigger() {
    return &this->first_install_trigger_;
  }
  Trigger<> *get_idle_trigger() { return &this->idle_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const bool starting = this->parent_->is_starting();
    const bool active = starting || this->parent_->is_restoring();
    const bool first = this->parent_->first_install_shown();
    if (!active && (!first || this->parent_->restore_failed() == 0)) {
      this->idle_trigger_.trigger();
      return;
    }
    const bool loading = active && !starting && this->parent_->is_downloading();
    int done = loading ? this->parent_->restore_fetched() : this->parent_->restore_done();
    int total = this->parent_->restore_total();
    std::string name = this->parent_->restoring_name();
    if (starting) {
      done = this->parent_->start_done();
      total = this->parent_->start_total();
      name = this->parent_->starting_name();
    }
    if (first) {
      this->first_install_trigger_.trigger(active, loading, starting, done, total, name);
    } else {
      this->update_trigger_.trigger(loading, starting, done, total, name);
    }
  }

 protected:
  Trigger<bool, bool, int, int, std::string> update_trigger_;
  Trigger<bool, bool, bool, int, int, std::string> first_install_trigger_;
  Trigger<> idle_trigger_;
};

template<typename... Ts> class RestoreSeenAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  void play(const Ts &...x) override { this->parent_->restore_seen(); }
};

template<typename... Ts> class InstalledChangeSeenAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  void play(const Ts &...x) override { this->parent_->installed_change_seen(); }
};

template<typename... Ts> class RunningCondition : public Condition<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  bool check(const Ts &...x) override { return this->parent_->running(this->name_.value(x...)); }
};

template<typename... Ts> class RecoveryAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  void set_recovery(bool recovery) { this->recovery_ = recovery; }
  void play(const Ts &...x) override { this->parent_->set_recovery(this->name_.value(x...), this->recovery_); }

 protected:
  bool recovery_{true};
};

template<typename... Ts> class CallAction : public Action<Ts...> {
 public:
  explicit CallAction(const char *name) : name_(name) {}
  TEMPLATABLE_VALUE(std::string, text)
  TEMPLATABLE_VALUE(int, number)
  void set_all(bool all) { this->all_ = all; }
  void play(const Ts &...x) override {
    if (this->all_) {
      call_all(this->name_, this->text_.value_or(x..., ""), this->number_.value_or(x..., 0));
    } else {
      call(this->name_, this->text_.value_or(x..., ""), this->number_.value_or(x..., 0));
    }
  }

 protected:
  const char *name_;
  bool all_{false};
};

template<typename... Ts> class RemoveAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  void play(const Ts &...x) override { this->parent_->remove(this->name_.value(x...)); }
};

inline std::string record_field_value(PackageManager *pm, const char *name, const char *list, const char *record,
                                      const char *field) {
  char value[257];
  return pm->record_get(name, list, record, field, value, sizeof(value)) > 0 ? std::string(value) : std::string();
}

inline std::vector<std::string> record_field_values(PackageManager *pm, const char *name, const char *list,
                                                    const char *record, const std::vector<const char *> &fields) {
  std::vector<std::string> values;
  values.reserve(fields.size());
  for (const char *field : fields)
    values.push_back(record_field_value(pm, name, list, record, field));
  return values;
}

template<typename... Ts> class RecordsAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  static constexpr size_t NAMES_CAP = 16 * 256;
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(std::string, list)
  TEMPLATABLE_VALUE(int, offset)
  using RowTrigger = Trigger<std::string, std::vector<std::string>>;
  void set_fields(std::vector<const char *> fields) { this->fields_ = std::move(fields); }
  void add_row(RowTrigger *row) { this->rows_.push_back(row); }
  Trigger<int, int> *get_done_trigger() { return &this->done_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr) {
      this->done_trigger_.trigger(0, 0);
      return;
    }
    const std::string name = this->name_.value(x...);
    const std::string list = this->list_.value(x...);
    const int offset = std::max(0, this->offset_.value_or(x..., 0));
    RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
    char *text = chars.allocate(NAMES_CAP);
    if (text == nullptr) {
      this->done_trigger_.trigger(0, 0);
      return;
    }
    int total = 0;
    int shown = 0;
    if (this->parent_->record_names(name.c_str(), list.c_str(), text, NAMES_CAP) > 0) {
      for (char *at = text; *at != '\0';) {
        char *comma = std::strchr(at, ',');
        if (comma != nullptr)
          *comma = '\0';
        if (*at != '\0') {
          if (total >= offset && static_cast<size_t>(shown) < this->rows_.size()) {
            this->rows_[shown]->trigger(std::string(at), record_field_values(this->parent_, name.c_str(), list.c_str(),
                                                                             at, this->fields_));
            shown++;
          }
          total++;
        }
        if (comma == nullptr)
          break;
        at = comma + 1;
      }
    }
    chars.deallocate(text, NAMES_CAP);
    this->done_trigger_.trigger(total, shown);
  }

 protected:
  std::vector<const char *> fields_;
  std::vector<RowTrigger *> rows_;
  Trigger<int, int> done_trigger_;
};

template<typename... Ts> class RecordReadAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(std::string, list)
  TEMPLATABLE_VALUE(std::string, record)
  void set_fields(std::vector<const char *> fields) { this->fields_ = std::move(fields); }
  Trigger<std::vector<std::string>> *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    const std::string record = this->record_.value(x...);
    if (this->parent_ == nullptr || record.empty()) {
      this->read_trigger_.trigger(std::vector<std::string>(this->fields_.size()));
      return;
    }
    const std::string name = this->name_.value(x...);
    const std::string list = this->list_.value(x...);
    this->read_trigger_.trigger(
        record_field_values(this->parent_, name.c_str(), list.c_str(), record.c_str(), this->fields_));
  }

 protected:
  std::vector<const char *> fields_;
  Trigger<std::vector<std::string>> read_trigger_;
};

template<typename... Ts> class RecordSaveAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(std::string, list)
  TEMPLATABLE_VALUE(std::string, record)
  TEMPLATABLE_VALUE(std::string, replace)
  void add_field(const char *field, TemplatableValue<std::string, Ts...> value, TemplatableValue<bool, Ts...> used,
                 bool keep, TemplatableValue<bool, Ts...> required) {
    this->fields_.push_back(Field{field, std::move(value), std::move(used), keep, std::move(required)});
  }
  Trigger<> *get_saved_trigger() { return &this->saved_trigger_; }
  Trigger<std::string> *get_error_trigger() { return &this->error_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr) {
      this->error_trigger_.trigger(std::string("no package manager"));
      return;
    }
    const std::string name = this->name_.value(x...);
    const std::string list = this->list_.value(x...);
    const std::string record = this->record_.value(x...);
    const std::string replace = this->replace_.value_or(x..., std::string());
    if (record.empty()) {
      this->error_trigger_.trigger(std::string("no name"));
      return;
    }
    std::vector<std::string> values;
    values.reserve(this->fields_.size());
    for (Field &field : this->fields_) {
      const bool used = field.used.value_or(x..., true);
      values.push_back(used ? field.value.value(x...) : std::string());
      if (used && field.required.value_or(x..., false) && values.back().empty()) {
        this->error_trigger_.trigger(std::string(field.field));
        return;
      }
    }
    const bool fresh = replace.empty() || replace != record;
    if (!replace.empty() && replace != record)
      this->parent_->remove_record(name, list, replace);
    for (size_t i = 0; i < this->fields_.size(); i++) {
      Field &field = this->fields_[i];
      if (!field.used.value_or(x..., true))
        continue;
      if (values[i].empty() && (fresh || field.keep))
        continue;
      if (!this->parent_->set_record(name, list, record, field.field, values[i])) {
        this->error_trigger_.trigger(std::string(this->parent_->last_error()));
        return;
      }
    }
    this->saved_trigger_.trigger();
  }

 protected:
  struct Field {
    const char *field;
    TemplatableValue<std::string, Ts...> value;
    TemplatableValue<bool, Ts...> used;
    bool keep;
    TemplatableValue<bool, Ts...> required;
  };
  std::vector<Field> fields_;
  Trigger<> saved_trigger_;
  Trigger<std::string> error_trigger_;
};

template<typename... Ts> class RecordRemoveAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(std::string, list)
  TEMPLATABLE_VALUE(std::string, record)
  Trigger<std::string> *get_error_trigger() { return &this->error_trigger_; }

  void play(const Ts &...x) override {
    const std::string record = this->record_.value(x...);
    if (this->parent_ == nullptr || record.empty())
      return;
    if (!this->parent_->remove_record(this->name_.value(x...), this->list_.value(x...), record))
      this->error_trigger_.trigger(std::string(this->parent_->last_error()));
  }

 protected:
  Trigger<std::string> error_trigger_;
};

template<typename... Ts> class PackageReadAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  Trigger<bool, bool, bool> *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    bool installed = false;
    bool enabled = false;
    bool running = false;
    if (this->parent_ != nullptr) {
      const std::string name = this->name_.value(x...);
      this->parent_->for_each([&](const Package &p) {
        if (name != p.name)
          return;
        installed = true;
        enabled = p.enabled != 0;
        running = p.module.ok();
      });
    }
    this->read_trigger_.trigger(installed, enabled, running);
  }

 protected:
  Trigger<bool, bool, bool> read_trigger_;
};

template<typename... Ts> class WatchAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  Trigger<> *get_change_trigger() { return &this->change_trigger_; }
  Trigger<> *get_install_end_trigger() { return &this->install_end_trigger_; }
  Trigger<int> *get_progress_trigger() { return &this->progress_trigger_; }
  void set_change(bool change) { this->change_ = change; }
  void set_install_end(bool install_end) { this->install_end_ = install_end; }
  void set_progress(bool progress) { this->progress_ = progress; }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr || this->watching_)
      return;
    this->watching_ = true;
    if (this->change_)
      this->parent_->add_on_change_callback([this]() { this->change_trigger_.trigger(); });
    if (this->install_end_)
      this->parent_->add_on_install_end_callback([this]() { this->install_end_trigger_.trigger(); });
#ifdef USE_PACKAGE_MANAGER_HTTP
    if (this->progress_)
      this->parent_->add_on_progress_callback([this](int percent) { this->progress_trigger_.trigger(percent); });
#endif
  }

 protected:
  bool watching_{false};
  bool change_{false};
  bool install_end_{false};
  bool progress_{false};
  Trigger<> change_trigger_;
  Trigger<> install_end_trigger_;
  Trigger<int> progress_trigger_;
};

template<typename... Ts> class InstalledCondition : public Condition<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  bool check(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return false;
    const std::string name = this->name_.value(x...);
    bool found = false;
    this->parent_->for_each([&](const Package &p) {
      if (name == p.name)
        found = true;
    });
    return found;
  }
};

template<typename... Ts> class CallCondition : public Condition<Ts...> {
 public:
  explicit CallCondition(const char *name) : name_(name) {}
  TEMPLATABLE_VALUE(std::string, text)
  TEMPLATABLE_VALUE(int, number)
  bool check(const Ts &...x) override {
    return call(this->name_, this->text_.value_or(x..., ""), this->number_.value_or(x..., 0));
  }

 protected:
  const char *name_;
};

#ifdef USE_JSON
inline std::string option_current(JsonObject root, const char *path);

template<typename... Ts> class ValueUsersAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  static constexpr size_t NAMES_CAP = 16 * 256;
  TEMPLATABLE_VALUE(std::string, value)
  void add_records(const char *name, const char *list, const char *field, const char *(*prefix)()) {
    this->records_.push_back(RecordSource{name, list, field, prefix});
  }
  void add_option(const char *name, const char *path, const char *text) {
    this->options_.push_back(OptionSource{name, path, text});
  }
  Trigger<std::string> *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    std::string users;
    const std::string value = this->value_.value(x...);
    if (this->parent_ != nullptr && !value.empty()) {
      RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
      char *text = chars.allocate(NAMES_CAP);
      for (const RecordSource &source : this->records_) {
        if (text == nullptr || this->parent_->record_names(source.name, source.list, text, NAMES_CAP) <= 0)
          continue;
        for (char *at = text; *at != '\0';) {
          char *comma = std::strchr(at, ',');
          if (comma != nullptr)
            *comma = '\0';
          if (*at != '\0' && record_field_value(this->parent_, source.name, source.list, at, source.field) == value) {
            if (!users.empty())
              users += ", ";
            users += source.prefix();
            users += at;
          }
          if (comma == nullptr)
            break;
          at = comma + 1;
        }
      }
      if (text != nullptr)
        chars.deallocate(text, NAMES_CAP);
      for (const OptionSource &source : this->options_) {
        json::JsonBuilder doc;
        JsonObject root = doc.root();
        this->parent_->dump_options(source.name, root);
        if (option_current(root, source.path) != value)
          continue;
        if (!users.empty())
          users += ", ";
        users += source.text;
      }
    }
    this->read_trigger_.trigger(users);
  }

 protected:
  struct RecordSource {
    const char *name;
    const char *list;
    const char *field;
    const char *(*prefix)();
  };
  struct OptionSource {
    const char *name;
    const char *path;
    const char *text;
  };
  std::vector<RecordSource> records_;
  std::vector<OptionSource> options_;
  Trigger<std::string> read_trigger_;
};

inline std::string option_current(JsonObject root, const char *path) {
  JsonArray options = root["options"].as<JsonArray>();
  for (JsonObject o : options) {
    if (std::strcmp(o["path"] | "", path) != 0)
      continue;
    const char *set = o["set"] | "";
    return set[0] != '\0' ? std::string(set) : std::string(o["value"] | "");
  }
  return std::string();
}

template<typename... Ts> class OptionsReadAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  void set_paths(std::vector<const char *> paths) { this->paths_ = std::move(paths); }
  Trigger<std::vector<std::string>> *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    std::vector<std::string> values(this->paths_.size());
    if (this->parent_ != nullptr) {
      json::JsonBuilder doc;
      JsonObject root = doc.root();
      this->parent_->dump_options(this->name_.value(x...), root);
      for (size_t i = 0; i < this->paths_.size(); i++)
        values[i] = option_current(root, this->paths_[i]);
    }
    this->read_trigger_.trigger(values);
  }

 protected:
  std::vector<const char *> paths_;
  Trigger<std::vector<std::string>> read_trigger_;
};

template<typename... Ts> class OptionIsCondition : public Condition<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(std::string, path)
  TEMPLATABLE_VALUE(std::string, value)
  bool check(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return false;
    const std::string current = option_current(this->parent_->options_dump(this->name_.value(x...)),
                                               this->path_.value(x...).c_str());
    const std::string wanted = this->value_.value(x...);
    if (wanted == "true")
      return current == "true" || current == "1" || current == "on";
    if (wanted == "false")
      return !(current == "true" || current == "1" || current == "on");
    return current == wanted;
  }
};

template<typename... Ts> class OptionsSaveAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  void add_option(const char *path, TemplatableValue<std::string, Ts...> value) {
    this->options_.push_back(Option{path, std::move(value)});
  }
  Trigger<> *get_saved_trigger() { return &this->saved_trigger_; }
  Trigger<std::string> *get_error_trigger() { return &this->error_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr) {
      this->error_trigger_.trigger(std::string("no package manager"));
      return;
    }
    const std::string name = this->name_.value(x...);
    std::vector<std::string> values;
    values.reserve(this->options_.size());
    for (Option &option : this->options_)
      values.push_back(option.value.value(x...));
    std::vector<std::string> current(this->options_.size());
    {
      json::JsonBuilder doc;
      JsonObject root = doc.root();
      this->parent_->dump_options(name, root);
      for (size_t i = 0; i < this->options_.size(); i++)
        current[i] = option_current(root, this->options_[i].path);
    }
    for (size_t i = 0; i < this->options_.size(); i++) {
      if (values[i] == current[i])
        continue;
      if (!this->parent_->set_option(name, this->options_[i].path, values[i])) {
        this->error_trigger_.trigger(std::string(this->parent_->last_error()));
        return;
      }
    }
    this->saved_trigger_.trigger();
  }

 protected:
  struct Option {
    const char *path;
    TemplatableValue<std::string, Ts...> value;
  };
  std::vector<Option> options_;
  Trigger<> saved_trigger_;
  Trigger<std::string> error_trigger_;
};

inline std::string option_pretty(std::string text) {
  for (char &c : text)
    c = c == '_' ? ' ' : c;
  if (!text.empty())
    text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
  return text;
}

inline std::string option_value(PackageManager *pm, const std::string &name, JsonObject o) {
  const PackageManager::PendingText *pending = pm->option_pending(name, std::string(o["path"] | ""));
  if (pending != nullptr)
    return std::string(pending->data(), pending->size());
  const char *set = o["set"] | "";
  return set[0] != '\0' ? std::string(set) : std::string(o["value"] | "");
}

inline int option_kind(const std::string &type, bool editable) {
  if (!editable)
    return 4;
  if (type == "bool")
    return 0;
  if (type == "string")
    return 1;
  if (type == "enum" || type == "pin" || type == "ref")
    return 2;
  if (type == "int" || type == "float" || type == "time")
    return 3;
  if (type == "usb_list")
    return 5;
  if (type == "usb_modeswitch")
    return 6;
  return 4;
}

inline std::vector<std::string> option_entries(const std::string &value) {
  std::vector<std::string> entries;
  for (size_t pos = 0; value != "-" && pos < value.size();) {
    const size_t comma = value.find(',', pos);
    entries.push_back(value.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
    pos = comma == std::string::npos ? value.size() : comma + 1;
  }
  return entries;
}

inline std::string option_join(const std::vector<std::string> &entries) {
  std::string joined;
  for (const auto &entry : entries)
    joined += (joined.empty() ? "" : ",") + entry;
  return joined.empty() ? std::string("-") : joined;
}

template<typename F> void option_each(PackageManager *pm, const std::string &name, F &&f) {
  JsonObject root = pm->options_dump(name);
  int index = 0;
  JsonArray options = root["options"].as<JsonArray>();
  for (JsonObject o : options) {
    if (!f(index, o))
      return;
    index++;
  }
}

template<typename... Ts> class OptionSectionsAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(int, offset)
  void set_exclude(std::vector<const char *> exclude) { this->exclude_ = std::move(exclude); }
  void set_include(std::vector<const char *> include) { this->include_ = std::move(include); }
  void add_row(Trigger<std::string> *row) { this->rows_.push_back(row); }
  Trigger<int, int, int> *get_done_trigger() { return &this->done_trigger_; }

  void play(const Ts &...x) override {
    std::vector<std::string> sections;
    if (this->parent_ != nullptr) {
      PackageManager *pm = this->parent_;
      pm->for_each([&](const Package &p) {
        const std::string section = pm->section(p);
        for (const char *excluded : this->exclude_) {
          if (section == excluded)
            return;
        }
        if (!this->include_.empty() &&
            std::none_of(this->include_.begin(), this->include_.end(),
                         [&](const char *included) { return section == included; }))
          return;
        if (std::find(sections.begin(), sections.end(), section) != sections.end())
          return;
        bool any = false;
        option_each(pm, p.name, [&](int, JsonObject) {
          any = true;
          return false;
        });
        if (any)
          sections.push_back(section);
      });
    }
    int offset = std::max(0, this->offset_.value_or(x..., 0));
    if (static_cast<size_t>(offset) >= sections.size())
      offset = 0;
    int shown = 0;
    for (size_t i = offset; i < sections.size() && static_cast<size_t>(shown) < this->rows_.size(); i++)
      this->rows_[shown++]->trigger(sections[i]);
    this->done_trigger_.trigger(static_cast<int>(sections.size()), shown, offset);
  }

 protected:
  std::vector<const char *> exclude_;
  std::vector<const char *> include_;
  std::vector<Trigger<std::string> *> rows_;
  Trigger<int, int, int> done_trigger_;
};

template<typename... Ts> class OptionPackagesAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, section)
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(int, offset)
  TEMPLATABLE_VALUE(bool, install)
  using RowTrigger = Trigger<std::string, std::string, bool, int>;
  void add_row(RowTrigger *row) { this->rows_.push_back(row); }
  Trigger<int, int, int> *get_done_trigger() { return &this->done_trigger_; }

  void play(const Ts &...x) override {
    std::vector<std::string> names;
    std::vector<bool> running;
    const std::string name = this->name_.value_or(x..., "");
    const std::string section = this->section_.value_or(x..., "");
    if (this->parent_ != nullptr) {
      PackageManager *pm = this->parent_;
      pm->for_each([&](const Package &p) {
        if (!name.empty() ? name == p.name : pm->section(p) == section) {
          names.emplace_back(p.name);
          running.push_back(p.module.ok());
        }
      });
    }
    if (!name.empty() && names.empty() && this->install_.value_or(x..., false)) {
      names.push_back(name);
      running.push_back(false);
    }
    const int offset =
        std::max(0, std::min(this->offset_.value_or(x..., 0), static_cast<int>(names.size()) - 1));
    int shown = 0;
    for (size_t i = offset; i < names.size() && static_cast<size_t>(shown) < this->rows_.size(); i++) {
      int count = 0;
      if (this->parent_ != nullptr) {
        option_each(this->parent_, names[i], [&](int, JsonObject) {
          count++;
          return true;
        });
      }
      this->rows_[shown++]->trigger(names[i], option_pretty(names[i]), running[i], count);
    }
    this->done_trigger_.trigger(static_cast<int>(names.size()), shown, offset);
  }

 protected:
  std::vector<RowTrigger *> rows_;
  Trigger<int, int, int> done_trigger_;
};

template<typename... Ts> class OptionRowsAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(bool, expert)
  TEMPLATABLE_VALUE(int, page)
  using RowTrigger = Trigger<int, int, std::string, bool, std::string, bool, std::string, bool, std::string,
                             std::string, bool, std::string, int>;
  void add_row(RowTrigger *row) { this->rows_.push_back(row); }
  using DoneTrigger = Trigger<int, int, int, int, int, std::string, int, int, int>;
  DoneTrigger *get_done_trigger() { return &this->done_trigger_; }

  void play(const Ts &...x) override {
    int listed = 0;
    int shown = 0;
    int changed = 0;
    int count = 0;
    int pages = 0;
    int list_index = -1;
    int list_kind = 0;
    if (this->parent_ == nullptr || this->rows_.empty()) {
      this->done_trigger_.trigger(0, 0, 0, 0, 0, std::string(), 0, -1, 0);
      return;
    }
    PackageManager *pm = this->parent_;
    const std::string name = this->name_.value(x...);
    const bool expert = this->expert_.value_or(x..., true);
    const int page = std::max(0, std::min(this->page_.value_or(x..., 0), this->pages_of_(pm, name, expert) - 1));
    int in_page = 0;
    bool break_next = false;
    std::string block_shown = "\x01";
    option_each(pm, name, [&](int index, JsonObject o) {
      count++;
      const std::string path = o["path"] | "";
      const std::string type = o["type"] | "";
      const bool editable = o["editable"] | false;
      if (pm->option_pending(name, path) != nullptr)
        changed++;
      if (!expert && !(editable && (o["basic"] | false)))
        return true;
      if (listed == 0 || in_page >= static_cast<int>(this->rows_.size()) || break_next) {
        pages++;
        in_page = 0;
        block_shown = "\x01";
      }
      listed++;
      const int kind = option_kind(type, editable);
      break_next = kind == 5 || kind == 6;
      const int at = in_page++;
      if (pages - 1 != page)
        return true;
      if (kind == 5 || kind == 6) {
        list_index = index;
        list_kind = kind;
      }
      size_t start = path.find('.');
      start = start == std::string::npos ? 0 : path.find('.', start + 1);
      start = start == std::string::npos ? 0 : start + 1;
      const size_t last = path.rfind('.');
      const std::string block = last != std::string::npos && last > start ? path.substr(start, last - start) : "";
      const bool block_new = block != block_shown;
      block_shown = block;
      const std::string title = option_pretty(last == std::string::npos ? path : path.substr(last + 1));
      const std::string value = option_value(pm, name, o);
      std::string text = value;
      if (kind == 3 && type == "time") {
        char seconds[24];
        snprintf(seconds, sizeof(seconds), "%g s", std::strtod(value.c_str(), nullptr) / 1000.0);
        text = seconds;
      }
      std::string choices;
      int selected = 0;
      if (kind == 2) {
        int i = 0;
        bool found = false;
        JsonArray allowed = o["allowed"].as<JsonArray>();
        for (JsonVariant v : allowed) {
          const std::string item = v.as<std::string>();
          if (item == value) {
            selected = i;
            found = true;
          }
          choices += (i++ == 0 ? "" : "\n") + item;
        }
        // The list can lack the GPIO in use
        if (type == "pin" && !found && !value.empty() && value != "?")
          choices = value + (i == 0 ? "" : "\n") + choices;
      }
      this->rows_[at]->trigger(index, kind, title, title == "Enabled", path.substr(start), editable,
                               option_pretty(block), block_new, value, text,
                               pm->option_pending(name, path) != nullptr, choices, selected);
      shown++;
      return true;
    });
    this->done_trigger_.trigger(listed, shown, changed, count, pages, std::string(pm->last_error()), page, list_index,
                                list_kind);
  }

 protected:
  int pages_of_(PackageManager *pm, const std::string &name, bool expert) {
    int pages = 0;
    int in_page = 0;
    int listed = 0;
    bool break_next = false;
    option_each(pm, name, [&](int, JsonObject o) {
      const bool editable = o["editable"] | false;
      if (!expert && !(editable && (o["basic"] | false)))
        return true;
      if (listed == 0 || in_page >= static_cast<int>(this->rows_.size()) || break_next) {
        pages++;
        in_page = 0;
      }
      listed++;
      const int kind = option_kind(std::string(o["type"] | ""), editable);
      break_next = kind == 5 || kind == 6;
      in_page++;
      return true;
    });
    return pages;
  }

  std::vector<RowTrigger *> rows_;
  DoneTrigger done_trigger_;
};

template<typename... Ts> class OptionChangeAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(std::string, value)
  TEMPLATABLE_VALUE(int, step)
  void set_toggle(bool toggle) { this->toggle_ = toggle; }
  Trigger<> *get_changed_trigger() { return &this->changed_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    PackageManager *pm = this->parent_;
    const std::string name = this->name_.value(x...);
    const int wanted = this->index_.value(x...);
    bool done = false;
    option_each(pm, name, [&](int index, JsonObject o) {
      if (index != wanted)
        return true;
      const std::string path = o["path"] | "";
      const std::string type = o["type"] | "";
      const std::string value = option_value(pm, name, o);
      std::string next;
      if (this->toggle_) {
        next = value == "true" ? "false" : "true";
      } else if (this->value_.has_value()) {
        next = this->value_.value(x...);
      } else if (this->step_.has_value()) {
        const int dir = this->step_.value(x...) >= 0 ? 1 : -1;
        double number = std::strtod(value.c_str(), nullptr);
        double low = -1e18;
        double high = 1e18;
        JsonArray allowed = o["allowed"];
        if (allowed.size() > 0) {
          const std::string range = allowed[0] | "";
          const size_t dots = range.find("..");
          if (dots != std::string::npos) {
            if (dots > 0)
              low = std::strtod(range.substr(0, dots).c_str(), nullptr);
            if (dots + 2 < range.size())
              high = std::strtod(range.substr(dots + 2).c_str(), nullptr);
          }
        }
        char text[32];
        if (type == "time") {
          number = std::max(0.0, number + dir * 1000.0);
          snprintf(text, sizeof(text), "%.0fms", number);
        } else if (type == "float") {
          number = std::min(high, std::max(low, number + dir * 0.1));
          snprintf(text, sizeof(text), "%.2f", number);
        } else {
          number = std::min(high, std::max(low, number + dir));
          snprintf(text, sizeof(text), "%.0f", number);
        }
        next = text;
      } else {
        return false;
      }
      pm->option_pending_set(name, path, next);
      done = true;
      return false;
    });
    if (done)
      this->changed_trigger_.trigger();
  }

 protected:
  bool toggle_{false};
  Trigger<> changed_trigger_;
};

template<typename... Ts> class OptionEntriesAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, offset)
  using RowTrigger = Trigger<int, std::string, int, int, bool, std::string>;
  void add_row(RowTrigger *row) { this->rows_.push_back(row); }
  Trigger<int, int, int> *get_done_trigger() { return &this->done_trigger_; }

  void play(const Ts &...x) override {
    int total = 0;
    int shown = 0;
    int offset = std::max(0, this->offset_.value_or(x..., 0));
    if (this->parent_ != nullptr && this->index_.value(x...) >= 0) {
      PackageManager *pm = this->parent_;
      const std::string name = this->name_.value(x...);
      const int wanted = this->index_.value(x...);
      this->run_(pm, name, wanted, offset, total, shown);
      const int per = std::max(1, static_cast<int>(this->rows_.size()));
      const int last = total > 0 ? ((total - 1) / per) * per : 0;
      if (offset > last) {
        offset = last;
        this->run_(pm, name, wanted, offset, total, shown);
      }
    }
    this->done_trigger_.trigger(total, shown, offset);
  }

 protected:
  void run_(PackageManager *pm, const std::string &name, int wanted, int offset, int &total, int &shown) {
    total = 0;
    shown = 0;
    {
      option_each(pm, name, [&](int index, JsonObject o) {
        if (index != wanted)
          return true;
        const bool modeswitch = std::string(o["type"] | "") == "usb_modeswitch";
        const std::vector<std::string> entries = option_entries(option_value(pm, name, o));
        for (size_t e = 0; e < entries.size(); e++) {
          const std::string &entry = entries[e];
          std::string device;
          int kind = 0;
          int number = 0;
          bool need = false;
          std::string detail;
          if (modeswitch) {
            if (entry.size() < 12 || entry[4] != ':' || entry[9] != ':' || entry[11] != ':')
              continue;
            device = "VID " + entry.substr(0, 4) + "  /  PID " + entry.substr(5, 4);
            if (entry[10] == 'b') {
              const std::string messages = entry.size() > 14 ? entry.substr(14) : "";
              kind = 2;
              number = messages.empty() ? 0 : 1 + static_cast<int>(std::count(messages.begin(), messages.end(), '/'));
              need = entry.size() > 12 && entry[12] == '1';
            } else {
              kind = 3;
              detail = entry.substr(12);
            }
          } else {
            const size_t a = entry.find(':');
            if (a == std::string::npos)
              continue;
            const size_t b = entry.find(':', a + 1);
            device = "VID " + entry.substr(0, a) + "  /  PID " +
                     entry.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
            number = b == std::string::npos ? 0 : atoi(entry.c_str() + b + 1);
            kind = number == 0 ? 0 : 1;
          }
          if (total >= offset && static_cast<size_t>(shown) < this->rows_.size())
            this->rows_[shown++]->trigger(static_cast<int>(e), device, kind, number, need, detail);
          total++;
        }
        return false;
      });
    }
  }

  std::vector<RowTrigger *> rows_;
  Trigger<int, int, int> done_trigger_;
};

template<typename... Ts> class OptionEntryRemoveAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, entry)
  Trigger<> *get_changed_trigger() { return &this->changed_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    PackageManager *pm = this->parent_;
    const std::string name = this->name_.value(x...);
    const int wanted = this->index_.value(x...);
    const int entry = this->entry_.value(x...);
    bool done = false;
    option_each(pm, name, [&](int index, JsonObject o) {
      if (index != wanted)
        return true;
      std::vector<std::string> entries = option_entries(option_value(pm, name, o));
      if (entry >= 0 && static_cast<size_t>(entry) < entries.size()) {
        entries.erase(entries.begin() + entry);
        pm->option_pending_set(name, std::string(o["path"] | ""), option_join(entries));
        done = true;
      }
      return false;
    });
    if (done)
      this->changed_trigger_.trigger();
  }

 protected:
  Trigger<> changed_trigger_;
};

template<typename... Ts> class OptionEntryAddAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(std::string, vid)
  TEMPLATABLE_VALUE(std::string, pid)
  TEMPLATABLE_VALUE(std::string, interface)
  TEMPLATABLE_VALUE(int, kind)
  TEMPLATABLE_VALUE(std::string, message_1)
  TEMPLATABLE_VALUE(std::string, message_2)
  TEMPLATABLE_VALUE(std::string, message_3)
  TEMPLATABLE_VALUE(bool, need_response)
  TEMPLATABLE_VALUE(int, method)
  TEMPLATABLE_VALUE(std::string, request_type)
  TEMPLATABLE_VALUE(std::string, request)
  TEMPLATABLE_VALUE(std::string, request_value)
  TEMPLATABLE_VALUE(std::string, request_index)
  TEMPLATABLE_VALUE(std::string, data)
  Trigger<> *get_added_trigger() { return &this->added_trigger_; }
  Trigger<> *get_invalid_trigger() { return &this->invalid_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    PackageManager *pm = this->parent_;
    const std::string name = this->name_.value(x...);
    const int wanted = this->index_.value(x...);
    auto upper = [](std::string text) {
      for (char &c : text)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
      return text;
    };
    auto hex = [](const std::string &text, unsigned long max, unsigned long &out) {
      char *end = nullptr;
      out = strtoul(text.c_str(), &end, 16);
      return !text.empty() && *end == '\0' && out <= max;
    };
    auto bytes = [](const std::string &text) {
      if (text.size() % 2 != 0)
        return false;
      for (char c : text) {
        if (!std::isxdigit(static_cast<unsigned char>(c)))
          return false;
      }
      return true;
    };
    std::string path;
    std::string type;
    std::vector<std::string> entries;
    option_each(pm, name, [&](int index, JsonObject o) {
      if (index != wanted)
        return true;
      path = o["path"] | "";
      type = o["type"] | "";
      entries = option_entries(option_value(pm, name, o));
      return false;
    });
    if (path.empty()) {
      this->invalid_trigger_.trigger();
      return;
    }
    const std::string vid_text = upper(this->vid_.value_or(x..., ""));
    const std::string pid_text = upper(this->pid_.value_or(x..., ""));
    if (type == "usb_modeswitch") {
      unsigned long vid = 0, pid = 0;
      if (!hex(vid_text, 0xFFFF, vid) || !hex(pid_text, 0xFFFF, pid) || vid == 0 || pid == 0) {
        this->invalid_trigger_.trigger();
        return;
      }
      char head[12];
      snprintf(head, sizeof(head), "%04lX:%04lX", vid, pid);
      std::string entry = head;
      const int kind = this->kind_.value_or(x..., 0);
      if (kind == 0) {
        std::string messages;
        for (const std::string &raw : {this->message_1_.value_or(x..., ""), this->message_2_.value_or(x..., ""),
                                       this->message_3_.value_or(x..., "")}) {
          const std::string message = upper(raw);
          if (message.empty())
            continue;
          if (!bytes(message)) {
            this->invalid_trigger_.trigger();
            return;
          }
          messages += (messages.empty() ? "" : "/") + message;
        }
        if (messages.empty()) {
          this->invalid_trigger_.trigger();
          return;
        }
        entry += std::string(":b:") + (this->need_response_.value_or(x..., false) ? "1" : "0") + ":" + messages;
      } else if (kind == 1) {
        static const char *const METHODS[] = {":c:21:09:037F:0000:7F130000", ":c:40:00:0000:0000:",
                                              ":c:21:09:0301:0000:010500000000000000"};
        const int method = this->method_.value_or(x..., 0);
        if (method < 0 || method > 2) {
          this->invalid_trigger_.trigger();
          return;
        }
        entry += METHODS[method];
      } else {
        const std::string rt_text = upper(this->request_type_.value_or(x..., ""));
        const std::string rq_text = upper(this->request_.value_or(x..., ""));
        const std::string wv_text = upper(this->request_value_.value_or(x..., ""));
        const std::string wi_text = upper(this->request_index_.value_or(x..., ""));
        const std::string data = upper(this->data_.value_or(x..., ""));
        unsigned long rt = 0, rq = 0, wv = 0, wi = 0;
        if (!hex(rt_text, 0xFF, rt) || !hex(rq_text, 0xFF, rq) || !hex(wv_text.empty() ? "0" : wv_text, 0xFFFF, wv) ||
            !hex(wi_text.empty() ? "0" : wi_text, 0xFFFF, wi) || !bytes(data)) {
          this->invalid_trigger_.trigger();
          return;
        }
        char control[32];
        snprintf(control, sizeof(control), ":c:%02lX:%02lX:%04lX:%04lX:", rt, rq, wv, wi);
        entry += control + data;
      }
      entries.push_back(entry);
    } else {
      const std::string n_text = this->interface_.value_or(x..., "");
      char *end = nullptr;
      const unsigned long vid = strtoul(vid_text.c_str(), &end, 16);
      const bool vid_ok = !vid_text.empty() && *end == '\0' && vid > 0 && vid <= 0xFFFF;
      const unsigned long pid = strtoul(pid_text.c_str(), &end, 16);
      const bool pid_ok = !pid_text.empty() && *end == '\0' && pid > 0 && pid <= 0xFFFF;
      const long n = n_text.empty() ? 0 : strtol(n_text.c_str(), &end, 10);
      const bool n_ok = n_text.empty() || (*end == '\0' && n >= 0 && n <= 32);
      if (!vid_ok || !pid_ok || !n_ok) {
        this->invalid_trigger_.trigger();
        return;
      }
      char text[24];
      snprintf(text, sizeof(text), "%04lX:%04lX:%ld", vid, pid, n);
      entries.push_back(text);
    }
    pm->option_pending_set(name, path, option_join(entries));
    this->added_trigger_.trigger();
  }

 protected:
  Trigger<> added_trigger_;
  Trigger<> invalid_trigger_;
};

template<typename... Ts> class OptionsApplyAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  void set_enable(bool enable) { this->enable_ = enable; }
  Trigger<> *get_done_trigger() { return &this->done_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    PackageManager *pm = this->parent_;
    const std::string name = this->name_.value(x...);
    std::vector<std::pair<std::string, std::string>> changes;
    option_each(pm, name, [&](int, JsonObject o) {
      const std::string path = o["path"] | "";
      const PackageManager::PendingText *pending = pm->option_pending(name, path);
      if (pending != nullptr)
        changes.emplace_back(path, std::string(pending->data(), pending->size()));
      return true;
    });
    pm->option_pending_drop(name);
    for (const auto &change : changes)
      pm->set_option(name, change.first, change.second);
    if (this->enable_)
      pm->set_enabled(name, true);
    this->done_trigger_.trigger();
  }

 protected:
  bool enable_{false};
  Trigger<> done_trigger_;
};

template<typename... Ts> class OptionsResetAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  void set_defaults(bool defaults) { this->defaults_ = defaults; }
  Trigger<> *get_done_trigger() { return &this->done_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    PackageManager *pm = this->parent_;
    const std::string name = this->name_.value_or(x..., "");
    std::vector<std::pair<std::string, std::string>> changes;
    if (this->defaults_ && !name.empty()) {
      option_each(pm, name, [&](int, JsonObject o) {
        const char *set = o["set"] | "";
        if (set[0] != '\0')
          changes.emplace_back(std::string(o["path"] | ""), std::string(o["value"] | ""));
        return true;
      });
    }
    pm->option_pending_drop(name);
    for (const auto &change : changes)
      pm->set_option(name, change.first, change.second);
    this->done_trigger_.trigger();
  }

 protected:
  bool defaults_{false};
  Trigger<> done_trigger_;
};

template<typename... Ts> class OptionsChangedAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(std::string, section)
  Trigger<> *get_changed_trigger() { return &this->changed_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    PackageManager *pm = this->parent_;
    const std::string name = this->name_.value_or(x..., "");
    const std::string section = this->section_.value_or(x..., "");
    uint32_t sig = 2166136261UL;
    auto mix = [&sig](const std::string &text) { sig = (sig ^ fnv1_hash(text)) * 16777619UL; };
    if (!section.empty()) {
      pm->for_each([&](const Package &p) {
        if (pm->section(p) == section)
          mix(std::string(p.name) + (p.module.ok() ? "\t1" : "\t0"));
      });
    }
    if (!name.empty()) {
      option_each(pm, name, [&](int, JsonObject o) {
        const std::string path = o["path"] | "";
        mix(path + "\t" + option_value(pm, name, o) + (pm->option_pending(name, path) != nullptr ? "\t1" : "\t0"));
        return true;
      });
    }
    if (this->known_ && sig == this->sig_)
      return;
    this->known_ = true;
    this->sig_ = sig;
    this->changed_trigger_.trigger();
  }

 protected:
  uint32_t sig_{0};
  bool known_{false};
  Trigger<> changed_trigger_;
};

inline std::string store_size_text(uint32_t bytes) {
  char text[24];
  snprintf(text, sizeof(text), bytes >= 1024u * 1024u * 1024u ? "%.1f GB" : "%.1f MB",
           bytes >= 1024u * 1024u * 1024u ? bytes / 1073741824.0 : bytes / 1048576.0);
  return text;
}

template<typename... Ts> class StoresAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(int, store)
  using RowTrigger = Trigger<int, std::string, bool, bool, int, std::string, int>;
  void add_row(RowTrigger *row) { this->rows_.push_back(row); }
  Trigger<int, int> *get_done_trigger() { return &this->done_trigger_; }

  void play(const Ts &...x) override {
    int total = 0;
    int shown = 0;
    if (this->parent_ != nullptr) {
      const int only = this->store_.value_or(x..., -1);
      json::JsonBuilder doc;
      JsonObject root = doc.root();
      this->parent_->dump_installed(root);
      JsonArray stores = root["stores"].as<JsonArray>();
      for (JsonObject s : stores) {
        const int store = s["store"] | 0;
        if (only >= 0 && store != only)
          continue;
        total++;
        if (static_cast<size_t>(shown) >= this->rows_.size())
          continue;
        const bool available = s["available"] | false;
        const unsigned count = s["packages"] | 0u;
        const std::string packages = std::to_string(count) + (count == 1 ? " package" : " packages");
        const std::string space = store_size_text(s["used"] | 0u) + " of " + store_size_text(s["size"] | 0u);
        std::string info;
        if (store == 0) {
          info = "packages partition  -  " + space + "  -  " + packages;
        } else if (available) {
          info = "package disk  -  " + space + "  -  " + packages;
        } else {
          info = "not available (medium removed)  -  its " + packages + (count == 1 ? " is" : " are") + " not started";
        }
        this->rows_[shown++]->trigger(store, store == 0 ? std::string("Internal") : std::string(s["path"] | ""),
                                      available, s["default"] | false, static_cast<int>(count), info,
                                      store == 0 ? 0 : available ? 1 : 2);
      }
    }
    this->done_trigger_.trigger(total, shown);
  }

 protected:
  std::vector<RowTrigger *> rows_;
  Trigger<int, int> done_trigger_;
};

template<typename... Ts> class DownloadReadAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  Trigger<bool, bool, std::string, bool, std::string> *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const char *folder = this->parent_->download_folder();
    this->read_trigger_.trigger(this->parent_->download_override(), this->parent_->download_keep(),
                                std::string(folder != nullptr ? folder : ""), this->parent_->auto_restore(),
                                std::string(this->parent_->last_error()));
  }

 protected:
  Trigger<bool, bool, std::string, bool, std::string> read_trigger_;
};

template<typename... Ts> class StoreDefaultAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(int, store)
  void play(const Ts &...x) override {
    const int store = this->store_.value(x...);
    if (this->parent_ != nullptr && store >= 0 && store <= static_cast<int>(DISK_MAX))
      this->parent_->set_default_store(static_cast<uint8_t>(store));
  }
};

template<typename... Ts> class StoreForgetAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(int, store)
  void play(const Ts &...x) override {
    const int store = this->store_.value(x...);
    if (this->parent_ != nullptr && store > 0 && store <= static_cast<int>(DISK_MAX))
      this->parent_->disk_forget(this->parent_->store_path(static_cast<uint8_t>(store)));
  }
};

template<typename... Ts> class DownloadSetAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(bool, folder)
  TEMPLATABLE_VALUE(bool, keep)
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    this->parent_->set_download_override(this->folder_.value_or(x..., this->parent_->download_override()),
                                         this->keep_.value_or(x..., this->parent_->download_keep()));
  }
};

template<typename... Ts> class AutoRestoreSetAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(bool, enabled)
  void play(const Ts &...x) override {
    if (this->parent_ != nullptr)
      this->parent_->set_auto_restore(this->enabled_.value(x...));
  }
};

template<typename... Ts> class DiskPlacesAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, folder)
  Trigger<std::string, int, int> *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const char *folder = this->parent_->download_folder();
    this->wanted_ = this->folder_.value_or(x..., std::string(folder != nullptr ? folder : ""));
    if (this->busy_) {
      this->again_ = true;
      return;
    }
    this->start_();
  }

 protected:
  void start_() {
    this->again_ = false;
    this->next_ = 0;
    this->todo_.clear();
    this->found_.clear();
    if (storage::global_storage_registry == nullptr || storage::global_storage_worker == nullptr) {
      this->finish_();
      return;
    }
    this->busy_ = true;
    storage::global_storage_registry->for_each_path_based(
        [](storage::PathStorage *s, void *ctx) {
          static_cast<std::vector<storage::PathStorage *> *>(ctx)->push_back(s);
        },
        &this->todo_);
    this->step_();
  }

  void step_() {
    if (this->again_) {
      this->start_();
      return;
    }
    if (this->next_ >= this->todo_.size()) {
      this->finish_();
      return;
    }
    storage::PathStorage *target = this->todo_[this->next_];
    if (!storage::global_storage_registry->is_registered(target)) {
      this->next_++;
      this->step_();
      return;
    }
    this->info_ = storage::StorageInfo{};
    const storage::StorageError submitted =
        storage::global_storage_worker->async_get_info(target, &this->info_, [this, target](storage::StorageError err) {
          this->next_++;
          if (this->info_.is_mounted && storage::global_storage_registry->is_registered(target)) {
            const std::string root = target->get_mount_path();
            std::string text = root.size() > 1 ? root.substr(1) : root;
            if (err == storage::StorageError::STORAGE_ERROR_OK &&
                (this->info_.total_bytes != 0 || this->info_.free_bytes != 0)) {
              char free[24];
              if (this->info_.free_bytes >= (1ULL << 30)) {
                snprintf(free, sizeof(free), "%.1f GB", static_cast<double>(this->info_.free_bytes) / (1ULL << 30));
              } else {
                snprintf(free, sizeof(free), "%.1f MB", static_cast<double>(this->info_.free_bytes) / (1ULL << 20));
              }
              text += std::string("   (") + free + " free)";
            }
            this->found_.push_back(PackageManager::DiskPlace{root, text});
          }
          this->step_();
        });
    if (submitted != storage::StorageError::STORAGE_ERROR_OK) {
      const std::string root = target->get_mount_path();
      this->found_.push_back(PackageManager::DiskPlace{root, root.size() > 1 ? root.substr(1) : root});
      this->next_++;
      this->step_();
    }
  }

  void finish_() {
    this->busy_ = false;
    std::vector<storage::PathStorage *>().swap(this->todo_);
    PackageManager::DiskPlaces &places = this->parent_->disk_places();
    places.clear();
    std::string options;
    int chosen = 0;
    for (auto &place : this->found_) {
      options += (options.empty() ? "" : "\n") + place.text;
      if (this->wanted_ == place.root || this->wanted_.rfind(place.root + "/", 0) == 0)
        chosen = static_cast<int>(places.size());
      places.push_back(std::move(place));
    }
    this->found_.clear();
    this->found_.shrink_to_fit();
    if (options.empty())
      options = "No storage";
    this->read_trigger_.trigger(options, chosen, static_cast<int>(places.size()));
  }

  std::string wanted_;
  std::vector<storage::PathStorage *> todo_;
  PackageManager::DiskPlaces found_{
      RAMAllocator<PackageManager::DiskPlace>(RAMAllocator<PackageManager::DiskPlace>::ALLOC_EXTERNAL)};
  storage::StorageInfo info_{};
  size_t next_{0};
  bool busy_{false};
  bool again_{false};
  Trigger<std::string, int, int> read_trigger_;
};

inline std::string disk_size_text(int size_mb) {
  char text[24];
  snprintf(text, sizeof(text), size_mb >= 1024 ? "%.1f GB" : "%.0f MB",
           size_mb >= 1024 ? size_mb / 1024.0 : static_cast<double>(size_mb));
  return text;
}

template<typename... Ts> class DiskPlanAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(int, storage)
  TEMPLATABLE_VALUE(std::string, file)
  TEMPLATABLE_VALUE(int, size_mb)
  TEMPLATABLE_VALUE(int, step)
  TEMPLATABLE_VALUE(bool, as_default)
  using PlanTrigger = Trigger<int, std::string, std::string, std::string, bool, bool>;
  PlanTrigger *get_plan_trigger() { return &this->plan_trigger_; }
  Trigger<std::string> *get_error_trigger() { return &this->error_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    int size_mb = std::min(4095, std::max(1, this->size_mb_.value_or(x..., 256)));
    const int step = this->step_.value_or(x..., 0);
    if (step < 0)
      size_mb = std::max(1, size_mb / 2);
    else if (step > 0)
      size_mb = std::min(4095, size_mb * 2);
    this->size_mb_wanted_ = size_mb;
    this->index_wanted_ = this->storage_.value_or(x..., 0);
    this->file_wanted_ = this->file_.value_or(x..., "");
    this->default_wanted_ = this->as_default_.value_or(x..., false);
    if (this->busy_) {
      this->again_ = true;
      return;
    }
    this->read_();
  }

 protected:
  void read_() {
    this->again_ = false;
    PackageManager::DiskPlaces &places = this->parent_->disk_places();
    const int index = this->index_wanted_;
    const bool mounted = index >= 0 && static_cast<size_t>(index) < places.size();
    const std::string root = mounted ? places[index].root : std::string();
    storage::PathStorage *target = nullptr;
    const char *rel = nullptr;
    if (mounted && storage::global_storage_registry != nullptr && storage::global_storage_worker != nullptr)
      target = storage::global_storage_registry->resolve_path(root.c_str(), &rel);
    if (target == nullptr) {
      this->report_(root, mounted, 0);
      return;
    }
    this->busy_ = true;
    this->info_ = storage::StorageInfo{};
    const storage::StorageError submitted = storage::global_storage_worker->async_get_info(
        target, &this->info_, [this, root](storage::StorageError err) {
          this->busy_ = false;
          if (this->again_) {
            this->read_();
            return;
          }
          this->report_(root, true, err == storage::StorageError::STORAGE_ERROR_OK ? this->info_.free_bytes : 0);
        });
    if (submitted != storage::StorageError::STORAGE_ERROR_OK) {
      this->busy_ = false;
      this->report_(root, mounted, 0);
    }
  }

  void report_(const std::string &root, bool mounted, uint64_t free_bytes) {
    const int size_mb = this->size_mb_wanted_;
    const std::string &file = this->file_wanted_;
    const bool as_default = this->default_wanted_;
    const std::string size_text = disk_size_text(size_mb);
    char note[64];
    snprintf(note, sizeof(note), "1 MB to 4 GB  -  free on %s: %.1f GB", root.empty() ? "-" : root.c_str(),
             free_bytes / 1073741824.0);
    const std::string summary =
        "Create " + root + "/" + file + ", " + size_text + (as_default ? ", as the default store" : "");
    const bool fits = mounted && static_cast<uint64_t>(size_mb) * 1048576u <= free_bytes;
    this->plan_trigger_.trigger(size_mb, size_text, std::string(note), summary, mounted, fits);
    if (this->parent_->last_error()[0] != '\0')
      this->error_trigger_.trigger(std::string(this->parent_->last_error()));
  }

  storage::StorageInfo info_{};
  std::string file_wanted_;
  int size_mb_wanted_{256};
  int index_wanted_{0};
  bool default_wanted_{false};
  bool busy_{false};
  bool again_{false};
  PlanTrigger plan_trigger_;
  Trigger<std::string> error_trigger_;
};

template<typename... Ts> class DiskCreateAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(int, storage)
  TEMPLATABLE_VALUE(std::string, file)
  TEMPLATABLE_VALUE(int, size_mb)
  TEMPLATABLE_VALUE(bool, as_default)
  Trigger<> *get_created_trigger() { return &this->created_trigger_; }
  Trigger<std::string> *get_error_trigger() { return &this->error_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    PackageManager *pm = this->parent_;
    const int index = this->storage_.value_or(x..., -1);
    PackageManager::DiskPlaces &places = pm->disk_places();
    if (index < 0 || static_cast<size_t>(index) >= places.size())
      return;
    const std::string path = places[index].root + "/" + this->file_.value_or(x..., "");
    const int size_mb = this->size_mb_.value_or(x..., 0);
    if (size_mb < 1 || !pm->disk_create(path, static_cast<uint32_t>(size_mb))) {
      this->error_trigger_.trigger(std::string(pm->last_error()));
      return;
    }
    if (this->as_default_.value_or(x..., false)) {
      for (uint8_t s = 1; s <= DISK_MAX; s++) {
        if (path == pm->store_path(s))
          pm->set_default_store(s);
      }
    }
    this->created_trigger_.trigger();
  }

 protected:
  Trigger<> created_trigger_;
  Trigger<std::string> error_trigger_;
};

inline bool option_step_shown(PackageManager *pm, const std::string &name, bool shown, bool expert) {
  bool found = false;
  option_each(pm, name, [&](int, JsonObject o) {
    if ((o["editable"] | false) && (!shown || expert || (o["basic"] | false))) {
      found = true;
      return false;
    }
    return true;
  });
  return found;
}

inline std::string option_step_title(PackageManager *pm, const std::string &name) {
  std::string title;
  pm->for_each([&](const Package &p) {
    if (title.empty() && name == p.name)
      title = pm->title(p);
  });
  return title.empty() ? name : title;
}

template<typename... Ts> class OptionStepsAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(bool, shown)
  TEMPLATABLE_VALUE(bool, expert)
  Trigger<std::string> *get_error_trigger() { return &this->error_trigger_; }
  Trigger<std::string, std::string> *get_step_trigger() { return &this->step_trigger_; }
  Trigger<> *get_done_trigger() { return &this->done_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    PackageManager *pm = this->parent_;
    bool change = false;
    const std::string held = pm->option_steps_take(change);
    if (held.empty())
      return;
    const bool shown = this->shown_.value_or(x..., false);
    const bool expert = this->expert_.value_or(x..., false);
    if (pm->last_error()[0] != '\0') {
      pm->hold_start("");
      this->chain_clear_();
      if (shown)
        this->error_trigger_.trigger(std::string(pm->last_error()));
      return;
    }
    if (!shown) {
      this->chain_clear_();
      pm->hold_start("");
      if (!change)
        pm->set_enabled(held, true);
      return;
    }
    PackageManager::StepList &steps = pm->option_steps();
    std::string &final_name = pm->option_steps_final();
    steps.clear();
#ifdef USE_PACKAGE_MANAGER_HTTP
    const std::string chain = pm->last_chain();
    for (size_t start = 0; start < chain.size();) {
      const size_t end = std::min(chain.find(',', start), chain.size());
      const std::string name = chain.substr(start, end - start);
      start = end + 1;
      if (name != held && option_step_shown(pm, name, false, expert))
        steps.push_back(name);
    }
#endif
    if (change) {
      final_name.clear();
    } else if (option_step_shown(pm, held, false, expert)) {
      steps.push_back(held);
    } else {
      final_name = held;
    }
    this->chain_clear_();
    std::string first;
    while (!steps.empty()) {
      const std::string next = steps.front();
      steps.erase(steps.begin());
      if (option_step_shown(pm, next, true, expert)) {
        first = next;
        break;
      }
      pm->set_enabled(next, true);
    }
    if (first.empty()) {
      final_name.clear();
      steps.clear();
      steps.shrink_to_fit();
      if (!change)
        pm->set_enabled(held, true);
      this->done_trigger_.trigger();
      return;
    }
    this->step_trigger_.trigger(first, option_step_title(pm, first));
  }

 protected:
  void chain_clear_() {
#ifdef USE_PACKAGE_MANAGER_HTTP
    this->parent_->clear_chain();
#endif
  }

  Trigger<std::string> error_trigger_;
  Trigger<std::string, std::string> step_trigger_;
  Trigger<> done_trigger_;
};

template<typename... Ts> class OptionStepNextAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(bool, apply)
  TEMPLATABLE_VALUE(bool, expert)
  Trigger<std::string, std::string> *get_step_trigger() { return &this->step_trigger_; }
  Trigger<> *get_done_trigger() { return &this->done_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    PackageManager *pm = this->parent_;
    const bool apply = this->apply_.value_or(x..., false);
    const bool expert = this->expert_.value_or(x..., false);
    PackageManager::StepList &steps = pm->option_steps();
    std::string &final_name = pm->option_steps_final();
    while (apply && !steps.empty()) {
      const std::string next = steps.front();
      steps.erase(steps.begin());
      if (!option_step_shown(pm, next, true, expert)) {
        pm->set_enabled(next, true);
        continue;
      }
      this->step_trigger_.trigger(next, option_step_title(pm, next));
      return;
    }
    steps.clear();
    steps.shrink_to_fit();
    const std::string last = final_name;
    final_name.clear();
    if (apply && !last.empty())
      pm->set_enabled(last, true);
    this->done_trigger_.trigger();
  }

 protected:
  Trigger<std::string, std::string> step_trigger_;
  Trigger<> done_trigger_;
};
#endif

}

#endif
