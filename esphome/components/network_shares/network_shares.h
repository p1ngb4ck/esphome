#pragma once

#include "esphome/core/defines.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/storage/storage.h"
#include "esphome/components/package_manager/package_manager.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace esphome::network_shares {

static constexpr size_t SHARE_NAME_MAX = 31;
static constexpr size_t SHARE_REASON_MAX = 63;
static const char *const SHARES_PACKAGE = "network_shares";
static const char *const SHARES_LIST = "share";

class NetworkShares;

class ShareType {
 public:
  virtual ~ShareType() = default;
  virtual bool handles(const char *type) const = 0;
  virtual const char *check(NetworkShares &shares, const char *share) = 0;
  virtual storage::Storage *make(NetworkShares &shares, const char *share) = 0;
  virtual bool stop(storage::Storage *instance) = 0;
  virtual void destroy(storage::Storage *instance) = 0;
  virtual bool mounted(storage::Storage *instance) const = 0;
};

class NetworkShares : public Component {
 public:
  void set_package_manager(package_manager::PackageManager *pm) { this->pm_ = pm; }
  package_manager::PackageManager *get_package_manager() const { return this->pm_; }
  void setup() override;
  bool teardown() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void register_type(ShareType *type);
  bool unregister_type(ShareType *type);
  void instance_idle(storage::Storage *instance);
  int field(const char *share, const char *field, char *out, size_t len) const;
  bool flag(const char *share, const char *field, bool fallback) const;
  const char *reason(const char *share) const;
  bool mount(const char *share);
  bool unmount(const char *share);
  int state(const char *share) const;
  template<typename F> void add_on_change_callback(F &&callback) { this->on_change_.add(std::forward<F>(callback)); }

 protected:
  void changed_() { this->on_change_.call(); }
  CallbackManager<void()> on_change_;
  struct Entry {
    char name[SHARE_NAME_MAX + 1];
    ShareType *type;
    storage::Storage *instance;
    bool stopping;
    bool again;
    char reason[SHARE_REASON_MAX + 1];
  };

  static void on_record_(void *ctx, const char *list, const char *record);
  void refresh_(const char *share);
  void add_(const char *share);
  void add_all_(ShareType *only);
  bool stop_entry_(size_t index);
  int find_(const char *share) const;
  ShareType *type_for_(const char *share) const;

  package_manager::PackageManager *pm_{nullptr};
  std::vector<ShareType *> types_;
  struct Held {
    char name[SHARE_NAME_MAX + 1];
    bool mounted;
  };
  bool hold_(const char *share, bool mounted);
  int held_(const char *share) const;

  std::vector<Entry, RAMAllocator<Entry>> entries_{RAMAllocator<Entry>(RAMAllocator<Entry>::ALLOC_EXTERNAL)};
  std::vector<Held, RAMAllocator<Held>> held_list_{RAMAllocator<Held>(RAMAllocator<Held>::ALLOC_EXTERNAL)};
  bool stopping_{false};
};

extern NetworkShares *global_network_shares;

template<typename... Ts> class ShareReadAction : public Action<Ts...>, public Parented<NetworkShares> {
 public:
  TEMPLATABLE_VALUE(std::string, share)
  Trigger<int, std::string> *get_read_trigger() { return &this->read_trigger_; }
  void play(const Ts &...x) override {
    const std::string share = this->share_.value(x...);
    if (this->parent_ == nullptr || share.empty()) {
      this->read_trigger_.trigger(-1, std::string());
      return;
    }
    this->read_trigger_.trigger(this->parent_->state(share.c_str()), std::string(this->parent_->reason(share.c_str())));
  }

 protected:
  Trigger<int, std::string> read_trigger_;
};

