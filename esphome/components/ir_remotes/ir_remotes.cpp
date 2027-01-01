#include "ir_remotes.h"

#ifdef USE_IR_REMOTES

#include "esphome/components/remote_base/dish_protocol.h"
#include "esphome/components/remote_base/jvc_protocol.h"
#include "esphome/components/remote_base/lg_protocol.h"
#include "esphome/components/remote_base/nec_protocol.h"
#include "esphome/components/remote_base/panasonic_protocol.h"
#include "esphome/components/remote_base/rc5_protocol.h"
#include "esphome/components/remote_base/rc6_protocol.h"
#include "esphome/components/remote_base/samsung36_protocol.h"
#include "esphome/components/remote_base/samsung_protocol.h"
#include "esphome/components/remote_base/sony_protocol.h"
#include "esphome/components/storage/transfer_buffer.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

namespace esphome::ir_remotes {

using storage::StorageError;

static const char *const TAG = "ir_remotes";

static constexpr size_t CHUNK = 16384;
static constexpr uint32_t RETRY_MS = 200;
static constexpr uint32_t LENGTH_KEY = 0x49525200;
static constexpr uint32_t LIST_KEY = 0x49525201;
static constexpr const char *SUFFIX = ".ir";
static constexpr const char *TMP_SUFFIX = ".tmp";
static constexpr size_t MIN_TIMINGS = 4;
static constexpr size_t HEAD_ROOM = 64;
static constexpr size_t NUMBER_ROOM = 16;
static constexpr uint16_t KEY_PAGE = 0xFF49;
static constexpr uint32_t RELEASE_MS = 200;

static bool ends_with_suffix(const char *name) {
  const size_t len = std::strlen(name);
  const size_t suffix = std::strlen(SUFFIX);
  return len > suffix && std::strcmp(name + len - suffix, SUFFIX) == 0;
}

const char *protocol_name(Protocol protocol) {
  switch (protocol) {
    case Protocol::NEC:
      return "NEC";
    case Protocol::SAMSUNG:
      return "Samsung";
    case Protocol::SAMSUNG36:
      return "Samsung36";
    case Protocol::SONY:
      return "Sony";
    case Protocol::RC5:
      return "RC5";
    case Protocol::RC6:
      return "RC6";
    case Protocol::PANASONIC:
      return "Panasonic";
    case Protocol::JVC:
      return "JVC";
    case Protocol::LG:
      return "LG";
    case Protocol::DISH:
      return "Dish";
    default:
      return "Raw";
  }
}

using DecodeFn = bool (*)(remote_base::RemoteReceiveData, Code &);

struct Decoder {
  uint32_t leading_us;
  DecodeFn decode;
};

static const Decoder DECODERS[] = {
    {9000,
     [](remote_base::RemoteReceiveData src, Code &code) {
       const auto data = remote_base::NECProtocol().decode(src);
       if (!data.has_value())
         return false;
       code = {Protocol::NEC, 0, data->address, data->command};
       return true;
     }},
    {8400,
     [](remote_base::RemoteReceiveData src, Code &code) {
       const auto data = remote_base::JVCProtocol().decode(src);
       if (!data.has_value())
         return false;
       code = {Protocol::JVC, 0, 0, data->data};
       return true;
     }},
    {8000,
     [](remote_base::RemoteReceiveData src, Code &code) {
       const auto data = remote_base::LGProtocol().decode(src);
       if (!data.has_value())
         return false;
       code = {Protocol::LG, data->nbits, 0, data->data};
       return true;
     }},
    {4500,
     [](remote_base::RemoteReceiveData src, Code &code) {
       const auto data = remote_base::Samsung36Protocol().decode(src);
       if (!data.has_value())
         return false;
       code = {Protocol::SAMSUNG36, 0, data->address, data->command};
       return true;
     }},
    {4500,
     [](remote_base::RemoteReceiveData src, Code &code) {
       const auto data = remote_base::SamsungProtocol().decode(src);
       if (!data.has_value())
         return false;
       code = {Protocol::SAMSUNG, data->nbits, 0, data->data};
       return true;
     }},
    {3502,
     [](remote_base::RemoteReceiveData src, Code &code) {
       const auto data = remote_base::PanasonicProtocol().decode(src);
       if (!data.has_value())
         return false;
       code = {Protocol::PANASONIC, data->nbits, data->address,
               (static_cast<uint64_t>(data->address_2) << 32) | data->command};
       return true;
     }},
    {2664,
     [](remote_base::RemoteReceiveData src, Code &code) {
       const auto data = remote_base::RC6Protocol().decode(src);
       if (!data.has_value())
         return false;
       code = {Protocol::RC6, data->mode, data->address, data->command};
       return true;
     }},
    {2400,
     [](remote_base::RemoteReceiveData src, Code &code) {
       const auto data = remote_base::SonyProtocol().decode(src);
       if (!data.has_value())
         return false;
       code = {Protocol::SONY, data->nbits, 0, data->data};
       return true;
     }},
    {889,
     [](remote_base::RemoteReceiveData src, Code &code) {
       const auto data = remote_base::RC5Protocol().decode(src);
       if (!data.has_value())
         return false;
       code = {Protocol::RC5, 0, data->address, data->command};
       return true;
     }},
    {400,
     [](remote_base::RemoteReceiveData src, Code &code) {
       const auto data = remote_base::DishProtocol().decode(src);
       if (!data.has_value())
         return false;
       code = {Protocol::DISH, 0, data->address, data->command};
       return true;
     }},
};

static constexpr size_t DECODER_COUNT = sizeof(DECODERS) / sizeof(DECODERS[0]);
static constexpr uint32_t DECODE_TOLERANCE = 25;

static bool decode_frame(remote_base::RawTimingsView timings, Code &code) {
  if (timings.size() < MIN_TIMINGS || timings[0] <= 0)
    return false;
  const uint32_t leading = static_cast<uint32_t>(timings[0]);
  auto distance = [leading](const Decoder &decoder) {
    return leading > decoder.leading_us ? leading - decoder.leading_us : decoder.leading_us - leading;
  };
  uint8_t order[DECODER_COUNT];
  for (size_t i = 0; i < DECODER_COUNT; i++)
    order[i] = static_cast<uint8_t>(i);
  std::stable_sort(order, order + DECODER_COUNT, [&distance](uint8_t a, uint8_t b) {
    return distance(DECODERS[a]) < distance(DECODERS[b]);
  });
  const remote_base::RemoteReceiveData src(timings, DECODE_TOLERANCE, remote_base::TOLERANCE_MODE_PERCENTAGE);
  for (const uint8_t index : order) {
    if (DECODERS[index].decode(src, code))
      return true;
  }
  return false;
}

static bool same_code(const Code &a, const Code &b) {
  return a.protocol == b.protocol && a.bits == b.bits && a.address == b.address && a.command == b.command;
}

static void encode_code(remote_base::RemoteTransmitData *dst, const Code &code) {
  switch (code.protocol) {
    case Protocol::NEC:
      remote_base::NECProtocol().encode(dst, {code.address, static_cast<uint16_t>(code.command), 1});
      break;
    case Protocol::SAMSUNG:
      remote_base::SamsungProtocol().encode(dst, {code.command, code.bits});
      break;
    case Protocol::SAMSUNG36:
      remote_base::Samsung36Protocol().encode(dst, {code.address, static_cast<uint32_t>(code.command)});
      break;
    case Protocol::SONY:
      remote_base::SonyProtocol().encode(dst, {static_cast<uint32_t>(code.command), code.bits});
      break;
    case Protocol::RC5:
      remote_base::RC5Protocol().encode(dst, {static_cast<uint8_t>(code.address), static_cast<uint8_t>(code.command)});
      break;
    case Protocol::RC6: {
      remote_base::RC6Data data{};
      data.mode = code.bits;
      data.address = static_cast<uint8_t>(code.address);
      data.command = static_cast<uint8_t>(code.command);
      remote_base::RC6Protocol().encode(dst, data);
      break;
    }
    case Protocol::PANASONIC: {
      remote_base::PanasonicData data{};
      data.address = code.address;
      data.command = static_cast<uint32_t>(code.command);
      data.address_2 = static_cast<uint8_t>(code.command >> 32);
      data.nbits = code.bits;
      remote_base::PanasonicProtocol().encode(dst, data);
      break;
    }
    case Protocol::JVC:
      remote_base::JVCProtocol().encode(dst, {static_cast<uint32_t>(code.command)});
      break;
    case Protocol::LG:
      remote_base::LGProtocol().encode(dst, {static_cast<uint32_t>(code.command), code.bits});
      break;
    case Protocol::DISH:
      remote_base::DishProtocol().encode(dst, {static_cast<uint8_t>(code.address), static_cast<uint8_t>(code.command)});
      break;
    default:
      break;
  }
}

static bool same_timings(const int32_t *a, const int32_t *b, size_t count) {
  for (size_t i = 0; i < count; i++) {
    const int32_t x = std::abs(a[i]);
    const int32_t y = std::abs(b[i]);
    if ((a[i] < 0) != (b[i] < 0) || std::abs(x - y) * 4 > std::max(x, y))
      return false;
  }
  return true;
}

bool ReceiverTap::on_receive(remote_base::RemoteReceiveData data) {
  this->parent_->on_press(this->index_, data.get_raw_data());
  return false;
}

void IRRemotes::setup() {
  void *memory = RAMAllocator<State>(RAMAllocator<State>::ALLOC_EXTERNAL).allocate(1);
  if (memory == nullptr) {
    ESP_LOGE(TAG, "No PSRAM");
    this->mark_failed();
    return;
  }
  this->state_ = new (memory) State();
  std::snprintf(this->state_->folder, sizeof(this->state_->folder), "%s", this->default_folder_);
  this->load_prefs_();
  storage::global_storage_registry->add_on_registered_callback([this](storage::Storage *) {
    for (auto &remote : this->state_->remotes)
      remote.load_failed = false;
    this->defer([this]() { this->load_next_(); });
  });
  this->load_next_();
}

bool IRRemotes::teardown() {
  this->stopping_ = true;
  if (!package_stopping)
    return true;
  if (this->busy_)
    return false;
  this->release_buffer_();
  if (this->state_ != nullptr) {
    this->state_->~State();
    RAMAllocator<State>(RAMAllocator<State>::ALLOC_EXTERNAL).deallocate(this->state_, 1);
    this->state_ = nullptr;
  }
  return true;
}

void IRRemotes::dump_config() {
  ESP_LOGCONFIG(TAG,
                "IR remotes:\n"
                "  Folder: %s\n"
                "  Receivers: %u\n"
                "  Transmitters: %u",
                this->folder(), static_cast<unsigned>(this->receivers_.size()),
                static_cast<unsigned>(this->transmitters_.size()));
}

const char *IRRemotes::folder() const { return this->state_ != nullptr ? this->state_->folder : ""; }

void IRRemotes::set_folder(const char *folder) {
  if (this->state_ == nullptr || std::strlen(folder) >= sizeof(this->state_->folder))
    return;
  std::strcpy(this->state_->folder, folder);
  this->save_prefs_();
  this->scan();
}

size_t IRRemotes::transmitter_index() const { return this->state_ != nullptr ? this->state_->transmitter : 0; }

void IRRemotes::set_transmitter_index(size_t index) {
  if (this->state_ == nullptr || index >= this->transmitters_.size())
    return;
  this->state_->transmitter = static_cast<uint32_t>(index);
  this->save_prefs_();
}

size_t IRRemotes::remote_count() const { return this->state_ != nullptr ? this->state_->remotes.size() : 0; }

const Remote *IRRemotes::remote(size_t index) const {
  return index < this->remote_count() ? &this->state_->remotes[index] : nullptr;
}

const Remote *IRRemotes::draft() const {
  return this->learn_state_ != LearnState::OFF ? &this->state_->draft : nullptr;
}

void IRRemotes::name_of_(const char *path, char *out) {
  const char *slash = std::strrchr(path, '/');
  const char *base = slash != nullptr ? slash + 1 : path;
  const size_t len = std::min(std::strlen(base), NAME_SIZE - 1);
  std::memcpy(out, base, len);
  out[len] = '\0';
  char *dot = std::strrchr(out, '.');
  if (dot != nullptr)
    *dot = '\0';
}

void IRRemotes::add_path_(const char *path, bool in_use) {
  if (std::strlen(path) >= sizeof(Remote::path))
    return;
  this->state_->remotes.emplace_back();
  Remote &remote = this->state_->remotes.back();
  std::strcpy(remote.path, path);
  name_of_(path, remote.name);
  remote.in_use = in_use;
}

int IRRemotes::find_remote_(const char *name) const {
  for (size_t i = 0; i < this->state_->remotes.size(); i++) {
    if (std::strcmp(this->state_->remotes[i].name, name) == 0)
      return static_cast<int>(i);
  }
  return -1;
}

void IRRemotes::load_prefs_() {
  this->length_pref_ = global_preferences->make_preference<uint32_t>(LENGTH_KEY, true);
  uint32_t length = 0;
  if (!this->length_pref_.load(&length) || length == 0)
    return;
  RAMAllocator<uint8_t> allocator(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  uint8_t *text = allocator.allocate(length + 1);
  if (text == nullptr)
    return;
  ESPPreferenceObject list = global_preferences->make_preference(length, LIST_KEY, true);
  if (list.load(text, length)) {
    text[length] = '\0';
    size_t line_number = 0;
    for (char *line = reinterpret_cast<char *>(text); line != nullptr && *line != '\0'; line_number++) {
      char *next = std::strchr(line, '\n');
      if (next != nullptr)
        *next++ = '\0';
      if (line_number == 0) {
        if (*line != '\0' && std::strlen(line) < sizeof(this->state_->folder))
          std::strcpy(this->state_->folder, line);
      } else if (line_number == 1) {
        this->state_->transmitter = static_cast<uint32_t>(std::strtoul(line, nullptr, 10));
      } else {
        this->add_path_(line, true);
      }
      line = next;
    }
  }
  allocator.deallocate(text, length + 1);
}

void IRRemotes::save_prefs_() {
  size_t length = std::strlen(this->state_->folder) + 1 + 12;
  for (const auto &remote : this->state_->remotes) {
    if (remote.in_use)
      length += std::strlen(remote.path) + 1;
  }
  RAMAllocator<uint8_t> allocator(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  uint8_t *text = allocator.allocate(length + 1);
  if (text == nullptr)
    return;
  char *out = reinterpret_cast<char *>(text);
  size_t used = static_cast<size_t>(std::snprintf(out, length + 1, "%s\n%" PRIu32 "\n", this->state_->folder,
                                                  this->state_->transmitter));
  for (const auto &remote : this->state_->remotes) {
    if (remote.in_use)
      used += static_cast<size_t>(std::snprintf(out + used, length + 1 - used, "%s\n", remote.path));
  }
  ESPPreferenceObject list = global_preferences->make_preference(used, LIST_KEY, true);
  const uint32_t stored = static_cast<uint32_t>(used);
  if (!list.save(text, used) || !this->length_pref_.save(&stored))
    ESP_LOGW(TAG, "In-use list not saved");
  allocator.deallocate(text, length + 1);
}

void IRRemotes::release_buffer_() {
  if (this->buffer_ != nullptr) {
    storage::global_transfer_buffer->release();
    this->buffer_ = nullptr;
  }
}

void IRRemotes::load_next_() {
  if (this->busy_ || this->stopping_ || this->state_ == nullptr)
    return;
  for (size_t i = 0; i < this->state_->remotes.size(); i++) {
    Remote &remote = this->state_->remotes[i];
    if (!remote.in_use || remote.loaded || remote.load_failed)
      continue;
    const char *rel = nullptr;
    storage::PathStorage *ps = storage::global_storage_registry->resolve_path(remote.path, &rel);
    if (ps == nullptr)
      continue;
    this->buffer_ = storage::global_transfer_buffer->try_acquire(CHUNK);
    if (this->buffer_ == nullptr) {
      this->set_timeout("file", RETRY_MS, [this]() { this->load_next_(); });
      return;
    }
    this->busy_ = true;
    this->job_index_ = i;
    this->field_ = Field::NAME;
    this->name_length_ = 0;
    this->number_ = 0;
    this->negative_ = false;
    this->has_number_ = false;
    this->parsing_ = Button{};
    const StorageError err =
        storage::global_storage_worker->begin_read(ps, rel, &this->state_->handle, [this](StorageError e) {
          if (e == StorageError::STORAGE_ERROR_OK) {
            this->defer([this]() { this->read_(); });
            return;
          }
          this->load_finished_(false);
        });
    if (err == StorageError::STORAGE_ERROR_NOT_READY) {
      this->busy_ = false;
      this->release_buffer_();
      this->set_timeout("file", RETRY_MS, [this]() { this->load_next_(); });
    } else if (err != StorageError::STORAGE_ERROR_OK) {
      this->load_finished_(false);
    }
    return;
  }
}

void IRRemotes::read_() {
  const StorageError err = storage::global_storage_worker->read_chunk(
      this->state_->handle, this->buffer_, CHUNK, &this->got_, [this](StorageError e) {
        if (e != StorageError::STORAGE_ERROR_OK || this->got_ == 0) {
          this->defer([this, e]() { this->read_done_(e); });
          return;
        }
        this->parse_(this->buffer_, this->got_);
        this->defer([this]() { this->read_(); });
      });
  if (err == StorageError::STORAGE_ERROR_NOT_READY) {
    this->defer([this]() { this->read_(); });
  } else if (err != StorageError::STORAGE_ERROR_OK) {
    this->read_done_(err);
  }
}

void IRRemotes::end_button_() {
  Remote &remote = this->state_->remotes[this->job_index_];
  if (this->parsing_.name[0] == '\0' && this->code_line_) {
    remote.detected = this->parsing_.code.protocol != Protocol::RAW;
    remote.base = this->parsing_.code;
  } else if (this->parsing_.count > 0 || this->parsing_.code.protocol != Protocol::RAW) {
    remote.buttons.push_back(this->parsing_);
  } else {
    remote.timings.resize(this->parsing_.offset);
  }
  this->parsing_ = Button{};
  this->parsing_.offset = static_cast<uint32_t>(remote.timings.size());
  this->field_ = Field::NAME;
  this->name_length_ = 0;
  this->code_line_ = false;
}

void IRRemotes::end_number_(Remote &remote) {
  if (!this->has_number_)
    return;
  if (this->code_line_) {
    Code &code = this->parsing_.code;
    switch (this->code_field_++) {
      case 0:
        code.protocol = this->number_ < static_cast<uint64_t>(Protocol::COUNT) ? static_cast<Protocol>(this->number_)
                                                                               : Protocol::RAW;
        break;
      case 1:
        code.address = static_cast<uint16_t>(this->number_);
        break;
      case 2:
        code.command = this->number_;
        break;
      case 3:
        code.bits = static_cast<uint8_t>(this->number_);
        break;
      default:
        break;
    }
  } else {
    const int32_t value = static_cast<int32_t>(this->number_);
    remote.timings.push_back(this->negative_ ? -value : value);
    this->parsing_.count++;
  }
  this->number_ = 0;
  this->negative_ = false;
  this->has_number_ = false;
}

void IRRemotes::parse_(const uint8_t *data, size_t len) {
  Remote &remote = this->state_->remotes[this->job_index_];
  for (size_t i = 0; i < len; i++) {
    const char c = static_cast<char>(data[i]);
    if (c == '\r')
      continue;
    switch (this->field_) {
      case Field::NAME:
        if (c == '\t') {
          this->parsing_.name[this->name_length_] = '\0';
          this->field_ = Field::CARRIER;
          this->number_ = 0;
        } else if (c == '\n') {
          this->name_length_ = 0;
        } else if (this->name_length_ + 1u < NAME_SIZE) {
          this->parsing_.name[this->name_length_++] = c;
        }
        break;
      case Field::CARRIER:
        if (c == '\t') {
          this->parsing_.carrier = static_cast<uint32_t>(this->number_);
          this->parsing_.offset = static_cast<uint32_t>(remote.timings.size());
          this->number_ = 0;
          this->field_ = Field::TIMINGS;
        } else if (c >= '0' && c <= '9') {
          this->number_ = this->number_ * 10 + static_cast<uint64_t>(c - '0');
        }
        break;
      case Field::TIMINGS:
        if (c == '@') {
          this->code_line_ = true;
          this->code_field_ = 0;
        } else if (c == '-') {
          this->negative_ = true;
        } else if (c >= '0' && c <= '9') {
          this->number_ = this->number_ * 10 + static_cast<uint64_t>(c - '0');
          this->has_number_ = true;
        } else if (c == ',') {
          this->end_number_(remote);
        } else if (c == '\n') {
          this->end_number_(remote);
          this->end_button_();
        }
        break;
    }
  }
}

void IRRemotes::read_done_(StorageError err) {
  const StorageError closed =
      storage::global_storage_worker->end_read(this->state_->handle, [this, err](StorageError) {
        this->load_finished_(err == StorageError::STORAGE_ERROR_OK);
      });
  if (closed == StorageError::STORAGE_ERROR_NOT_READY)
    this->defer([this, err]() { this->read_done_(err); });
}

void IRRemotes::load_finished_(bool ok) {
  Remote &remote = this->state_->remotes[this->job_index_];
  this->busy_ = false;
  this->release_buffer_();
  if (ok && remote.in_use) {
    remote.loaded = true;
    ESP_LOGI(TAG, "%s: %u buttons", remote.name, static_cast<unsigned>(remote.buttons.size()));
  } else {
    if (!ok) {
      remote.load_failed = true;
      ESP_LOGW(TAG, "%s not read", remote.path);
    }
    PsramVector<Button>().swap(remote.buttons);
    PsramVector<int32_t>().swap(remote.timings);
  }
  this->changed_();
  this->defer([this]() { this->load_next_(); });
}

void IRRemotes::scan() {
  if (this->stopping_ || this->state_ == nullptr)
    return;
  if (this->busy_) {
    this->set_timeout("scan", RETRY_MS, [this]() { this->scan(); });
    return;
  }
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(this->state_->folder, &rel);
  if (ps == nullptr)
    return;
  this->busy_ = true;
  this->state_->scan_names.clear();
  const StorageError err = storage::global_storage_worker->async_list_dir(
      ps, rel, IRRemotes::scan_entry_, this, [this](StorageError) { this->scan_done_(); });
  if (err == StorageError::STORAGE_ERROR_NOT_READY) {
    this->busy_ = false;
    this->set_timeout("scan", RETRY_MS, [this]() { this->scan(); });
  } else if (err != StorageError::STORAGE_ERROR_OK) {
    this->busy_ = false;
  }
}

bool IRRemotes::scan_entry_(const storage::FileStat *entry, void *ctx) {
  auto *self = static_cast<IRRemotes *>(ctx);
  if (!entry->is_dir && ends_with_suffix(entry->name) && std::strlen(entry->name) < sizeof(FileName::name)) {
    FileName file;
    std::strcpy(file.name, entry->name);
    self->state_->scan_names.push_back(file);
  }
  return true;
}

void IRRemotes::scan_done_() {
  auto &remotes = this->state_->remotes;
  remotes.erase(std::remove_if(remotes.begin(), remotes.end(), [](const Remote &remote) { return !remote.in_use; }),
                remotes.end());
  char path[storage::STORAGE_VFS_PATH_MAX];
  for (const auto &file : this->state_->scan_names) {
    const int written = std::snprintf(path, sizeof(path), "%s/%s", this->state_->folder, file.name);
    if (written < 0 || static_cast<size_t>(written) >= sizeof(path))
      continue;
    const bool known = std::any_of(remotes.begin(), remotes.end(),
                                   [&path](const Remote &remote) { return std::strcmp(remote.path, path) == 0; });
    if (!known)
      this->add_path_(path, false);
  }
  PsramVector<FileName>().swap(this->state_->scan_names);
  this->busy_ = false;
  this->changed_();
  this->load_next_();
}

void IRRemotes::set_in_use(size_t index, bool in_use) {
  if (index >= this->remote_count())
    return;
  Remote &remote = this->state_->remotes[index];
  if (remote.in_use == in_use)
    return;
  remote.in_use = in_use;
  remote.load_failed = false;
  if (!in_use && !(this->busy_ && this->job_index_ == index)) {
    remote.loaded = false;
    PsramVector<Button>().swap(remote.buttons);
    PsramVector<int32_t>().swap(remote.timings);
  }
  this->save_prefs_();
  this->changed_();
  this->load_next_();
}

bool IRRemotes::rename_remote(size_t index, const char *name) {
  if (this->busy_ || index >= this->remote_count() || name[0] == '\0' || std::strlen(name) >= NAME_SIZE ||
      std::strchr(name, '/') != nullptr || this->find_remote_(name) >= 0) {
    return false;
  }
  Remote &remote = this->state_->remotes[index];
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(remote.path, &rel);
  if (ps == nullptr)
    return false;
  char path[storage::STORAGE_VFS_PATH_MAX];
  std::strcpy(path, remote.path);
  char *slash = std::strrchr(path, '/');
  if (slash == nullptr)
    return false;
  const size_t room = sizeof(path) - static_cast<size_t>(slash + 1 - path);
  if (static_cast<size_t>(std::snprintf(slash + 1, room, "%s%s", name, SUFFIX)) >= room)
    return false;
  const char *new_rel = nullptr;
  if (storage::global_storage_registry->resolve_path(path, &new_rel) != ps)
    return false;
  std::snprintf(this->state_->final_rel, sizeof(this->state_->final_rel), "%s", new_rel);
  this->busy_ = true;
  this->job_index_ = index;
  std::snprintf(this->state_->button_name, sizeof(this->state_->button_name), "%s", name);
  const StorageError err = storage::global_storage_worker->async_rename(
      ps, rel, this->state_->final_rel, [this](StorageError e) {
        Remote &target = this->state_->remotes[this->job_index_];
        this->busy_ = false;
        if (e == StorageError::STORAGE_ERROR_OK) {
          char *end = std::strrchr(target.path, '/');
          std::snprintf(end + 1, sizeof(target.path) - static_cast<size_t>(end + 1 - target.path), "%s%s",
                        this->state_->button_name, SUFFIX);
          std::strcpy(target.name, this->state_->button_name);
          if (target.in_use)
            this->save_prefs_();
        }
        this->changed_();
      });
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->busy_ = false;
    return false;
  }
  return true;
}

bool IRRemotes::delete_remote(size_t index) {
  if (this->busy_ || index >= this->remote_count())
    return false;
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(this->state_->remotes[index].path, &rel);
  if (ps == nullptr)
    return false;
  this->busy_ = true;
  this->job_index_ = index;
  const StorageError err = storage::global_storage_worker->async_remove(ps, rel, [this](StorageError e) {
    this->busy_ = false;
    if (e == StorageError::STORAGE_ERROR_OK) {
      auto &remotes = this->state_->remotes;
      const bool was_in_use = remotes[this->job_index_].in_use;
      remotes.erase(remotes.begin() + static_cast<std::ptrdiff_t>(this->job_index_));
      if (was_in_use)
        this->save_prefs_();
    }
    this->changed_();
  });
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->busy_ = false;
    return false;
  }
  return true;
}

bool IRRemotes::begin_learn(const char *name, size_t receiver) {
  if (this->state_ == nullptr || receiver >= this->receivers_.size() || name[0] == '\0' ||
      std::strlen(name) >= NAME_SIZE || std::strchr(name, '/') != nullptr || this->find_remote_(name) >= 0) {
    return false;
  }
  Remote &draft = this->state_->draft;
  draft = Remote();
  std::strcpy(draft.name, name);
  const int written = std::snprintf(draft.path, sizeof(draft.path), "%s/%s%s", this->state_->folder, name, SUFFIX);
  if (written < 0 || static_cast<size_t>(written) >= sizeof(draft.path))
    return false;
  this->learn_receiver_ = static_cast<uint8_t>(receiver);
  this->learn_key_ = 0;
  this->skip_ = 0;
  this->learn_state_ = LearnState::LEARNED;
  this->changed_();
  return true;
}

bool IRRemotes::begin_learn_more(size_t index, size_t receiver) {
  if (index >= this->remote_count() || receiver >= this->receivers_.size() ||
      !this->state_->remotes[index].loaded) {
    return false;
  }
  this->state_->draft = this->state_->remotes[index];
  this->learn_receiver_ = static_cast<uint8_t>(receiver);
  this->skip_ = 0;
  this->learn_state_ = LearnState::LEARNED;
  this->changed_();
  return true;
}

bool IRRemotes::begin_detect(const char *name, size_t receiver) {
  if (!this->begin_learn(name, receiver))
    return false;
  this->detect_count_ = 0;
  this->detect_raw_ = 0;
  this->learn_state_ = LearnState::DETECTING;
  this->changed_();
  return true;
}

void IRRemotes::detect_press_(remote_base::RawTimingsView timings) {
  Code code;
  if (!decode_frame(timings, code)) {
    if (this->detect_raw_ < UINT8_MAX)
      this->detect_raw_++;
    this->detect_settle_();
    return;
  }
  for (uint8_t i = 0; i < this->detect_count_; i++) {
    if (same_code(this->state_->detect[i], code))
      return;
  }
  if (this->detect_count_ < DETECT_MAX)
    this->state_->detect[this->detect_count_++] = code;
  this->detect_settle_();
}

void IRRemotes::detect_settle_() {
  const Code *best = nullptr;
  uint8_t best_votes = 0;
  for (uint8_t i = 0; i < this->detect_count_; i++) {
    const Code &a = this->state_->detect[i];
    uint8_t votes = 0;
    for (uint8_t j = 0; j < this->detect_count_; j++) {
      const Code &b = this->state_->detect[j];
      if (a.protocol == b.protocol && a.address == b.address && a.bits == b.bits)
        votes++;
    }
    if (votes > best_votes) {
      best = &a;
      best_votes = votes;
    }
  }
  Remote &draft = this->state_->draft;
  if (best != nullptr && best_votes >= DETECT_AGREE) {
    draft.detected = true;
    draft.base = Code{best->protocol, best->bits, best->address, 0};
    ESP_LOGI(TAG, "%s: %s, address 0x%04X", draft.name, protocol_name(best->protocol), best->address);
  } else if (this->detect_count_ < DETECT_MAX && this->detect_raw_ < DETECT_AGREE) {
    this->changed_();
    return;
  } else {
    draft.detected = false;
    ESP_LOGI(TAG, "%s: no common protocol, keys are learned as timings", draft.name);
  }
  this->learn_state_ = LearnState::LEARNED;
  this->changed_();
}

void IRRemotes::learn_button(const char *name) {
  if (this->learn_state_ == LearnState::OFF || name[0] == '\0')
    return;
  auto &buttons = this->state_->draft.buttons;
  for (auto it = buttons.begin(); it != buttons.end(); ++it) {
    if (std::strcmp(it->name, name) == 0) {
      buttons.erase(it);
      break;
    }
  }
  std::snprintf(this->state_->button_name, sizeof(this->state_->button_name), "%s", name);
  this->state_->takes[0].clear();
  this->state_->takes[1].clear();
  this->presses_ = 0;
  this->next_take_ = 0;
  this->mismatch_ = false;
  this->learn_state_ = LearnState::WAITING;
  this->changed_();
}

uint8_t IRRemotes::get_device_kinds() const {
  for (size_t i = 0; i < this->remote_count(); i++) {
    if (this->state_->remotes[i].loaded)
      return hid::HID_DEVICE_REMOTE;
  }
  return 0;
}

void IRRemotes::list_devices(std::vector<hid::InputDevice> &out) const {
  for (size_t i = 0; i < this->remote_count(); i++) {
    const Remote &remote = this->state_->remotes[i];
    if (remote.in_use)
      out.push_back({std::string("ir:") + remote.name, remote.name, remote.loaded, hid::HID_DEVICE_REMOTE});
  }
}

void IRRemotes::hold_key_() {
  this->set_timeout("key", RELEASE_MS, [this]() { this->release_key_(); });
}

void IRRemotes::release_key_() {
  if (!this->held_)
    return;
  this->held_ = false;
  this->key_(this->held_page_, this->held_usage_, false);
}

void IRRemotes::match_press_(remote_base::RawTimingsView timings) {
  if (timings.size() < MIN_TIMINGS) {
    if (this->held_)
      this->hold_key_();
    return;
  }
  Code code;
  const bool decoded = decode_frame(timings, code);
  for (const Remote &remote : this->state_->remotes) {
    if (!remote.loaded)
      continue;
    for (const Button &button : remote.buttons) {
      if (button.code.protocol != Protocol::RAW) {
        if (!decoded || !same_code(button.code, code))
          continue;
      } else if (button.count != timings.size() ||
                 !same_timings(remote.timings.data() + button.offset, timings.data(), button.count)) {
        continue;
      }
      uint16_t page = KEY_PAGE;
      const uint32_t hash = fnv1_hash_extend(fnv1_hash(remote.name), button.name);
      uint16_t usage = static_cast<uint16_t>(hash ^ (hash >> 16));
      for (uint16_t i = 0; hid::KEY_NAMES[i].name != nullptr; i++) {
        if (std::strcmp(button.name, hid::KEY_NAMES[i].name) == 0) {
          page = hid::KEY_NAMES[i].page;
          usage = hid::KEY_NAMES[i].usage;
          break;
        }
      }
      if (this->held_ && (page != this->held_page_ || usage != this->held_usage_))
        this->release_key_();
      std::strcpy(this->state_->held_label, remote.name);
      this->held_ = true;
      this->held_page_ = page;
      this->held_usage_ = usage;
      this->key_(page, usage, true);
      this->hold_key_();
      return;
    }
  }
}

void IRRemotes::on_press(uint8_t receiver, remote_base::RawTimingsView timings) {
  if (this->state_ == nullptr)
    return;
  if (this->learn_state_ == LearnState::DETECTING) {
    if (receiver == this->learn_receiver_ && timings.size() >= MIN_TIMINGS)
      this->detect_press_(timings);
    return;
  }
  if (this->learn_state_ != LearnState::WAITING) {
    this->match_press_(timings);
    return;
  }
  if (receiver != this->learn_receiver_ || timings.size() < MIN_TIMINGS)
    return;
  Code code;
  if (decode_frame(timings, code)) {
    const Remote &draft = this->state_->draft;
    if (draft.detected && (code.protocol != draft.base.protocol || code.address != draft.base.address)) {
      this->mismatch_ = true;
      this->changed_();
      return;
    }
    this->store_code_(code);
    return;
  }
  if (this->state_->draft.detected) {
    this->mismatch_ = true;
    this->changed_();
    return;
  }
  for (const auto &take : this->state_->takes) {
    if (take.size() == timings.size() && same_timings(take.data(), timings.data(), take.size())) {
      this->store_take_(timings);
      return;
    }
  }
  auto &take = this->state_->takes[this->next_take_];
  take.assign(timings.begin(), timings.end());
  this->next_take_ ^= 1;
  this->mismatch_ = this->presses_ > 0;
  if (this->presses_ < UINT8_MAX)
    this->presses_++;
  this->changed_();
}

void IRRemotes::store_take_(remote_base::RawTimingsView timings) {
  Remote &draft = this->state_->draft;
  Button button{};
  std::strcpy(button.name, this->state_->button_name);
  button.carrier = this->carrier_;
  button.offset = static_cast<uint32_t>(draft.timings.size());
  button.count = static_cast<uint32_t>(timings.size());
  draft.timings.insert(draft.timings.end(), timings.begin(), timings.end());
  draft.buttons.push_back(button);
  PsramVector<int32_t>().swap(this->state_->takes[0]);
  PsramVector<int32_t>().swap(this->state_->takes[1]);
  this->mismatch_ = false;
  this->learn_state_ = LearnState::LEARNED;
  this->changed_();
}

void IRRemotes::store_code_(const Code &code) {
  Remote &draft = this->state_->draft;
  Button button{};
  std::strcpy(button.name, this->state_->button_name);
  button.carrier = this->carrier_;
  button.offset = static_cast<uint32_t>(draft.timings.size());
  button.code = code;
  draft.buttons.push_back(button);
  PsramVector<int32_t>().swap(this->state_->takes[0]);
  PsramVector<int32_t>().swap(this->state_->takes[1]);
  this->mismatch_ = false;
  this->learn_state_ = LearnState::LEARNED;
  ESP_LOGI(TAG, "%s: %s, address 0x%04X, command 0x%" PRIX64, button.name, protocol_name(code.protocol), code.address,
           code.command);
  this->changed_();
}

void IRRemotes::cancel_learn() {
  if (this->learn_state_ == LearnState::OFF)
    return;
  this->learn_state_ = LearnState::OFF;
  this->state_->draft = Remote();
  PsramVector<int32_t>().swap(this->state_->takes[0]);
  PsramVector<int32_t>().swap(this->state_->takes[1]);
  this->changed_();
}

static const char *const KEY_NAME[KEY_COUNT] = {
    "UP",         "DOWN",      "LEFT",       "RIGHT",       "SELECT",       "AC_BACK",
    "AC_HOME",    "MENU",      "MEDIA_PLAY_PAUSE", "MEDIA_STOP", "MEDIA_NEXT", "MEDIA_PREVIOUS",
    "MEDIA_REWIND", "MEDIA_FAST_FORWARD", "VOLUME_UP", "VOLUME_DOWN", "MUTE", "CHANNEL_UP",
    "CHANNEL_DOWN", "POWER",   "1",          "2",           "3",            "4",
    "5",          "6",         "7",          "8",           "9",            "0"};
static const char *const KEY_LABEL[KEY_COUNT] = {
    "Up",       "Down",     "Left",     "Right",        "OK",        "Back",     "Home",     "Menu",
    "Play / Pause", "Stop", "Next",     "Previous",     "Rewind",    "Fast forward", "Volume +", "Volume -",
    "Mute",     "Channel +", "Channel -", "Power",      "1",         "2",        "3",        "4",
    "5",        "6",        "7",        "8",            "9",         "0"};

const char *IRRemotes::key_name(size_t index) { return index < KEY_COUNT ? KEY_NAME[index] : ""; }

const char *IRRemotes::key_label(size_t index) { return index < KEY_COUNT ? KEY_LABEL[index] : ""; }

size_t IRRemotes::key_index(const char *name) {
  for (size_t i = 0; i < KEY_COUNT; i++) {
    if (std::strcmp(KEY_NAME[i], name) == 0)
      return i;
  }
  return KEY_COUNT;
}

const char *IRRemotes::button_label(const char *name) {
  const size_t index = key_index(name);
  return index < KEY_COUNT ? KEY_LABEL[index] : name;
}

void IRRemotes::protocol_text(const Remote &remote, char *out, size_t len) {
  if (remote.detected) {
    std::snprintf(out, len, "%s, address 0x%04X, %u bits", protocol_name(remote.base.protocol),
                  static_cast<unsigned>(remote.base.address), static_cast<unsigned>(remote.base.bits));
  } else {
    std::snprintf(out, len, "RAW: learned from the timings");
  }
}

bool IRRemotes::draft_has(const char *name) const {
  const Remote *draft = this->draft();
  if (draft == nullptr)
    return false;
  for (const auto &button : draft->buttons) {
    if (std::strcmp(button.name, name) == 0)
      return true;
  }
  return false;
}

uint32_t IRRemotes::learned_keys() const {
  uint32_t mask = 0;
  for (size_t i = 0; i < KEY_COUNT; i++) {
    if (this->draft_has(KEY_NAME[i]))
      mask |= 1u << i;
  }
  return mask;
}

bool IRRemotes::learn_next(SkipMode skip) {
  if (this->draft() == nullptr)
    return true;
  if (skip == SkipMode::CURRENT && this->learn_key_ < KEY_COUNT)
    this->skip_ |= 1u << this->learn_key_;
  if (skip == SkipMode::DIGITS) {
    for (size_t i = DIGIT_FIRST; i < KEY_COUNT; i++)
      this->skip_ |= 1u << i;
  }
  for (size_t i = 0; i < KEY_COUNT; i++) {
    if (!this->draft_has(KEY_NAME[i]) && (this->skip_ & (1u << i)) == 0) {
      this->learn_key_ = static_cast<uint8_t>(i);
      this->learn_button(KEY_NAME[i]);
      return true;
    }
  }
  this->learn_key_ = KEY_COUNT;
  return false;
}

void IRRemotes::learn_key(size_t index) {
  if (index >= KEY_COUNT || this->draft() == nullptr)
    return;
  this->learn_key_ = static_cast<uint8_t>(index);
  this->skip_ &= ~(1u << index);
  this->learn_button(KEY_NAME[index]);
}

void IRRemotes::learn_own(const char *name) {
  if (this->draft() == nullptr)
    return;
  this->learn_key_ = KEY_COUNT;
  this->learn_button(name);
}

void IRRemotes::learn_redo() {
  const Remote *draft = this->draft();
  if (draft == nullptr || draft->buttons.empty())
    return;
  char name[NAME_SIZE];
  std::snprintf(name, sizeof(name), "%s", draft->buttons.back().name);
  this->learn_key_ = static_cast<uint8_t>(key_index(name));
  this->learn_button(name);
}

bool IRRemotes::key_learned() const {
  return this->learn_key_ < KEY_COUNT && this->learn_state_ == LearnState::LEARNED &&
         this->draft_has(KEY_NAME[this->learn_key_]);
}

bool IRRemotes::save_learn(bool in_use) {
  const Remote *draft = this->draft();
  if (draft == nullptr)
    return false;
  if (draft->buttons.empty()) {
    this->cancel_learn();
    return true;
  }
  char name[NAME_SIZE];
  std::snprintf(name, sizeof(name), "%s", draft->name);
  this->finish_learn();
  if (!in_use) {
    const int index = this->find_remote_(name);
    if (index >= 0)
      this->set_in_use(static_cast<size_t>(index), false);
  }
  return true;
}

void IRRemotes::finish_learn() {
  if (this->learn_state_ == LearnState::OFF || this->stopping_)
    return;
  if (this->busy_) {
    this->set_timeout("finish", RETRY_MS, [this]() { this->finish_learn(); });
    return;
  }
  size_t index;
  const int known = this->find_remote_(this->state_->draft.name);
  if (known >= 0) {
    index = static_cast<size_t>(known);
    this->state_->remotes[index] = std::move(this->state_->draft);
  } else {
    this->state_->remotes.push_back(std::move(this->state_->draft));
    index = this->state_->remotes.size() - 1;
  }
  Remote &remote = this->state_->remotes[index];
  remote.in_use = true;
  remote.loaded = true;
  this->state_->draft = Remote();
  this->learn_state_ = LearnState::OFF;
  this->save_prefs_();
  this->save_(index);
  this->changed_();
}

void IRRemotes::save_(size_t index) {
  if (this->stopping_ || this->state_ == nullptr)
    return;
  Remote &remote = this->state_->remotes[index];
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(remote.path, &rel);
  if (ps == nullptr) {
    ESP_LOGW(TAG, "%s: no such storage", remote.path);
    return;
  }
  this->buffer_ = storage::global_transfer_buffer->try_acquire(CHUNK);
  if (this->buffer_ == nullptr) {
    this->set_timeout("file", RETRY_MS, [this, index]() { this->save_(index); });
    return;
  }
  State *state = this->state_;
  std::snprintf(state->final_rel, sizeof(state->final_rel), "%s", rel);
  const int written = std::snprintf(state->tmp_rel, sizeof(state->tmp_rel), "%s%s", rel, TMP_SUFFIX);
  if (written < 0 || static_cast<size_t>(written) >= sizeof(state->tmp_rel)) {
    this->release_buffer_();
    return;
  }
  std::snprintf(state->folder_rel, sizeof(state->folder_rel), "%s", rel);
  char *slash = std::strrchr(state->folder_rel, '/');
  if (slash != nullptr) {
    *slash = '\0';
  } else {
    state->folder_rel[0] = '\0';
  }
  state->storage = ps;
  this->busy_ = true;
  this->job_index_ = index;
  this->save_button_ = 0;
  this->save_timing_ = 0;
  this->head_written_ = false;
  this->base_written_ = false;
  const StorageError err = storage::global_storage_worker->async_mkdir(
      ps, state->folder_rel, [this](StorageError) { this->defer([this]() { this->save_open_(); }); });
  if (err != StorageError::STORAGE_ERROR_OK)
    this->save_open_();
}

void IRRemotes::save_open_() {
  State *state = this->state_;
  const StorageError err =
      storage::global_storage_worker->begin_write(state->storage, state->tmp_rel, &state->handle, [this](StorageError e) {
        if (e != StorageError::STORAGE_ERROR_OK) {
          this->save_finished_(false);
          return;
        }
        this->defer([this]() { this->save_fill_(); });
      });
  if (err == StorageError::STORAGE_ERROR_NOT_READY) {
    this->defer([this]() { this->save_open_(); });
  } else if (err != StorageError::STORAGE_ERROR_OK) {
    this->save_finished_(false);
  }
}

void IRRemotes::save_fill_() {
  const Remote &remote = this->state_->remotes[this->job_index_];
  char *out = reinterpret_cast<char *>(this->buffer_);
  size_t len = 0;
  if (!this->base_written_ && remote.detected) {
    len += static_cast<size_t>(std::snprintf(out, CHUNK, "\t%" PRIu32 "\t@%u,%u,0,%u\n", this->carrier_,
                                             static_cast<unsigned>(remote.base.protocol), remote.base.address,
                                             remote.base.bits));
  }
  this->base_written_ = true;
  while (this->save_button_ < remote.buttons.size()) {
    const Button &button = remote.buttons[this->save_button_];
    if (!this->head_written_) {
      if (CHUNK - len < HEAD_ROOM)
        break;
      len += static_cast<size_t>(
          std::snprintf(out + len, CHUNK - len, "%s\t%" PRIu32 "\t", button.name, button.carrier));
      this->head_written_ = true;
      this->save_timing_ = 0;
    }
    if (button.code.protocol != Protocol::RAW) {
      if (CHUNK - len < HEAD_ROOM)
        break;
      len += static_cast<size_t>(std::snprintf(out + len, CHUNK - len, "@%u,%u,%" PRIu64 ",%u\n",
                                               static_cast<unsigned>(button.code.protocol), button.code.address,
                                               button.code.command, button.code.bits));
      this->head_written_ = false;
      this->save_button_++;
      continue;
    }
    while (this->save_timing_ < button.count && CHUNK - len >= NUMBER_ROOM) {
      const bool last = this->save_timing_ + 1 == button.count;
      len += static_cast<size_t>(std::snprintf(out + len, CHUNK - len, "%" PRId32 "%c",
                                               remote.timings[button.offset + this->save_timing_], last ? '\n' : ','));
      this->save_timing_++;
    }
    if (this->save_timing_ < button.count)
      break;
    this->head_written_ = false;
    this->save_button_++;
  }
  if (len == 0) {
    this->save_close_();
    return;
  }
  const StorageError err = storage::global_storage_worker->write_chunk(
      this->state_->handle, this->buffer_, len, [this](StorageError e) {
        if (e != StorageError::STORAGE_ERROR_OK) {
          this->save_button_ = SIZE_MAX;
          this->defer([this]() { this->save_close_(); });
          return;
        }
        this->defer([this]() { this->save_fill_(); });
      });
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->save_button_ = SIZE_MAX;
    this->save_close_();
  }
}

