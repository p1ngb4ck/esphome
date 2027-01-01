#pragma once

#include "esphome/core/defines.h"

#ifdef USE_USB_WIFI

#include "esphome/components/network/ip_address.h"
#include "esphome/components/usb_host/usb_host.h"
#include "esphome/core/automation.h"
#ifdef USE_TEXT
#include "esphome/components/text/text.h"
#endif
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/lock_free_queue.h"
#include "esphome/core/static_task.h"

#include "rtl_chip.h"
#include "rtl_regs.h"

#include "esp_event.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <atomic>
#include <cstdint>

#ifdef USE_STORAGE_WORKER
#include "esphome/components/storage/storage.h"
#include "esphome/components/storage/storage_worker.h"
#endif

namespace esphome::usb_wifi {

class USBWifi;

struct DataXfer {
  usb_transfer_t *xfer{nullptr};
  std::atomic<uint8_t> state{0};
  USBWifi *owner{nullptr};
};

struct NetifGlue {
  esp_netif_driver_base_t base;
  USBWifi *owner;
};

struct QueuedFrame {
  uint16_t length;
  int8_t rssi;
  bool eapol;
  uint8_t report;
  uint8_t data[];
};

class USBWifi : public usb_host::USBClient, public ChipBus {
 public:
  USBWifi(uint16_t vid, uint16_t pid);

  void setup() override;
  bool teardown() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::ETHERNET; }

  void set_ssid(const char *ssid) { this->ssid_ = ssid; }
  const char *ssid() const { return this->ssid_; }
  bool ssid_taken() const;
  void set_password(const char *password) { this->password_ = password; }
  void set_firmware_path(const char *path) { this->firmware_path_ = path; }
  void set_firmware_folder(const char *path) {
    if (this->firmware_folder_ == nullptr)
      this->firmware_folder_ = RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(FIRMWARE_FOLDER_LEN);
    if (this->firmware_folder_ == nullptr)
      return;
    snprintf(this->firmware_folder_, FIRMWARE_FOLDER_LEN, "%s", path);
    this->firmware_path_ = this->firmware_folder_;
  }

  bool is_connected() const;
  bool link_is_up() const { return this->link_up_.load(std::memory_order_acquire); }
  esp_netif_t *get_esp_netif() const { return this->netif_; }
  network::IPAddresses get_ip_addresses();

  bool bus_read(uint16_t address, uint8_t *data, uint16_t length) override;
  bool bus_write(uint16_t address, const uint8_t *data, uint16_t length) override;

  bool running() const { return !this->stop_requested_.load(std::memory_order_acquire); }
  QueuedFrame *wait_frame(uint32_t timeout_ms);
  void free_frame(QueuedFrame *frame);
  void flush_frames();
  void sleep(uint32_t ms);
  bool send_management(const uint8_t *frame, size_t length);
  bool send_eapol(const uint8_t *eapol, size_t length);
  void set_bss(const uint8_t *bssid, bool qos, bool secured);
  void set_scanning(bool scanning) { this->scanning_.store(scanning, std::memory_order_release); }
  void set_data_open(bool open) { this->data_open_.store(open, std::memory_order_release); }
  void set_encrypted(bool encrypted) { this->encrypted_.store(encrypted, std::memory_order_release); }
  void set_sgi(bool sgi) { this->sgi_.store(sgi, std::memory_order_release); }
  void set_link(bool up);
  void reset_rx_counters(uint64_t group_rsc);
  void set_group_counter(uint64_t group_rsc);
  void note_beacon() { this->last_beacon_.store(millis(), std::memory_order_release); }
  uint32_t last_beacon() const { return this->last_beacon_.load(std::memory_order_acquire); }
  int average_rssi() const { return this->avg_rssi_.load(std::memory_order_acquire); }

 protected:
  static constexpr uint8_t XFER_FREE = 0;
  static constexpr uint8_t XFER_IDLE = 1;
  static constexpr uint8_t XFER_BUSY = 2;
  static constexpr size_t RX_COUNT = 3;
  static constexpr size_t TX_COUNT = 3;
  static constexpr size_t RX_SIZE = 2560;
  static constexpr size_t TX_SIZE = 1600;
  static constexpr size_t MAX_OUT_ENDPOINTS = 3;
  static constexpr size_t CONTROL_SIZE = 8 + 256;
  static constexpr uint32_t WORKER_STACK = 8192;
  static constexpr UBaseType_t WORKER_PRIORITY = 5;
  static constexpr uint8_t TID_COUNT = 9;

  void on_connected() override;
  void on_disconnected() override;
  void disconnect() override;
  bool reports_connection_itself() const override { return true; }
  uint32_t skipped_endpoints_(const usb_device_desc_t *desc, const usb_config_desc_t *config,
                              const usb_intf_desc_t *alt) const override;
  usb_host::MatchTier refine_match_(const usb_host::RoutedDevice &dev, usb_host::MatchTier tier) const override;

  bool parse_descriptors_();
  bool alloc_(DataXfer &x, size_t size, uint8_t ep, usb_transfer_cb_t cb);
  bool submit_(DataXfer &x, size_t length);
  void retire_(DataXfer &x);
  void release_slot_(DataXfer &x);
  DataXfer *take_slot_();
  bool start_data_();
  void stop_data_();

  DataXfer *wait_slot_();

  static void worker_entry_(void *arg);
  void worker_loop_();
  void session_();
  void end_session_();

  static void control_cb_(usb_transfer_t *xfer);
  bool control_(uint8_t request_type, uint16_t address, uint8_t *data, uint16_t length, bool in);