template<typename... Ts> class ShareListAction : public Action<Ts...>, public Parented<NetworkShares> {
 public:
  static constexpr size_t NAMES_CAP = 16 * 256;
  using RowTrigger = Trigger<std::string, int, std::string, std::vector<std::string>>;
  TEMPLATABLE_VALUE(int, offset)
  void set_fields(std::vector<const char *> fields) { this->fields_ = std::move(fields); }
  void add_row(RowTrigger *row) { this->rows_.push_back(row); }
  Trigger<int, int> *get_done_trigger() { return &this->done_trigger_; }

  void play(const Ts &...x) override {
    int total = 0;
    int shown = 0;
    package_manager::PackageManager *pm = this->parent_ != nullptr ? this->parent_->get_package_manager() : nullptr;
    RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
    char *text = pm != nullptr ? chars.allocate(NAMES_CAP) : nullptr;
    if (text != nullptr) {
      const int offset = std::max(0, this->offset_.value_or(x..., 0));
      if (pm->record_names(SHARES_PACKAGE, SHARES_LIST, text, NAMES_CAP) > 0) {
        for (char *at = text; *at != '\0';) {
          char *comma = std::strchr(at, ',');
          if (comma != nullptr)
            *comma = '\0';
          if (*at != '\0') {
            if (total >= offset && static_cast<size_t>(shown) < this->rows_.size()) {
              std::vector<std::string> values;
              values.reserve(this->fields_.size());
              for (const char *field : this->fields_) {
                if (std::strcmp(field, "summary") == 0) {
                  values.push_back(this->summary_(at));
                  continue;
                }
                char value[257];
                values.emplace_back(this->parent_->field(at, field, value, sizeof(value)) > 0 ? value : "");
              }
              this->rows_[shown]->trigger(std::string(at), this->parent_->state(at),
                                          std::string(this->parent_->reason(at)), values);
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
    }
    this->done_trigger_.trigger(total, shown);
  }

 protected:
  std::string summary_(const char *share) {
    char value[257];
    const std::string type = this->parent_->field(share, "type", value, sizeof(value)) > 0 ? value : "";
    std::string what = type;
    if (type == "nfs") {
      what = "NFS";
    } else if (type == "ftp") {
      const bool tls = this->parent_->field(share, "tls", value, sizeof(value)) > 0 &&
                       (std::strcmp(value, "true") == 0 || std::strcmp(value, "1") == 0);
      what = tls ? "FTPS" : "FTP";
    } else if (type == "tftp") {
      what = "TFTP";
    } else if (type == "s3") {
      what = "S3";
    } else if (type == "smb") {
      what = "SMB";
    }
    what += "  -  ";
    if (this->parent_->field(share, "host", value, sizeof(value)) > 0)
      what += value;
    if (this->parent_->field(share, "path", value, sizeof(value)) > 0 && value[0] != '\0') {
      what += type == "s3" || type == "smb" ? "/" : ":";
      what += value;
    }
    const char *reason = this->parent_->reason(share);
    if (this->parent_->state(share) == 0 && reason != nullptr && reason[0] != '\0') {
      what += "  -  ";
      what += reason;
    }
    return what;
  }

  std::vector<const char *> fields_;
  std::vector<RowTrigger *> rows_;
  Trigger<int, int> done_trigger_;
};

template<typename... Ts> class ShareMountAction : public Action<Ts...>, public Parented<NetworkShares> {
 public:
  TEMPLATABLE_VALUE(std::string, share)
  void set_mount(bool mount) { this->mount_ = mount; }
  void play(const Ts &...x) override {
    const std::string share = this->share_.value(x...);
    if (this->parent_ == nullptr || share.empty())
      return;
    if (this->mount_)
      this->parent_->mount(share.c_str());
    else
      this->parent_->unmount(share.c_str());
  }

 protected:
  bool mount_{true};
};

template<typename... Ts> class ShareMountedCondition : public Condition<Ts...>, public Parented<NetworkShares> {
 public:
  TEMPLATABLE_VALUE(std::string, share)
  bool check(const Ts &...x) override {
    const std::string share = this->share_.value(x...);
    return this->parent_ != nullptr && !share.empty() && this->parent_->state(share.c_str()) == 2;
  }
};

template<typename... Ts> class SharesWatchAction : public Action<Ts...>, public Parented<NetworkShares> {
 public:
  Trigger<> *get_change_trigger() { return &this->change_trigger_; }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr || this->watching_)
      return;
    this->watching_ = true;
    this->parent_->add_on_change_callback([this]() { this->change_trigger_.trigger(); });
  }

 protected:
  bool watching_{false};
  Trigger<> change_trigger_;
};

}