void IRRemotes::save_close_() {
  State *state = this->state_;
  const bool failed = this->save_button_ == SIZE_MAX;
  const StorageError err = storage::global_storage_worker->end_write(state->handle, [this, state, failed](StorageError) {
    if (failed) {
      this->save_finished_(false);
      return;
    }
    const StorageError removed =
        storage::global_storage_worker->async_remove(state->storage, state->final_rel, [this, state](StorageError) {
          const StorageError renamed = storage::global_storage_worker->async_rename(
              state->storage, state->tmp_rel, state->final_rel,
              [this](StorageError e) { this->save_finished_(e == StorageError::STORAGE_ERROR_OK); });
          if (renamed != StorageError::STORAGE_ERROR_OK)
            this->save_finished_(false);
        });
    if (removed != StorageError::STORAGE_ERROR_OK)
      this->save_finished_(false);
  });
  if (err == StorageError::STORAGE_ERROR_NOT_READY)
    this->defer([this]() { this->save_close_(); });
}

void IRRemotes::save_finished_(bool ok) {
  this->busy_ = false;
  this->release_buffer_();
  if (!ok)
    ESP_LOGW(TAG, "%s not written", this->state_->remotes[this->job_index_].path);
  this->changed_();
  this->defer([this]() { this->load_next_(); });
}

