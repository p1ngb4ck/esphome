#pragma once

#include "esphome/core/defines.h"

#if defined(USE_WEBSERVER_FILE_API) && defined(USE_ESP_IDF)

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/storage/storage.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/components/web_file_api/file_api.h"

#include <string>

namespace esphome::webdav_server {

class WebDavHandler : public Component, public AsyncWebHandler {
 public:
  using Text = std::basic_string<char, std::char_traits<char>, RAMAllocator<char>>;

  void setup() override;
  bool teardown() override;
  void dump_config() override;
  // After web_server (LATE - 1), which creates the server
  float get_setup_priority() const override { return setup_priority::LATE - 2.0f; }

  void set_web_server_base(web_server_base::WebServerBase *base) { this->base_ = base; }
  void set_file_api(web_file_api::WebServerFileApi *api) { this->api_ = api; }
  void set_url_prefix(const char *prefix) { this->prefix_ = prefix; }
  void set_root(const char *root) { this->root_ = root; }

  bool canHandle(AsyncWebServerRequest *request) const override;
  void handleRequest(AsyncWebServerRequest *request) override;

 protected:
  static constexpr size_t PATH_LEN = storage::STORAGE_VFS_PATH_MAX + 1;
  static constexpr size_t LIST_MAX = 512;
  static constexpr size_t PUT_CHUNK = 16384;
  // The storage worker's idle limit of a stream
  static constexpr uint32_t PUT_IDLE_S = 30;

  struct Session {
    bool write{false};
    char root[PATH_LEN]{};
  };
  struct Scratch {
    char url[AsyncWebServerRequest::URL_BUF_SIZE];
    char dest[AsyncWebServerRequest::URL_BUF_SIZE];
    char path[PATH_LEN];
    char other[PATH_LEN];
    char header[AsyncWebServerRequest::URL_BUF_SIZE];
  };

  bool to_vfs_(const Session &session, const char *url, char *out) const;
  void status_(AsyncWebServerRequest *request, int code, const char *status);
  storage::StorageError stat_(const char *path, storage::FileStat *st);
  void options_(AsyncWebServerRequest *request);
  void propfind_(AsyncWebServerRequest *request, const Session &session, Scratch &s);
  void get_(AsyncWebServerRequest *request, Scratch &s, bool head);
  void put_(AsyncWebServerRequest *request, Scratch &s);
  void remove_(AsyncWebServerRequest *request, Scratch &s);
  void mkcol_(AsyncWebServerRequest *request, Scratch &s);
  void copy_move_(AsyncWebServerRequest *request, const Session &session, Scratch &s, bool move);
  void lock_(AsyncWebServerRequest *request, Scratch &s);
  void proppatch_(AsyncWebServerRequest *request, Scratch &s);
  static Text text_();
  static void send_entry_(httpd_req_t *req, const char *href, const storage::FileStat &st, Text &xml);

  web_server_base::WebServerBase *base_{nullptr};
  web_file_api::WebServerFileApi *api_{nullptr};
  const char *prefix_{"/webdav"};
  const char *root_{"/"};
  bool methods_added_{false};
};

}

#endif