  bool load_firmware_();
  void start_firmware_read_();
  void firmware_stat_done_(bool ok);
  void firmware_read_next_();
  void firmware_read_done_(bool ok);
  void firmware_finish_(bool ok);
  void free_firmware_();

  static void rx_cb_(usb_transfer_t *xfer);
  static void tx_cb_(usb_transfer_t *xfer);
  void handle_rx_(const uint8_t *data, size_t length);
  void dispatch_frame_(const RxFrame &frame);
  void dispatch_management_(const RxFrame &frame, uint8_t subtype);
  void dispatch_data_(const RxFrame &frame, uint16_t fc, uint8_t subtype);
  void deliver_msdu_(const uint8_t *da, const uint8_t *sa, const uint8_t *llc, size_t length, bool eapol_only,
                     int8_t rssi);
  void queue_frame_(const uint8_t *data, size_t length, int8_t rssi, bool eapol, uint8_t report = RX_REPORT_NONE);
  bool replay_check_(uint64_t pn, uint8_t tid, bool group);
  void update_rssi_(int8_t rssi);

  static esp_err_t post_attach_(esp_netif_t *netif, esp_netif_iodriver_handle h);
  static esp_err_t transmit_(void *h, void *buffer, size_t len);
  static void free_rx_buffer_(void *h, void *buffer);
  esp_err_t send_frame_(const uint8_t *frame, size_t len);
  bool submit_data_(DataXfer *slot, const uint8_t *da, const uint8_t *sa, uint16_t ethertype, const uint8_t *payload,
                    size_t length, bool encrypt);
  static void ip_event_handler_(void *arg, esp_event_base_t base, int32_t id, void *data);
  void link_up_actions_();
  void link_down_actions_();
  void hold_(bool held);
  bool held_{false};

  esp_netif_t *netif_{nullptr};
  NetifGlue glue_{};

  StaticTask worker_{};
  TaskHandle_t worker_handle_{nullptr};
  StaticSemaphore_t io_sem_buf_{};
  SemaphoreHandle_t io_sem_{nullptr};
  StaticSemaphore_t fw_sem_buf_{};
  SemaphoreHandle_t fw_sem_{nullptr};
  StaticSemaphore_t tx_sem_buf_{};
  SemaphoreHandle_t tx_sem_{nullptr};
  usb_transfer_t *control_xfer_{nullptr};
  std::atomic<uint32_t> io_sequence_{0};
  std::atomic<bool> io_ok_{false};

  const char *ssid_{""};
  const char *password_{""};
  const char *firmware_path_{""};
  static constexpr size_t FIRMWARE_FOLDER_LEN = 256;
  char *firmware_folder_{nullptr};

  RtlChip *chip_{nullptr};
  uint8_t intf_{0xFF};
  uint8_t in_ep_{0};
  uint16_t in_mps_{0};
  uint8_t out_eps_[MAX_OUT_ENDPOINTS]{};
  uint8_t out_ep_count_{0};
  bool claimed_{false};
  bool started_{false};

  DataXfer rx_[RX_COUNT]{};
  DataXfer tx_[TX_COUNT]{};

  LockFreeQueue<QueuedFrame, 17> frames_{};

  uint8_t pmk_[32]{};
  bool pmk_valid_{false};

  uint8_t *firmware_{nullptr};
  size_t firmware_size_{0};
  size_t firmware_read_{0};
#ifdef USE_STORAGE_WORKER
  storage::StreamHandle firmware_stream_{};
  storage::FileStat *firmware_stat_{nullptr};
  storage::PathStorage *firmware_storage_{nullptr};
  char *firmware_file_{nullptr};
  const char *firmware_relative_{nullptr};
  bool storage_listener_added_{false};
#endif
  size_t firmware_chunk_{0};
  std::atomic<bool> firmware_wanted_{false};
  std::atomic<bool> firmware_ok_{false};

  uint8_t bssid_[6]{};
  std::atomic<bool> session_active_{false};
  std::atomic<bool> session_request_{false};
  std::atomic<bool> stop_requested_{false};
  bool disconnect_pending_{false};
  std::atomic<bool> data_running_{false};
  size_t rx_size_{0};
  std::atomic<bool> scanning_{false};
  std::atomic<bool> data_open_{false};
  std::atomic<bool> encrypted_{false};
  std::atomic<bool> qos_{false};
  std::atomic<bool> secured_{false};
  std::atomic<bool> sgi_{false};
  std::atomic<bool> bss_valid_{false};
  std::atomic<bool> link_up_{false};
  std::atomic<bool> got_ip4_{false};
  std::atomic<bool> got_ip6_{false};
  std::atomic<uint32_t> last_beacon_{0};
  std::atomic<int> avg_rssi_{-70};
  std::atomic<uint32_t> tx_pn_{0};
  std::atomic<uint32_t> qos_seq_{0};
  std::atomic<uint32_t> rx_dropped_{0};
  uint64_t rx_pn_[TID_COUNT]{};
  uint64_t rx_pn_group_[TID_COUNT]{};
};

extern USBWifi *global_usb_wifi;

#ifdef USE_TEXT
template<typename... Ts> class FirmwareFolderAction : public Action<Ts...>, public Parented<USBWifi> {
 public:
  void set_text(text::Text *text) { this->text_ = text; }
  void play(const Ts &...x) override {
    if (this->text_ != nullptr)
      this->parent_->set_firmware_folder(this->text_->state.c_str());
  }

 protected:
  text::Text *text_{nullptr};
};
#endif

}

#endif
