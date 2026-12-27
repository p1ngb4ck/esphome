#include "audio_codec.h"

#ifdef USE_ESP32

#include "esphome/core/log.h"

#include <atomic>
#include <new>

namespace esphome::audio {

static const char *const TAG = "audio.codec";

static const uint8_t SLOT_COUNT = static_cast<uint8_t>(AudioFileType::WAV) + 1;

struct CodecSlot {
  std::atomic<const AudioCodecInfo *> info;
  std::atomic<uint32_t> users;
};

static std::atomic<CodecSlot *> slots{nullptr};

static CodecSlot *slot_of(AudioFileType type) {
  CodecSlot *table = slots.load();
  const uint8_t index = static_cast<uint8_t>(type);
  if (table == nullptr || index == 0 || index >= SLOT_COUNT)
    return nullptr;
  return &table[index];
}

bool audio_codec_register(const AudioCodecInfo *info) {
  if (info == nullptr || info->create == nullptr)
    return false;
  const uint8_t index = static_cast<uint8_t>(info->type);
  if (index == 0 || index >= SLOT_COUNT)
    return false;
  CodecSlot *table = slots.load();
  if (table == nullptr) {
    table = RAMAllocator<CodecSlot>().allocate(SLOT_COUNT);
    if (table == nullptr)
      return false;
    for (uint8_t i = 0; i < SLOT_COUNT; i++) {
      CodecSlot *slot = new (&table[i]) CodecSlot;
      slot->info.store(nullptr);
      slot->users.store(0);
    }
    slots.store(table);
  }
  CodecSlot &slot = table[index];
  if (slot.info.load() != nullptr || slot.users.load() != 0)
    return false;
  slot.info.store(info);
  return true;
}

void audio_codec_unregister(const AudioCodecInfo *info) {
  if (info == nullptr)
    return;
  CodecSlot *slot = slot_of(info->type);
  if (slot == nullptr)
    return;
  const AudioCodecInfo *expected = info;
  slot->info.compare_exchange_strong(expected, nullptr);
}

bool audio_codec_available(AudioFileType type) {
  CodecSlot *slot = slot_of(type);
  return slot != nullptr && slot->info.load() != nullptr;
}

bool audio_codec_in_use(AudioFileType type) {
  CodecSlot *slot = slot_of(type);
  return slot != nullptr && slot->users.load() != 0;
}

const AudioCodecInfo *audio_codec_acquire(AudioFileType type) {
  CodecSlot *slot = slot_of(type);
  if (slot == nullptr || slot->info.load() == nullptr)
    return nullptr;
  slot->users.fetch_add(1);
  const AudioCodecInfo *info = slot->info.load();
  if (info == nullptr)
    slot->users.fetch_sub(1);
  return info;
}

void audio_codec_release(AudioFileType type) {
  CodecSlot *slot = slot_of(type);
  if (slot != nullptr)
    slot->users.fetch_sub(1);
}

bool audio_codec_registered(const AudioCodecInfo *info) {
  if (info == nullptr)
    return false;
  CodecSlot *slot = slot_of(info->type);
  return slot != nullptr && slot->info.load() == info;
}

CallbackManager<void(AudioFileType, bool *)> &audio_codec_leave_callbacks() {
  static CallbackManager<void(AudioFileType, bool *)> callbacks;
  return callbacks;
}

static bool codec_busy(AudioFileType type) {
  bool busy = audio_codec_in_use(type);
  audio_codec_leave_callbacks().call(type, &busy);
  return busy;
}

void AudioCodec::setup() {
  if (!audio_codec_register(this->info_)) {
    ESP_LOGE(TAG, "%s decoder not registered", audio_file_type_to_string(this->info_->type));
    this->mark_failed();
    return;
  }
  this->registered_ = true;
  note_registration(&AudioCodec::undo_, this, nullptr, nullptr);
}

bool AudioCodec::teardown() {
  if (!this->registered_)
    return true;
  audio_codec_unregister(this->info_);
  if (codec_busy(this->info_->type))
    return false;
  this->registered_ = false;
  return true;
}

void AudioCodec::undo_(void *target, void *first, void *second) {
  auto *self = static_cast<AudioCodec *>(target);
  if (!self->registered_)
    return;
  audio_codec_unregister(self->info_);
  if (codec_busy(self->info_->type) && retry_registration_undo())
    return;
  self->registered_ = false;
}

}

#endif
