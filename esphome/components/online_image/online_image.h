#pragma once

#include "download_buffer.h"
#include "esphome/components/display/display.h"
#include "esphome/components/runtime_image/runtime_image.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

#ifdef USE_ONLINE_IMAGE_HTTP
#include "esphome/components/http_request/http_request.h"
#endif

#ifdef USE_STORAGE_WORKER
#include "esphome/components/storage/storage_worker.h"
#endif

namespace esphome::online_image {

using t_http_codes = enum {
  HTTP_CODE_OK = 200,
  HTTP_CODE_NOT_MODIFIED = 304,
  HTTP_CODE_NOT_FOUND = 404,
};

/// Largest download read(). A read() blocks until it has every byte it asked for, so this bounds how long one loop
/// pass waits on a slow link.
static constexpr size_t READ_CHUNK = 1460;

/**
 * @brief Download an image from a given URL, and decode it using the specified decoder.
 * The image will then be stored in a buffer, so that it can be re-displayed without the
 * need to re-download or re-decode.
 */
class OnlineImage final : public PollingComponent,
                          public runtime_image::RuntimeImage
#ifdef USE_ONLINE_IMAGE_HTTP
    ,
                          public Parented<esphome::http_request::HttpRequestComponent>
#endif
{
 public:
  /**
   * @brief Construct a new OnlineImage object.
   *
   * @param url URL to download the image from.
   * @param width Desired width of the target image area.
   * @param height Desired height of the target image area.
   * @param format Format that the image is encoded in (@see runtime_image::ImageFormat).
   * @param type The pixel format for the image.
   * @param transparency The transparency type for the image.
   * @param placeholder Optional placeholder image to show while loading.
   * @param buffer_size Size of the buffer used to download the image.
   * @param is_big_endian Whether the image is stored in big-endian format.
   */
  OnlineImage(const std::string &url, int width, int height, runtime_image::ImageFormat format, image::ImageType type,
              image::Transparency transparency, image::Image *placeholder, uint32_t buffer_size,
              bool is_big_endian = false);

  void setup() override {
    if (this->display_client_ != nullptr)
      this->set_fixed_size_(this->display_client_->get_view_width(), this->display_client_->get_view_height());
  }
  void set_display_client(display::DisplayClient *client) { this->display_client_ = client; }
  void update() override;
  /** Download now when `update` is true (the `update` flag of `online_image.set_url`). */
  void update_if(bool update) {
    if (update)
      this->update();
  }
  void loop() override;
  /// True from update() until the image is shown or failed
  bool is_loading() const {
#ifdef USE_STORAGE_WORKER
    if (this->storage_ != nullptr || (this->storage_queued_ && (!this->storage_waiting_ || this->storage_again_)))
      return true;
#endif
    return this->is_decoding();
  }
#ifdef USE_STORAGE_WORKER
  bool teardown() override {
    this->end_connection_();
    return !this->storage_queued_ || !package_stopping;
  }
#endif

  /** Set the URL to download the image from. */
  void set_url(const std::string &url) {
    if (this->validate_url_(url)) {
      this->url_ = url;
    }
    this->etag_ = "";
    this->last_modified_ = "";
  }

  /** Add the request header */
  template<typename V> void add_request_header(const std::string &header, V value) {
    this->request_headers_.push_back(std::pair<std::string, TemplatableValue<std::string>>(header, value));
  }

  /**
   * Release the buffer storing the image. The image will need to be downloaded again
   * to be able to be displayed.
   */
  void release();

  /// Called when the server has accepted the request and the image starts to download
  template<typename F> void add_on_download_started_callback(F &&callback) {
    this->download_started_callback_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_finished_callback(F &&callback) {
    this->download_finished_callback_.add(std::forward<F>(callback));
  }
  /// Called with the percentage downloaded (NAN when the server did not send the size) and the bytes read so far
  template<typename F> void add_on_progress_callback(F &&callback) {
    this->download_progress_callback_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_error_callback(F &&callback) {
    this->download_error_callback_.add(std::forward<F>(callback));
  }

 protected:
  display::DisplayClient *display_client_{nullptr};
  bool validate_url_(const std::string &url);
  void end_connection_();
  void fail_download_();
#ifdef USE_ONLINE_IMAGE_HTTP
  void finish_download_();
  /// loop() for a JPEG that is decoded as it downloads
  void loop_stream_();
  /// Reports download progress, at most every PROGRESS_INTERVAL_MS unless force is set
  void report_progress_(bool force);
#endif

  CallbackManager<void(bool)> download_finished_callback_{};
  CallbackManager<void()> download_error_callback_{};
  LazyCallbackManager<void()> download_started_callback_{};
  LazyCallbackManager<void(float, size_t)> download_progress_callback_{};

#ifdef USE_ONLINE_IMAGE_HTTP
  std::shared_ptr<http_request::HttpContainer> downloader_{nullptr};
#endif
#ifdef USE_STORAGE_WORKER
  // One image reads at a time, the others wait in this list
  static OnlineImage *storage_head_;
  static bool storage_starting_;
  static void storage_next_();
  void storage_start_();
  void storage_begin_(const std::string &name);
  void storage_loop_();
  bool storage_full_(storage::StorageError err);
  bool storage_returned_();
  void storage_close_();
  void storage_leave_();
  OnlineImage *storage_after_{nullptr};
  storage::PathStorage *storage_{nullptr};
  storage::StreamHandle storage_stream_{};
  uint64_t storage_offset_{0};
  uint64_t storage_size_{0};
  size_t storage_got_{0};
  bool storage_queued_{false};
  bool storage_waiting_{false};
  bool storage_stream_open_{false};
  bool storage_again_{false};
  bool storage_release_{false};
  // Begins in the next pass: another start under way, or no free worker slot
  bool storage_later_{false};
#endif
  DownloadBuffer download_buffer_;
  DownloadSource source_{download_buffer_};
  /**
   * This is the *initial* size of the download buffer, not the current size.
   * The download buffer can be resized at runtime; the download_buffer_initial_size_
   * will *not* change even if the download buffer has been resized.
   */
  size_t download_buffer_initial_size_;

  std::string url_;

  std::vector<std::pair<std::string, TemplatableValue<std::string>>> request_headers_;

  /**
   * The value of the ETag HTTP header provided in the last response.
   */
  std::string etag_;
  /**
   * The value of the Last-Modified HTTP header provided in the last response.
   */
  std::string last_modified_;

  uint32_t start_time_{0};
  uint32_t last_data_time_{0};
  uint32_t last_progress_time_{0};
  bool streaming_{false};       // The decoder reads the download itself, as it arrives
  bool stream_started_{false};  // The decoder has read the headers
};

}  // namespace esphome::online_image
