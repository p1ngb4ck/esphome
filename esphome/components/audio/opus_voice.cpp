#include "opus_voice.h"

#ifdef USE_ESP32

#include "audio_codec.h"

namespace esphome::audio {

static const AudioCodecInfo *acquire_voice() {
  const AudioCodecInfo *codec = audio_codec_acquire(AudioFileType::OPUS);
  if (codec != nullptr && codec->voice == nullptr) {
    audio_codec_release(AudioFileType::OPUS);
    return nullptr;
  }
  return codec;
}

bool opus_voice_available() {
  const AudioCodecInfo *codec = acquire_voice();
  if (codec == nullptr)
    return false;
  audio_codec_release(AudioFileType::OPUS);
  return true;
}

bool OpusVoiceEncoder::start(uint32_t sample_rate, uint8_t channels, uint32_t frame_ms, int32_t bitrate,
                             int complexity, bool fec, bool mono) {
  this->stop();
  const AudioCodecInfo *codec = acquire_voice();
  if (codec == nullptr)
    return false;
  void *encoder = codec->voice->encoder_create(sample_rate, channels, bitrate, complexity, fec, mono);
  if (encoder == nullptr) {
    audio_codec_release(AudioFileType::OPUS);
    return false;
  }
  this->codec_ = codec;
  this->encoder_ = encoder;
  this->channels_ = channels;
  this->frame_samples_ = sample_rate * frame_ms / 1000;
  return true;
}

void OpusVoiceEncoder::stop() {
  if (this->encoder_ == nullptr)
    return;
  this->codec_->voice->encoder_destroy(this->encoder_);
  this->encoder_ = nullptr;
  this->codec_ = nullptr;
  audio_codec_release(AudioFileType::OPUS);
}

int32_t OpusVoiceEncoder::lookahead() const {
  if (this->encoder_ == nullptr)
    return 0;
  return this->codec_->voice->encoder_lookahead(this->encoder_);
}

int OpusVoiceEncoder::encode(const int16_t *pcm, uint8_t *out, size_t out_max) {
  if (this->encoder_ == nullptr || !audio_codec_registered(this->codec_))
    return -1;
  return this->codec_->voice->encoder_encode(this->encoder_, pcm, this->frame_samples_, out, out_max);
}

bool OpusVoiceDecoder::start(uint32_t sample_rate, uint8_t channels) {
  this->stop();
  const AudioCodecInfo *codec = acquire_voice();
  if (codec == nullptr)
    return false;
  void *decoder = codec->voice->decoder_create(sample_rate, channels);
  if (decoder == nullptr) {
    audio_codec_release(AudioFileType::OPUS);
    return false;
  }
  this->codec_ = codec;
  this->decoder_ = decoder;
  return true;
}

void OpusVoiceDecoder::stop() {
  if (this->decoder_ == nullptr)
    return;
  this->codec_->voice->decoder_destroy(this->decoder_);
  this->decoder_ = nullptr;
  this->codec_ = nullptr;
  audio_codec_release(AudioFileType::OPUS);
}

int OpusVoiceDecoder::decode(const uint8_t *payload, size_t len, int16_t *pcm, size_t max_samples, bool fec) {
  if (this->decoder_ == nullptr || !audio_codec_registered(this->codec_))
    return -1;
  return this->codec_->voice->decoder_decode(this->decoder_, payload, len, pcm, max_samples, fec);
}

int OpusVoiceDecoder::conceal(int16_t *pcm, size_t samples) {
  if (this->decoder_ == nullptr || !audio_codec_registered(this->codec_))
    return -1;
  return this->codec_->voice->decoder_decode(this->decoder_, nullptr, 0, pcm, samples, false);
}

}

#endif