void IRRemotes::transmit_(const Button &button, const PsramVector<int32_t> &timings) {
  auto call = this->transmitters_[this->state_->transmitter]->transmit();
  auto *data = call.get_data();
  if (button.code.protocol != Protocol::RAW) {
    encode_code(data, button.code);
    call.perform();
    return;
  }
  data->set_carrier_frequency(button.carrier);
  data->reserve(button.count);
  for (uint32_t i = 0; i < button.count; i++) {
    const int32_t value = timings[button.offset + i];
    if (value < 0) {
      data->space(static_cast<uint32_t>(-value));
    } else {
      data->mark(static_cast<uint32_t>(value));
    }
  }
  call.perform();
}

bool IRRemotes::send(size_t remote, size_t button) {
  if (remote >= this->remote_count() || this->state_->transmitter >= this->transmitters_.size())
    return false;
  const Remote &target = this->state_->remotes[remote];
  if (!target.loaded || button >= target.buttons.size())
    return false;
  this->transmit_(target.buttons[button], target.timings);
  return true;
}

bool IRRemotes::send(const std::string &remote, const std::string &button) {
  const int index = this->find_remote_(remote.c_str());
  if (index < 0)
    return false;
  const Remote &target = this->state_->remotes[index];
  for (size_t i = 0; i < target.buttons.size(); i++) {
    if (button == target.buttons[i].name)
      return this->send(static_cast<size_t>(index), i);
  }
  return false;
}

bool IRRemotes::send_draft(size_t button) {
  if (this->learn_state_ == LearnState::OFF || this->state_->transmitter >= this->transmitters_.size())
    return false;
  const Remote &draft = this->state_->draft;
  if (button >= draft.buttons.size())
    return false;
  this->transmit_(draft.buttons[button], draft.timings);
  return true;
}

}

#endif
