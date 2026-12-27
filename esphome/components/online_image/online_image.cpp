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
    if (!this->start_storage_read_()) {
      this->end_connection_();
      this->download_error_callback_.call();
      return;
    }
    runtime_image::ImageFormat format = this->get_format();
    if (format == runtime_image::AUTO) {
      const size_t dot = this->url_.rfind('.');
      const char *ext = dot == std::string::npos ? "" : this->url_.c_str() + dot;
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
      this->end_connection_();
      this->download_error_callback_.call();
      return;
    }
    // JPEG requires the complete image in the buffer before decoding — same rule as http
    if (format == runtime_image::JPEG && this->storage_size_ > this->download_buffer_.size() &&
        this->download_buffer_.resize(this->storage_size_) == 0) {
      this->end_connection_();
      this->download_error_callback_.call();
      return;
    }
    ESP_LOGI(TAG, "Reading image from storage (Size: %llu)", (unsigned long long) this->storage_size_);
    this->start_time_ = millis();
    this->enable_loop();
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
  if (!this->is_decoding()) {
    // Not decoding at the moment => nothing to do.
    this->disable_loop();
    return;
  }

#ifdef USE_STORAGE
  if (this->storage_ != nullptr) {
    this->storage_loop_();
    return;
  }
#endif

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

void OnlineImage::fail_download_() {
  this->end_connection_();
  this->download_error_callback_.call();
}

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

void OnlineImage::end_connection_() {
  // Abort any in-progress decode; the decoder object is kept warm for the next decode.
  if (this->is_decoding()) {
    this->abort_decode();
  }
#ifdef USE_STORAGE
  if (this->storage_ != nullptr) {
    if (this->storage_handle_ != nullptr) {
      static_cast<storage::FilesystemStorage *>(this->storage_)->close(this->storage_handle_);
      this->storage_handle_ = nullptr;
    }
    this->storage_ = nullptr;
    this->storage_path_.clear();
    this->storage_offset_ = 0;
    this->storage_size_ = 0;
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
  this->download_buffer_.release();

  // Call parent's release to free the image buffer
  RuntimeImage::release();
}

#ifdef USE_STORAGE
bool OnlineImage::start_storage_read_() {
  const char *path = this->url_.c_str();
  if (this->url_.starts_with("file://"))  // optional alias prefix
    path += strlen("file://");
  const char *rel = nullptr;
  if (storage::global_storage_registry == nullptr ||
      (this->storage_ = storage::global_storage_registry->resolve_path(path, &rel)) == nullptr || rel == nullptr) {
    ESP_LOGE(TAG, "'%s' does not resolve to a mounted storage", path);
    this->storage_ = nullptr;
    return false;
  }
  storage::FileStat st;
  storage::StorageError serr = this->storage_->stat(rel, &st);
  if (serr != storage::StorageError::STORAGE_ERROR_OK || st.is_dir) {
    ESP_LOGE(TAG, "'%s' not found on storage (%s)", path, storage::error_to_string(serr));
    this->storage_ = nullptr;
    return false;
  }
  this->storage_size_ = st.size;
  this->storage_offset_ = 0;
  if (this->storage_->get_storage_type() == storage::StorageType::STORAGE_TYPE_FILESYSTEM) {
    auto *fs = static_cast<storage::FilesystemStorage *>(this->storage_);
    serr = fs->open(rel, this->storage_handle_, storage::OpenMode::OPEN_MODE_READ);
    if (serr != storage::StorageError::STORAGE_ERROR_OK) {
      ESP_LOGE(TAG, "Opening '%s' failed (%s)", path, storage::error_to_string(serr));
      this->storage_ = nullptr;
      this->storage_handle_ = nullptr;
      return false;
    }
  } else if (this->storage_->get_storage_type() == storage::StorageType::STORAGE_TYPE_NETWORK) {
    this->storage_path_ = rel;  // owned copy — rel points into resolver scratch
  } else {
    ESP_LOGE(TAG, "Storage type of '%s' does not support streaming reads", path);
    this->storage_ = nullptr;
    return false;
  }
  return true;
}

void OnlineImage::storage_loop_() {
  // Completion: everything read AND the decoder consumed the buffer.
  if (this->is_decode_finished() ||
      (this->storage_offset_ >= this->storage_size_ && this->download_buffer_.unread() == 0)) {
    this->end_decode();
    ESP_LOGD(TAG, "Image fully read from storage, %llu bytes in %" PRIu32 " ms",
             (unsigned long long) this->storage_offset_, millis() - this->start_time_);
    this->download_finished_callback_.call(false);
    this->end_connection_();
    return;
  }

  size_t available = this->download_buffer_.free_capacity();
  if (available > 0 && this->storage_offset_ < this->storage_size_) {
    available = std::min(available, this->download_buffer_initial_size_);
    size_t received = 0;
    storage::StorageError serr;
    if (this->storage_handle_ != nullptr) {
      serr = static_cast<storage::FilesystemStorage *>(this->storage_)
                 ->read(this->storage_handle_, this->download_buffer_.append(), available, &received);
    } else {
      serr = static_cast<storage::NetworkStorage *>(this->storage_)
                 ->read_chunk(this->storage_path_.c_str(), this->download_buffer_.append(), this->storage_offset_,
                              available, &received);
    }
    if (serr != storage::StorageError::STORAGE_ERROR_OK) {
      ESP_LOGE(TAG, "Storage read failed (%s)", storage::error_to_string(serr));
      this->end_connection_();
      this->download_error_callback_.call();
      return;
    }
    this->storage_offset_ += received;
    if (received > 0) {
      this->download_buffer_.write(received);
    }
  }

  // Feed whatever is buffered to the decoder (mirrors the http path)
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
    }
  }
}
#endif  // USE_STORAGE

}  // namespace esphome::online_image
