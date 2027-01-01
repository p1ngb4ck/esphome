#include "online_image.h"

#include <strings.h>
#include "esphome/components/runtime_image/image_decoder.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

ESPHOME_LOG_TAG(TAG, "online_image");
static const char *const CONTENT_TYPE_HEADER_NAME = "content-type";
static const char *const ETAG_HEADER_NAME = "etag";
static const char *const IF_NONE_MATCH_HEADER_NAME = "if-none-match";
static const char *const LAST_MODIFIED_HEADER_NAME = "last-modified";
static const char *const IF_MODIFIED_SINCE_HEADER_NAME = "if-modified-since";

namespace esphome::online_image {

// Time one loop pass may spend reading, and decoding a JPEG as it downloads
static constexpr uint32_t PASS_BUDGET_MS = 20;
// Shortest time between two on_download_progress calls
static constexpr uint32_t PROGRESS_INTERVAL_MS = 100;

OnlineImage::OnlineImage(const std::string &url, int width, int height, runtime_image::ImageFormat format,
                         image::ImageType type, image::Transparency transparency, image::Image *placeholder,
                         uint32_t buffer_size, bool is_big_endian)
    : RuntimeImage(format, type, transparency, placeholder, is_big_endian, width, height),
      download_buffer_(buffer_size),
      download_buffer_initial_size_(buffer_size) {
  if (!url.empty())
    this->set_url(url);
}

bool OnlineImage::validate_url_(const std::string &url) {
  if (url.empty()) {
    ESP_LOGE(TAG, "URL is empty");
    return false;
  }
  if (url.length() > 2048) {
    ESP_LOGE(TAG, "URL is too long");
    return false;
  }
#ifdef USE_STORAGE
  // A local storage source is anything without an http(s):// scheme: a bare POSIX path
  // (/sdcard/img.png) or the optional file:// alias. It is resolved at read time.
  if (!url.starts_with("http://") && !url.starts_with("https://")) {
    return true;
  }
#else
  if (!url.starts_with("http://") && !url.starts_with("https://")) {
    ESP_LOGE(TAG, "URL must start with http:// or https:// (local storage paths require the storage component)");
    return false;
  }
#endif
  return true;
}

void OnlineImage::update() {
#ifdef USE_STORAGE_WORKER
  if (this->storage_ != nullptr) {
    ESP_LOGW(TAG, "Image already being updated.");
    return;
  }
  if (this->storage_queued_) {
    if (this->storage_waiting_) {
      this->storage_again_ = true;
      return;
    }
    this->storage_leave_();
  }
#endif
  if (this->is_decoding()) {
    ESP_LOGW(TAG, "Image already being updated.");
    return;
  }

  if (!this->validate_url_(this->url_)) {
    ESP_LOGE(TAG, "Invalid URL: %s", this->url_.c_str());
    this->download_error_callback_.call();
    return;
  }

  // A failed allocation at boot, or while growing the buffer for a JPEG, leaves no download buffer
  if (this->download_buffer_.size() == 0 && this->download_buffer_.resize(this->download_buffer_initial_size_) == 0) {
    // resize() logged the failed allocation
    this->download_error_callback_.call();
    return;
  }

  ESP_LOGD(TAG, "Updating image from %s", this->url_.c_str());

#ifdef USE_STORAGE
  if (!this->url_.starts_with("http://") && !this->url_.starts_with("https://")) {
#ifdef USE_STORAGE_WORKER
    OnlineImage **last = &storage_head_;
    while (*last != nullptr)
      last = &(*last)->storage_after_;
    *last = this;
    this->storage_queued_ = true;
    this->storage_later_ = storage_starting_;
    this->enable_loop();
    storage_next_();
#else
    ESP_LOGE(TAG, "'%s' does not resolve to a mounted storage", this->url_.c_str());
    this->fail_download_();
#endif
    return;
  }
#endif

#ifdef USE_ONLINE_IMAGE_HTTP
  std::vector<http_request::Header> headers;

  // Add caching headers if we have them
  if (!this->etag_.empty()) {
    headers.push_back({IF_NONE_MATCH_HEADER_NAME, this->etag_});
  }
  if (!this->last_modified_.empty()) {
    headers.push_back({IF_MODIFIED_SINCE_HEADER_NAME, this->last_modified_});
  }

  runtime_image::ImageFormat format = this->get_format();
  // Accept: "<mime>,*/*;q=0.8"; 32 covers the longest MIME type plus the suffix
  char accept_header[32];
  snprintf(accept_header, sizeof(accept_header), "%s,*/*;q=0.8", runtime_image::get_mime_type_for_format(format));
  headers.push_back({"Accept", accept_header});

  // User headers last so they can override any of the above
  for (auto &header : this->request_headers_) {
    headers.push_back(http_request::Header{header.first, header.second.value()});
  }

  this->downloader_ =
      this->parent_->get(this->url_, headers, {ETAG_HEADER_NAME, LAST_MODIFIED_HEADER_NAME, CONTENT_TYPE_HEADER_NAME});
  if (this->downloader_ == nullptr) {
    ESP_LOGE(TAG, "Download failed.");
    this->end_connection_();
    this->download_error_callback_.call();
    return;
  }

  int http_code = this->downloader_->status_code;
  if (http_code == HTTP_CODE_NOT_MODIFIED) {
    // Image hasn't changed on server. Skip download.
    ESP_LOGI(TAG, "Server returned HTTP 304 (Not Modified). Download skipped.");
    this->end_connection_();
    this->download_finished_callback_.call(true);
    return;
  }
  if (http_code != HTTP_CODE_OK) {
    ESP_LOGE(TAG, "HTTP result: %d", http_code);
    this->end_connection_();
    this->download_error_callback_.call();
    return;
  }

  ESP_LOGD(TAG, "Starting download");
  size_t total_size = this->downloader_->content_length;
  ESP_LOGV(TAG, "Content-Length: %zu", total_size);

  if (format == runtime_image::AUTO) {
    // Try to auto-detect format from Content-Type header
    auto content_type = this->downloader_->get_response_header(CONTENT_TYPE_HEADER_NAME);
    ESP_LOGV(TAG, "Content-Type: %s", content_type.c_str());
    auto mime_format = esphome::runtime_image::get_format_for_mime_type(content_type.c_str());
    if (mime_format.has_value()) {
      format = *mime_format;
    } else {
      if (content_type.empty()) {
        ESP_LOGE(TAG, "Server sent no Content-Type header; cannot determine image format. Set `format:` explicitly");
      } else if (str_contains_ignore_case(content_type.c_str(), "image/")) {
        ESP_LOGE(TAG, "Image format '%s' not supported.", content_type.c_str());
      } else {
        ESP_LOGE(TAG, "Server did not return an image (Content-Type: '%s')", content_type.c_str());
      }
      this->end_connection_();
      this->download_error_callback_.call();
      return;
    }
  }
  ESP_LOGD(TAG, "Using image format: %s", LOG_STR_ARG(runtime_image::get_format_name(format)));

  // Initialize decoder with the known format
  if (!this->begin_decode(total_size, format)) {
    ESP_LOGE(TAG, "Failed to initialize decoder for format %s", LOG_STR_ARG(runtime_image::get_format_name(format)));
    this->end_connection_();
    this->download_error_callback_.call();
    return;
  }

  // A JPEG of known size is decoded as it arrives, so the download buffer only has to hold its headers.
  // Otherwise the decoder needs the complete image in the buffer.
  this->streaming_ = total_size > 0 && total_size <= INT32_MAX && this->decoder_supports_source();
  this->stream_started_ = false;
  this->source_.reset();
  if (!this->streaming_ && format == runtime_image::JPEG && total_size > this->download_buffer_.size() &&
      this->download_buffer_.resize(total_size) == 0) {
    // resize() logged the failed allocation; the next update() allocates the configured buffer again
    this->end_connection_();
    this->download_error_callback_.call();
    return;
  }

  ESP_LOGI(TAG, "Downloading image (Size: %zu)", total_size);
  this->start_time_ = millis();
  this->last_data_time_ = this->start_time_;
  this->download_started_callback_.call();
  this->report_progress_(true);
  this->enable_loop();
#endif  // USE_ONLINE_IMAGE_HTTP
}

void OnlineImage::loop() {
#ifdef USE_STORAGE_WORKER
  if (this->storage_queued_) {
    this->storage_loop_();
    return;
  }
#endif
  if (!this->is_decoding()) {
    // Not decoding at the moment => nothing to do.
    this->disable_loop();
    return;
  }

#ifdef USE_ONLINE_IMAGE_HTTP
  if (!this->downloader_) {
    ESP_LOGE(TAG, "Downloader not instantiated; cannot download");
    this->end_connection_();
    this->download_error_callback_.call();
    return;
  }

  if (this->streaming_) {
    this->loop_stream_();
    return;
  }

  // Check if download is complete — use decoder's format-specific completion check
  // to handle both known content-length and chunked transfer encoding
  if (this->is_decode_finished() || (this->downloader_->content_length > 0 &&
                                     this->downloader_->get_bytes_read() >= this->downloader_->content_length &&
                                     this->download_buffer_.unread() == 0)) {
    this->finish_download_();
    return;
  }

  // Download and decode more data
  if (this->download_buffer_.free_capacity() > 0) {
    const uint32_t now = App.get_loop_component_start_time();
    size_t received = 0;
    int len;
    do {
      len = this->downloader_->read(this->download_buffer_.append(),
                                    std::min(this->download_buffer_.free_capacity(), READ_CHUNK));
      if (len <= 0)
        break;
      this->download_buffer_.write(len);
      received += len;
    } while (this->download_buffer_.free_capacity() != 0 && millis() - now < PASS_BUDGET_MS);

    if (received > 0) {
      this->last_data_time_ = now;
      this->report_progress_(false);

      // Feed data to decoder
      auto consumed = this->feed_data(this->download_buffer_.data(), this->download_buffer_.unread());

      if (consumed < 0) {
        ESP_LOGE(TAG, "Error decoding image: %s", esphome::runtime_image::decode_error_to_string(consumed));
        this->end_connection_();
        this->download_error_callback_.call();
        return;
      }

      if (consumed > 0) {
        this->download_buffer_.read(consumed);
      }
    } else if (len < 0) {
      ESP_LOGE(TAG, "Error downloading image: %d", len);
      this->end_connection_();
      this->download_error_callback_.call();
      return;
    } else {
      // Nothing new arrived. The decoder works for a limited time per call, so it may still have data to use.
      if (this->download_buffer_.unread() != 0) {
        auto consumed = this->feed_data(this->download_buffer_.data(), this->download_buffer_.unread());
        if (consumed < 0) {
          ESP_LOGE(TAG, "Error decoding image: %s", esphome::runtime_image::decode_error_to_string(consumed));
          this->end_connection_();
          this->download_error_callback_.call();
          return;
        }
        if (consumed > 0) {
          this->download_buffer_.read(consumed);
          this->last_data_time_ = App.get_loop_component_start_time();
          return;
        }
      }
      if (this->downloader_->is_read_complete()) {
        // The response has ended, so data left in the buffer can never be completed
        size_t unread = this->download_buffer_.unread();
        if (unread == 0 && this->downloader_->get_bytes_read() > 0) {
          // A decoder that knows where its image ends can tell it was cut off
          if (this->is_decode_finished() || !this->decoder_knows_end()) {
            this->finish_download_();
            return;
          }
          ESP_LOGE(TAG, "Download ended before the image was complete");
        } else if (unread == 0) {
          ESP_LOGE(TAG, "Server sent an empty response");
        } else {
          ESP_LOGE(TAG, "Download ended with %zu bytes the decoder could not use", unread);
        }
        this->end_connection_();
        this->download_error_callback_.call();
        return;
      } else if (App.get_loop_component_start_time() - this->last_data_time_ >= this->parent_->get_timeout()) {
        // ESP-IDF keeps returning 0 after the server closes the connection early
        ESP_LOGE(TAG, "No data received for %" PRIu32 " ms", this->parent_->get_timeout());
        this->end_connection_();
        this->download_error_callback_.call();
        return;
      }
    }
  } else {
    // Buffer is full, need to decode some data first
    auto consumed = this->feed_data(this->download_buffer_.data(), this->download_buffer_.unread());
    if (consumed > 0) {
      this->last_data_time_ = App.get_loop_component_start_time();
      this->download_buffer_.read(consumed);
    } else if (consumed < 0) {
      ESP_LOGE(TAG, "Decode error with full buffer: %d", consumed);
      this->end_connection_();
      this->download_error_callback_.call();
      return;
    } else if (App.get_loop_component_start_time() - this->last_data_time_ >= this->parent_->get_timeout()) {
      // The decoder needs more data than the buffer can hold, so it can never make progress. The
      // no-data timeout gives a decoder that only had to wait the chance to show otherwise.
      ESP_LOGE(TAG, "Image does not fit in the %zu byte download buffer; increase buffer_size",
               this->download_buffer_.size());
      this->end_connection_();
      this->download_error_callback_.call();
      return;
    }
  }
#endif  // USE_ONLINE_IMAGE_HTTP
}

#ifdef USE_ONLINE_IMAGE_HTTP
void OnlineImage::loop_stream_() {
  const uint32_t now = App.get_loop_component_start_time();
  const size_t total = this->downloader_->content_length;
  if (this->stream_started_)
    this->source_.compact();

  if (this->downloader_->get_bytes_read() < total) {
    if (this->download_buffer_.free_capacity() == 0) {
      // compact() already ran, so a full buffer means the decoder read nothing in the last pass
      if (now - this->last_data_time_ >= this->parent_->get_timeout()) {
        ESP_LOGE(TAG, "Image does not fit in the %zu byte download buffer; increase buffer_size",
                 this->download_buffer_.size());
        this->fail_download_();
        return;
      }
    } else {
      int len;
      do {
        len = this->downloader_->read(this->download_buffer_.append(),
                                      std::min(this->download_buffer_.free_capacity(), READ_CHUNK));
        if (len <= 0)
          break;
        this->last_data_time_ = now;
        this->download_buffer_.write(len);
        this->report_progress_(false);
      } while (this->downloader_->get_bytes_read() < total && this->download_buffer_.free_capacity() != 0 &&
               millis() - now < PASS_BUDGET_MS);
      if (len < 0) {
        ESP_LOGE(TAG, "Error downloading image: %d", len);
        this->fail_download_();
        return;
      } else if (now - this->last_data_time_ >= this->parent_->get_timeout()) {
        ESP_LOGE(TAG, "No data received for %" PRIu32 " ms", this->parent_->get_timeout());
        this->fail_download_();
        return;
      }
    }
  }
  const bool arrived = this->downloader_->get_bytes_read() >= total;

  if (!this->stream_started_) {
    // The decoder reads the headers when it opens the image, so wait until they are in the buffer
    if (!arrived && this->download_buffer_.free_capacity() != 0)
      return;
    const int err = this->begin_source(&this->source_);
    if (err != 0) {
      // Headers cut short by a full buffer fail to parse, or make the decoder seek past the buffer. Such an image
      // still decodes once it is all in memory, as it did before JPEG images were decoded as they download.
      if (!arrived && (err == runtime_image::DECODE_ERROR_INVALID_TYPE || err == runtime_image::DECODE_ERROR_READ)) {
        ESP_LOGW(TAG,
                 "The image headers do not fit the %zu byte download buffer, so the whole image is downloaded "
                 "before it is decoded; increase buffer_size to decode it as it downloads",
                 this->download_buffer_.size());
        // grow() logs a failed allocation
        if (this->download_buffer_.grow(total)) {
          this->streaming_ = false;
        } else {
          this->fail_download_();
        }
        return;
      }
      ESP_LOGE(TAG, "Error decoding image: %s", runtime_image::decode_error_to_string(err));
      this->fail_download_();
      return;
    }
    this->source_.set_keep_read(false);
    this->stream_started_ = true;
    // Opening the image and allocating its buffer is enough for one pass
    return;
  }

  do {
    const int result = this->decode_step();
    if (result == runtime_image::DECODE_STEP_MORE)
      continue;
    if (result == runtime_image::DECODE_STEP_DONE) {
      this->finish_download_();
    } else if (result == runtime_image::DECODE_STEP_NEED_DATA) {
      if (!arrived)
        return;
      // JPEGDEC only waits for bytes short of the size it was given, so this guards against a hang
      ESP_LOGE(TAG, "Download ended before the image was complete");
      this->fail_download_();
    } else {
      ESP_LOGE(TAG, "Error decoding image: %s", runtime_image::decode_error_to_string(result));
      this->fail_download_();
    }
    return;
  } while (millis() - now < PASS_BUDGET_MS);
}

void OnlineImage::report_progress_(bool force) {
  const uint32_t now = App.get_loop_component_start_time();
  const size_t bytes = this->downloader_->get_bytes_read();
  const size_t total = this->downloader_->content_length;
  // The last bytes are always reported, so a progress bar reaches 100%
  if (!force && now - this->last_progress_time_ < PROGRESS_INTERVAL_MS && (total == 0 || bytes < total))
    return;
  this->last_progress_time_ = now;
  const float progress = total > 0 ? std::min(100.0f, bytes * 100.0f / total) : NAN;
  this->download_progress_callback_.call(progress, bytes);
}
#endif

void OnlineImage::fail_download_() {
  this->end_connection_();
  this->download_error_callback_.call();
}

#ifdef USE_ONLINE_IMAGE_HTTP
void OnlineImage::finish_download_() {
  // Must be read before end_decode() ends the decoding session
  bool decoder_finished = this->is_decode_finished();
  this->end_decode();

  ESP_LOGD(TAG, "Image fully downloaded, %zu bytes in %" PRIu32 " ms", this->downloader_->get_bytes_read(),
           millis() - this->start_time_);

  // Only cache an image the decoder confirmed as complete; otherwise a cut-off image would be kept by 304 responses
  if (decoder_finished) {
    this->etag_ = this->downloader_->get_response_header(ETAG_HEADER_NAME);
    this->last_modified_ = this->downloader_->get_response_header(LAST_MODIFIED_HEADER_NAME);
  } else {
    ESP_LOGW(TAG, "Decoder could not confirm the image is complete; not caching it");
    this->etag_.clear();
    this->last_modified_.clear();
  }

  // Close the connection first, like every other path: an update() started from on_download_finished must not be
  // cancelled by it, nor leave this connection open
  this->end_connection_();
  this->download_finished_callback_.call(false);
}
#endif

void OnlineImage::end_connection_() {
  // Abort any in-progress decode; the decoder object is kept warm for the next decode.
  if (this->is_decoding()) {
    this->abort_decode();
  }
#ifdef USE_STORAGE_WORKER
  if (this->storage_queued_) {
    this->storage_ = nullptr;
    this->storage_offset_ = 0;
    this->storage_size_ = 0;
    this->storage_again_ = false;
    if (!this->storage_waiting_)
      this->storage_close_();
  }
#endif
#ifdef USE_ONLINE_IMAGE_HTTP
  if (this->downloader_) {
    this->downloader_->end();
    this->downloader_ = nullptr;
  }
#endif
  this->download_buffer_.reset();
  this->streaming_ = false;
  this->stream_started_ = false;
  this->disable_loop();
}

void OnlineImage::release() {
  // Clear cache headers
  this->etag_ = "";
  this->last_modified_ = "";

  // End any active connection
  this->end_connection_();
#ifdef USE_STORAGE_WORKER
  // A read under way still writes into the buffer
  this->storage_release_ = this->storage_queued_;
  if (!this->storage_queued_)
#endif
    this->download_buffer_.release();

  // Call parent's release to free the image buffer
  RuntimeImage::release();
}

#ifdef USE_STORAGE_WORKER
OnlineImage *OnlineImage::storage_head_{nullptr};
bool OnlineImage::storage_starting_{false};

void OnlineImage::storage_next_() {
  if (storage_starting_)
    return;
  storage_starting_ = true;
  while (storage_head_ != nullptr && storage_head_->storage_ == nullptr && !storage_head_->storage_waiting_ &&
         !storage_head_->storage_later_)
    storage_head_->storage_start_();
  storage_starting_ = false;
}

void OnlineImage::storage_start_() {
  const char *path = this->url_.c_str();
  if (this->url_.starts_with("file://"))
    path += strlen("file://");
  const char *rel = nullptr;
  if (storage::global_storage_registry == nullptr || storage::global_storage_worker == nullptr ||
      (this->storage_ = storage::global_storage_registry->resolve_path(path, &rel)) == nullptr || rel == nullptr) {
    ESP_LOGE(TAG, "'%s' does not resolve to a mounted storage", path);
    this->fail_download_();
    return;
  }
  auto *stat = RAMAllocator<storage::FileStat>().allocate(1);
  if (stat == nullptr) {
    ESP_LOGE(TAG, "No memory to read '%s'", path);
    this->fail_download_();
    return;
  }
  *stat = storage::FileStat{};
  const std::string name = rel;
  const storage::StorageError err = storage::global_storage_worker->async_stat(
      this->storage_, name.c_str(), stat, [this, name, stat](storage::StorageError e) {
        const bool found = e == storage::StorageError::STORAGE_ERROR_OK && !stat->is_dir;
        const uint64_t size = stat->size;
        RAMAllocator<storage::FileStat>().deallocate(stat, 1);
        if (!this->storage_returned_())
          return;
        if (!found) {
          ESP_LOGE(TAG, "'%s' not found on storage (%s)", name.c_str(), storage::error_to_string(e));
          this->fail_download_();
          return;
        }
        this->storage_size_ = size;
        this->storage_begin_(name);
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    RAMAllocator<storage::FileStat>().deallocate(stat, 1);
    if (this->storage_full_(err))
      return;
    ESP_LOGE(TAG, "'%s' not read (%s)", name.c_str(), storage::error_to_string(err));
    this->fail_download_();
    return;
  }
  this->storage_waiting_ = true;
}

bool OnlineImage::storage_full_(storage::StorageError err) {
  if (err != storage::StorageError::STORAGE_ERROR_NOT_READY || storage::global_storage_worker->is_failed())
    return false;
  this->storage_ = nullptr;
  this->storage_later_ = true;
  return true;
}

void OnlineImage::storage_begin_(const std::string &name) {
  const storage::StorageError err = storage::global_storage_worker->begin_read(
      this->storage_, name.c_str(), &this->storage_stream_, [this, name](storage::StorageError e) {
        this->storage_stream_open_ = e == storage::StorageError::STORAGE_ERROR_OK;
        if (!this->storage_returned_())
          return;
        if (!this->storage_stream_open_) {
          ESP_LOGE(TAG, "Opening '%s' failed (%s)", name.c_str(), storage::error_to_string(e));
          this->fail_download_();
          return;
        }
        this->storage_loop_();
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    if (this->storage_full_(err))
      return;
    ESP_LOGE(TAG, "Opening '%s' failed (%s)", name.c_str(), storage::error_to_string(err));
    this->fail_download_();
    return;
  }
  this->storage_waiting_ = true;
  runtime_image::ImageFormat format = this->get_format();
  if (format == runtime_image::AUTO) {
    const size_t dot = name.rfind('.');
    const char *ext = dot == std::string::npos ? "" : name.c_str() + dot;
    if (strcasecmp(ext, ".jpg") == 0 || strcasecmp(ext, ".jpeg") == 0) {
      format = runtime_image::JPEG;
    } else if (strcasecmp(ext, ".png") == 0) {
      format = runtime_image::PNG;
    } else if (strcasecmp(ext, ".bmp") == 0) {
      format = runtime_image::BMP;
    } else if (strcasecmp(ext, ".qoi") == 0) {
      format = runtime_image::QOI;
    }
  }
  if (!this->begin_decode(this->storage_size_, format)) {
    ESP_LOGE(TAG, "Failed to initialize decoder for format %d", format);
    this->fail_download_();
    return;
  }
  // JPEG requires the complete image in the buffer before decoding
  if (format == runtime_image::JPEG && this->storage_size_ > this->download_buffer_.size() &&
      this->download_buffer_.resize(this->storage_size_) == 0) {
    this->fail_download_();
    return;
  }
  ESP_LOGI(TAG, "Reading image from storage (Size: %llu)", (unsigned long long) this->storage_size_);
  this->start_time_ = millis();
}

// False when the read was cancelled while the worker had it
bool OnlineImage::storage_returned_() {
  this->storage_waiting_ = false;
  if (this->storage_ != nullptr)
    return true;
  this->storage_close_();
  return false;
}

void OnlineImage::storage_close_() {
  if (this->storage_stream_open_) {
    this->storage_stream_open_ = false;
    if (storage::global_storage_worker->end_read(this->storage_stream_, [this](storage::StorageError) {
          this->storage_waiting_ = false;
          this->storage_leave_();
        }) == storage::StorageError::STORAGE_ERROR_OK) {
      this->storage_waiting_ = true;
      return;
    }
  }
  this->storage_leave_();
}

void OnlineImage::storage_leave_() {
  OnlineImage **link = &storage_head_;
  while (*link != nullptr && *link != this)
    link = &(*link)->storage_after_;
  if (*link == this)
    *link = this->storage_after_;
  this->storage_after_ = nullptr;
  this->storage_queued_ = false;
  this->storage_later_ = false;
  const bool again = this->storage_again_;
  const bool release = this->storage_release_;
  this->storage_again_ = false;
  this->storage_release_ = false;
  if (again) {
    this->update();
  } else if (release) {
    this->download_buffer_.release();
  }
  storage_next_();
}

void OnlineImage::storage_loop_() {
  if (this->storage_later_) {
    this->storage_later_ = false;
    storage_next_();
    return;
  }
  if (this->storage_ == nullptr || this->storage_waiting_)
    return;

  // Feed whatever is buffered to the decoder (mirrors the http path)
  bool progressed = false;
  if (this->download_buffer_.unread() > 0) {
    auto consumed = this->feed_data(this->download_buffer_.data(), this->download_buffer_.unread());
    if (consumed < 0) {
      ESP_LOGE(TAG, "Error decoding image: %s", esphome::runtime_image::decode_error_to_string(consumed));
      this->end_connection_();
      this->download_error_callback_.call();
      return;
    }
    if (consumed > 0) {
      this->download_buffer_.read(consumed);
      progressed = true;
    }
  }

  // Completion: everything read AND the decoder consumed the buffer.
  if (this->is_decode_finished() ||
      (this->storage_offset_ >= this->storage_size_ && this->download_buffer_.unread() == 0)) {
    this->end_decode();
    ESP_LOGD(TAG, "Image fully read from storage, %llu bytes in %" PRIu32 " ms",
             (unsigned long long) this->storage_offset_, millis() - this->start_time_);
    // Closed first: an update() started from the callback must not be cancelled
    this->end_connection_();
    this->download_finished_callback_.call(false);
    return;
  }

  // Without room the decoder goes on in the next pass
  const size_t room = static_cast<size_t>(
      std::min<uint64_t>(this->download_buffer_.free_capacity(), this->storage_size_ - this->storage_offset_));
  if (room == 0) {
    if (!progressed) {
      ESP_LOGE(TAG, "The decoder cannot use the last %zu bytes at %llu of %llu", this->download_buffer_.unread(),
               (unsigned long long) this->storage_offset_, (unsigned long long) this->storage_size_);
      this->fail_download_();
    }
    return;
  }
  this->storage_got_ = 0;
  const storage::StorageError err = storage::global_storage_worker->read_chunk(
      this->storage_stream_, this->download_buffer_.append(), room, &this->storage_got_,
      [this](storage::StorageError e) {
        if (!this->storage_returned_())
          return;
        if (e != storage::StorageError::STORAGE_ERROR_OK || this->storage_got_ == 0) {
          ESP_LOGE(TAG, "Storage read failed at %llu (%s)", (unsigned long long) this->storage_offset_,
                   e != storage::StorageError::STORAGE_ERROR_OK ? storage::error_to_string(e) : "truncated");
          this->fail_download_();
          return;
        }
        this->storage_offset_ += this->storage_got_;
        this->download_buffer_.write(this->storage_got_);
        this->storage_loop_();
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG, "Storage read failed (%s)", storage::error_to_string(err));
    this->fail_download_();
    return;
  }
  this->storage_waiting_ = true;
}
#endif  // USE_STORAGE_WORKER

}  // namespace esphome::online_image
