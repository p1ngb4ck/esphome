#include "network_shares.h"

#ifdef USE_NETWORK_SHARES

#include "esphome/core/log.h"

#include <cstring>

namespace esphome::network_shares {

static const char *const TAG = "network_shares";

NetworkShares *global_network_shares = nullptr;

void NetworkShares::setup() {
  global_network_shares = this;
  note_registration(
      [](void *target, void *, void *) {
        if (global_network_shares == target)
          global_network_shares = nullptr;
      },
      this, nullptr, nullptr);
  if (this->pm_ != nullptr) {
    this->pm_->add_record_listener(SHARES_PACKAGE, &NetworkShares::on_record_, this);
    note_registration(
        [](void *target, void *first, void *) {
          static_cast<package_manager::PackageManager *>(first)->remove_record_listener(&NetworkShares::on_record_,
                                                                                         target);
        },
        this, this->pm_, nullptr);
  }
  this->add_all_(nullptr);
}

bool NetworkShares::teardown() {
  this->stopping_ = true;
  bool done = true;
  for (size_t i = 0; i < this->entries_.size();) {
    if (this->stop_entry_(i)) {
      this->entries_.erase(this->entries_.begin() + i);
    } else {
      done = false;
      i++;
    }
  }
  if (!done && package_stopping)
    return false;
  decltype(this->entries_)(this->entries_.get_allocator()).swap(this->entries_);
  decltype(this->held_list_)(this->held_list_.get_allocator()).swap(this->held_list_);
  std::vector<ShareType *>().swap(this->types_);
  return true;
}

void NetworkShares::dump_config() {
  ESP_LOGCONFIG(TAG, "Network shares: %u, types: %u", static_cast<unsigned>(this->entries_.size()),
                static_cast<unsigned>(this->types_.size()));
  for (const Entry &entry : this->entries_)
    ESP_LOGCONFIG(TAG, "  %s: %s", entry.name, entry.instance != nullptr ? "made" : entry.reason);
}

void NetworkShares::register_type(ShareType *type) {
  if (type == nullptr)
    return;
  for (ShareType *known : this->types_) {
    if (known == type)
      return;
  }
  this->types_.push_back(type);
  this->add_all_(type);
  this->changed_();
}

bool NetworkShares::unregister_type(ShareType *type) {
  bool done = true;
  for (size_t i = 0; i < this->entries_.size();) {
    if (this->entries_[i].type != type) {
      i++;
      continue;
    }
    if (this->stop_entry_(i)) {
      this->entries_.erase(this->entries_.begin() + i);
    } else {
      done = false;
      i++;
    }
  }
  if (!done)
    return false;
  for (size_t i = 0; i < this->types_.size(); i++) {
    if (this->types_[i] == type) {
      this->types_.erase(this->types_.begin() + i);
      break;
    }
  }
  this->changed_();
  return true;
}

void NetworkShares::instance_idle(storage::Storage *instance) {
  for (size_t i = 0; i < this->entries_.size(); i++) {
    Entry &entry = this->entries_[i];
    if (entry.instance != instance || !entry.stopping)
      continue;
    char name[SHARE_NAME_MAX + 1];
    std::strcpy(name, entry.name);
    const bool again = entry.again && !this->stopping_;
    if (this->stop_entry_(i)) {
      this->entries_.erase(this->entries_.begin() + i);
      if (again)
        this->add_(name);
    }
    this->changed_();
    return;
  }
}

int NetworkShares::field(const char *share, const char *field, char *out, size_t len) const {
  if (this->pm_ == nullptr)
    return -1;
  return this->pm_->record_get(SHARES_PACKAGE, SHARES_LIST, share, field, out, len);
}

bool NetworkShares::flag(const char *share, const char *field, bool fallback) const {
  if (std::strcmp(field, "auto") == 0) {
    const int held = this->held_(share);
    if (held >= 0)
      return this->held_list_[held].mounted;
  }
  char value[8];
  if (this->field(share, field, value, sizeof(value)) <= 0)
    return fallback;
  return std::strcmp(value, "1") == 0 || std::strcmp(value, "true") == 0 || std::strcmp(value, "on") == 0;
}

const char *NetworkShares::reason(const char *share) const {
  const int index = this->find_(share);
  return index >= 0 ? this->entries_[index].reason : "";
}

int NetworkShares::held_(const char *share) const {
  for (size_t i = 0; i < this->held_list_.size(); i++) {
    if (std::strcmp(this->held_list_[i].name, share) == 0)
      return static_cast<int>(i);
  }
  return -1;
}

bool NetworkShares::hold_(const char *share, bool mounted) {
  if (share == nullptr || this->stopping_ || this->find_(share) < 0)
    return false;
  const int held = this->held_(share);
  if (held >= 0) {
    this->held_list_[held].mounted = mounted;
  } else {
    Held entry{};
    std::strncpy(entry.name, share, SHARE_NAME_MAX);
    entry.mounted = mounted;
    this->held_list_.push_back(entry);
  }
  this->refresh_(share);
  this->changed_();
  return true;
}

int NetworkShares::state(const char *share) const {
  const int index = this->find_(share);
  if (index < 0)
    return -1;
  const Entry &entry = this->entries_[index];
  if (entry.instance == nullptr)
    return 0;
  if (entry.stopping)
    return 3;
  return entry.type->mounted(entry.instance) ? 2 : 1;
}

bool NetworkShares::mount(const char *share) { return this->hold_(share, true); }

bool NetworkShares::unmount(const char *share) { return this->hold_(share, false); }

void NetworkShares::on_record_(void *ctx, const char *list, const char *record) {
  auto *self = static_cast<NetworkShares *>(ctx);
  if (std::strcmp(list, SHARES_LIST) == 0 && !self->stopping_) {
    self->refresh_(record);
    self->changed_();
  }
}

void NetworkShares::refresh_(const char *share) {
  const int index = this->find_(share);
  if (index < 0) {
    this->add_(share);
    return;
  }
  Entry &entry = this->entries_[index];
  entry.again = true;
  if (entry.stopping)
    return;
  if (this->stop_entry_(static_cast<size_t>(index))) {
    this->entries_.erase(this->entries_.begin() + index);
    this->add_(share);
  }
}

void NetworkShares::add_all_(ShareType *only) {
  if (this->pm_ == nullptr || this->stopping_)
    return;
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  const size_t cap = 16 * 256;
  char *names = chars.allocate(cap);
  if (names == nullptr)
    return;
  if (this->pm_->record_names(SHARES_PACKAGE, SHARES_LIST, names, cap) > 0) {
    for (char *at = names; *at != '\0';) {
      char *comma = std::strchr(at, ',');
      if (comma != nullptr)
        *comma = '\0';
      if (only == nullptr || this->type_for_(at) == only) {
        const int index = this->find_(at);
        if (index < 0 || this->entries_[index].instance == nullptr) {
          if (index >= 0)
            this->entries_.erase(this->entries_.begin() + index);
          this->add_(at);
        }
      }
      if (comma == nullptr)
        break;
      at = comma + 1;
    }
  }
  chars.deallocate(names, cap);
}

void NetworkShares::add_(const char *share) {
  if (this->stopping_ || this->find_(share) >= 0)
    return;
  char type_name[16];
  if (this->field(share, "type", type_name, sizeof(type_name)) <= 0) {
    const int held = this->held_(share);
    if (held >= 0)
      this->held_list_.erase(this->held_list_.begin() + held);
    return;
  }
  Entry entry{};
  std::strncpy(entry.name, share, SHARE_NAME_MAX);
  constexpr size_t mount_max = storage::STORAGE_VFS_PATH_MAX - storage::STORAGE_PATH_MAX - 1;
  char mount[storage::STORAGE_PATH_MAX + 1];
  const int mount_len = this->field(share, "mount", mount, sizeof(mount));
  if (mount_len > static_cast<int>(mount_max)) {
    snprintf(entry.reason, sizeof(entry.reason), "invalid: mount point longer than %u characters",
             static_cast<unsigned>(mount_max));
    ESP_LOGW(TAG, "Share %s %s", share, entry.reason);
    this->entries_.push_back(entry);
    return;
  }
  entry.type = this->type_for_(share);
  if (entry.type == nullptr) {
    snprintf(entry.reason, sizeof(entry.reason), "no driver for type %s installed", type_name);
    this->entries_.push_back(entry);
    return;
  }
  const char *invalid = entry.type->check(*this, share);
  if (invalid != nullptr) {
    snprintf(entry.reason, sizeof(entry.reason), "invalid: %s", invalid);
    ESP_LOGW(TAG, "Share %s %s", share, entry.reason);
    this->entries_.push_back(entry);
    return;
  }
  entry.instance = entry.type->make(*this, share);
  if (entry.instance == nullptr) {
    snprintf(entry.reason, sizeof(entry.reason), "not made");
    this->entries_.push_back(entry);
    return;
  }
  this->entries_.push_back(entry);
  entry.instance->setup();
  ESP_LOGI(TAG, "Share %s (%s) made", share, type_name);
}

bool NetworkShares::stop_entry_(size_t index) {
  Entry &entry = this->entries_[index];
  if (entry.instance == nullptr)
    return true;
  entry.stopping = true;
  if (!entry.type->stop(entry.instance))
    return false;
  entry.type->destroy(entry.instance);
  entry.instance = nullptr;
  ESP_LOGI(TAG, "Share %s removed", entry.name);
  return true;
}

int NetworkShares::find_(const char *share) const {
  for (size_t i = 0; i < this->entries_.size(); i++) {
    if (std::strcmp(this->entries_[i].name, share) == 0)
      return static_cast<int>(i);
  }
  return -1;
}

ShareType *NetworkShares::type_for_(const char *share) const {
  char type_name[16];
  if (this->field(share, "type", type_name, sizeof(type_name)) <= 0)
    return nullptr;
  for (ShareType *type : this->types_) {
    if (type->handles(type_name))
      return type;
  }
  return nullptr;
}

}

#endif
