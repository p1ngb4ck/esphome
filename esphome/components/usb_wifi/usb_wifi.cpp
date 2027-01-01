#include "usb_wifi.h"

#ifdef USE_USB_WIFI

#include "station.h"
#include "wpa2.h"

#include "esphome/components/network/network_component.h"
#include "esphome/components/network/util.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include "esp_heap_caps.h"
#include "esp_netif_defaults.h"
#include "usb/usb_helpers.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace esphome::usb_wifi {

static const char *const TAG = "usb_wifi";

USBWifi *global_usb_wifi = nullptr;

static constexpr uint8_t REQUEST = 0x05;
static constexpr uint8_t REQUEST_READ = 0xC0;
static constexpr uint8_t REQUEST_WRITE = 0x40;
static constexpr uint8_t VENDOR_CLASS = 0xFF;
static constexpr uint32_t CONTROL_TIMEOUT_MS = 1000;
static constexpr uint32_t SLOT_WAIT_MS = 200;
static constexpr size_t FIRMWARE_MAX = 64 * 1024;
static constexpr size_t ETH_HEADER_SIZE = 14;
static constexpr size_t HEADER_SIZE = 24;
static constexpr size_t QOS_HEADER_SIZE = 26;
static constexpr size_t CCMP_HEADER_SIZE = 8;
static constexpr size_t CCMP_MIC_SIZE = 8;
static constexpr size_t LLC_SIZE = 8;
static constexpr uint16_t FC_FROM_DS = 0x0200;
static constexpr uint16_t FC_TO_DS = 0x0100;
static constexpr uint16_t FC_PROTECTED = 0x4000;
static constexpr uint16_t FC_ORDER = 0x8000;
static constexpr uint16_t ETHERTYPE_EAPOL = 0x888E;
static const uint8_t LLC_SNAP[6] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00};
static const uint8_t LLC_BRIDGE[6] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0xF8};

USBWifi::USBWifi(uint16_t vid, uint16_t pid) : usb_host::USBClient(vid, pid) {
  this->add_class_match(VENDOR_CLASS, VENDOR_CLASS, VENDOR_CLASS);
  global_usb_wifi = this;
}

usb_host::MatchTier USBWifi::refine_match_(const usb_host::RoutedDevice &dev, usb_host::MatchTier tier) const {
  if (tier == usb_host::MatchTier::NAMED)
    return tier;
  if (dev.desc == nullptr || !chip_known(dev.desc->idVendor, dev.desc->idProduct))
    return usb_host::MatchTier::NONE;
  return usb_host::MatchTier::VENDOR;
}

void USBWifi::setup() {
  usb_host::USBClient::setup();
  if (this->is_failed())
    return;
  this->io_sem_ = xSemaphoreCreateBinaryStatic(&this->io_sem_buf_);
  this->fw_sem_ = xSemaphoreCreateBinaryStatic(&this->fw_sem_buf_);
  this->tx_sem_ = xSemaphoreCreateBinaryStatic(&this->tx_sem_buf_);

  esp_netif_inherent_config_t base = *ESP_NETIF_BASE_DEFAULT_ETH;
  base.if_key = "USB_WIFI";
  base.if_desc = "usb_wifi";
  base.route_prio = 30;
  esp_netif_config_t cfg = {.base = &base, .driver = nullptr, .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH};
  this->netif_ = esp_netif_new(&cfg);
  if (this->netif_ == nullptr) {
    ESP_LOGE(TAG, "esp_netif_new failed");
    this->mark_failed();
    return;
  }
  this->glue_.base.post_attach = USBWifi::post_attach_;
  this->glue_.owner = this;
  esp_err_t err = esp_netif_attach(this->netif_, &this->glue_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_netif_attach failed: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }
  err = esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, USBWifi::ip_event_handler_, this);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "IP event handler: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }
  if (!this->worker_.create(USBWifi::worker_entry_, "usb_wifi", WORKER_STACK, this, WORKER_PRIORITY, true)) {
    ESP_LOGE(TAG, "Worker task failed");
    this->mark_failed();
    return;
  }
  this->worker_handle_ = this->worker_.get_handle();
  static const network::AddOnInterface ADDON = {
      []() { return global_usb_wifi->is_connected(); },
      []() { return global_usb_wifi->link_is_up(); },
      []() -> esp_netif_t * { return global_usb_wifi->get_esp_netif(); },
      []() { return global_usb_wifi->get_ip_addresses(); },
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      []() -> const char * { return global_usb_wifi->link_is_up() ? global_usb_wifi->ssid() : ""; },
      [](bool held) { global_usb_wifi->hold_(held); },
  };
  network::addon_usb_wifi = &ADDON;
  note_registration(
      [](void *target, void *, void *) {
        auto *self = static_cast<USBWifi *>(target);
        network::addon_usb_wifi = nullptr;
        esp_event_handler_unregister(IP_EVENT, ESP_EVENT_ANY_ID, USBWifi::ip_event_handler_);
        if (!self->session_active_.load(std::memory_order_acquire))
          self->worker_.deallocate();
        esp_netif_destroy(self->netif_);
        self->netif_ = nullptr;
        global_usb_wifi = nullptr;
      },
      this, nullptr, nullptr);
}

void USBWifi::dump_config() {
  ESP_LOGCONFIG(TAG, "USB Wi-Fi (rtl8xxxu family):");
  usb_host::USBClient::dump_config();
  ESP_LOGCONFIG(TAG,
                "  SSID: %s\n"
                "  Firmware path: %s",
                this->ssid_, this->firmware_path_);
}

bool USBWifi::is_connected() const {
  return this->link_up_.load(std::memory_order_acquire) &&
         (this->got_ip4_.load(std::memory_order_acquire) || this->got_ip6_.load(std::memory_order_acquire));
}

network::IPAddresses USBWifi::get_ip_addresses() {
  network::IPAddresses addresses;
  if (this->netif_ == nullptr)
    return addresses;
  esp_netif_ip_info_t ip;
  if (esp_netif_get_ip_info(this->netif_, &ip) == ESP_OK)
    addresses[0] = network::IPAddress(&ip.ip);
#if USE_NETWORK_IPV6
  network::fill_ip6_addresses(this->netif_, addresses);
#endif
  return addresses;
}

uint32_t USBWifi::skipped_endpoints_(const usb_device_desc_t *desc, const usb_config_desc_t *config,
                                     const usb_intf_desc_t *alt) const {
  uint32_t skipped = 0;
  usb_host::for_each_alt_endpoint(config, alt, [&skipped](const usb_ep_desc_t *ep) {
    if (USB_EP_DESC_GET_XFERTYPE(ep) == USB_BM_ATTRIBUTES_XFER_INT)
      skipped |= usb_host::endpoint_bit(ep);
  });
  return skipped;
}

bool USBWifi::parse_descriptors_() {
  const usb_config_desc_t *cfg = this->get_config_desc_();
  if (cfg == nullptr)
    return false;
  this->intf_ = 0xFF;
  this->in_ep_ = 0;
  this->in_mps_ = 0;
  this->out_ep_count_ = 0;
  bool in_intf = false;
  int offset = 0;
  const auto *desc = reinterpret_cast<const usb_standard_desc_t *>(cfg);
  while ((desc = usb_parse_next_descriptor(desc, cfg->wTotalLength, &offset)) != nullptr) {
    if (desc->bDescriptorType == USB_W_VALUE_DT_INTERFACE) {
      const auto *intf = reinterpret_cast<const usb_intf_desc_t *>(desc);
      in_intf = this->intf_ == 0xFF && intf->bAlternateSetting == 0 && intf->bInterfaceClass == VENDOR_CLASS &&
                this->interface_routed_(intf->bInterfaceNumber);
      if (in_intf) {
        this->intf_ = intf->bInterfaceNumber;
      } else if (this->intf_ != 0xFF) {
        break;
      }
      continue;
    }
    if (!in_intf || desc->bDescriptorType != USB_W_VALUE_DT_ENDPOINT)
      continue;
    const auto *ep = reinterpret_cast<const usb_ep_desc_t *>(desc);
    if (USB_EP_DESC_GET_XFERTYPE(ep) != USB_BM_ATTRIBUTES_XFER_BULK)
      continue;
    if (USB_EP_DESC_GET_EP_DIR(ep)) {
      if (this->in_ep_ == 0) {
        this->in_ep_ = ep->bEndpointAddress;
        this->in_mps_ = USB_EP_DESC_GET_MPS(ep);
      }
    } else if (this->out_ep_count_ < MAX_OUT_ENDPOINTS) {
      this->out_eps_[this->out_ep_count_++] = ep->bEndpointAddress;
    }
  }
  return this->intf_ != 0xFF && this->in_ep_ != 0 && this->out_ep_count_ != 0;
}

void USBWifi::on_connected() {
  if (!this->parse_descriptors_()) {
    ESP_LOGW(TAG, "No vendor interface with bulk endpoints");
    this->report_connected_();
    return;
  }
  if (!this->claim_interface(this->intf_, 0)) {
    ESP_LOGE(TAG, "Claiming interface %u failed", this->intf_);
    this->report_connected_();
    return;
  }
  this->claimed_ = true;
  this->stop_requested_.store(false, std::memory_order_release);
  this->session_active_.store(true, std::memory_order_release);
  this->session_request_.store(true, std::memory_order_release);
  xTaskNotifyGive(this->worker_handle_);
}

void USBWifi::disconnect() {
  this->stop_requested_.store(true, std::memory_order_release);
  this->data_running_.store(false, std::memory_order_release);
  if (this->session_active_.load(std::memory_order_acquire)) {
    this->disconnect_pending_ = true;
#ifdef USE_STORAGE_WORKER
    if (this->firmware_file_ == nullptr)
#endif
      xSemaphoreGive(this->fw_sem_);
    xTaskNotifyGive(this->worker_handle_);
    return;
  }
  usb_host::USBClient::disconnect();
}

void USBWifi::on_disconnected() {
  if (this->claimed_)
    this->release_interface(this->intf_);
  this->claimed_ = false;
  usb_host::USBClient::on_disconnected();
  network::interface_state_changed();
}

void USBWifi::worker_entry_(void *arg) { static_cast<USBWifi *>(arg)->worker_loop_(); }

void USBWifi::worker_loop_() {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (this->session_request_.exchange(false, std::memory_order_acq_rel))
      this->session_();
  }
}

void USBWifi::control_cb_(usb_transfer_t *xfer) {
  auto *self = static_cast<USBWifi *>(xfer->context);
  self->io_ok_.store(xfer->status == USB_TRANSFER_STATUS_COMPLETED, std::memory_order_release);
  xSemaphoreGive(self->io_sem_);
}

bool USBWifi::control_(uint8_t request_type, uint16_t address, uint8_t *data, uint16_t length, bool in) {
  if (!this->running() || this->control_xfer_ == nullptr)
    return false;
  usb_transfer_t *xfer = this->control_xfer_;
  auto *setup = reinterpret_cast<usb_setup_packet_t *>(xfer->data_buffer);
  setup->bmRequestType = request_type;
  setup->bRequest = REQUEST;
  setup->wValue = address;
  setup->wIndex = 0;
  setup->wLength = length;
  uint8_t *payload = xfer->data_buffer + sizeof(usb_setup_packet_t);
  uint32_t data_stage = length;
  if (in) {
    const uint32_t ep0 = this->get_device_desc_() != nullptr ? this->get_device_desc_()->bMaxPacketSize0 : 64;
    data_stage = ((length + ep0 - 1) / ep0) * ep0;
  } else {
    std::memcpy(payload, data, length);
  }
  xfer->num_bytes = static_cast<int>(sizeof(usb_setup_packet_t) + data_stage);
  xfer->device_handle = this->device_handle_;
  xfer->bEndpointAddress = 0;
  xfer->callback = USBWifi::control_cb_;
  xfer->context = this;
  xfer->timeout_ms = 0;
  xSemaphoreTake(this->io_sem_, 0);
  if (usb_host_transfer_submit_control(this->handle_, xfer) != ESP_OK)
    return false;
  if (xSemaphoreTake(this->io_sem_, pdMS_TO_TICKS(CONTROL_TIMEOUT_MS)) != pdTRUE) {
    ESP_LOGW(TAG, "Control transfer timed out");
    this->stop_requested_.store(true, std::memory_order_release);
    return false;
  }
  if (!this->io_ok_.load(std::memory_order_acquire))
    return false;
  if (in) {
    if (static_cast<size_t>(xfer->actual_num_bytes) < sizeof(usb_setup_packet_t) + length)
      return false;
    std::memcpy(data, payload, length);
  }
  return true;
}

bool USBWifi::bus_read(uint16_t address, uint8_t *data, uint16_t length) {
  return this->control_(REQUEST_READ, address, data, length, true);
}

bool USBWifi::bus_write(uint16_t address, const uint8_t *data, uint16_t length) {
  return this->control_(REQUEST_WRITE, address, const_cast<uint8_t *>(data), length, false);
}

void USBWifi::session_() {
  const auto *desc = this->get_device_desc_();
  if (usb_host_transfer_alloc(CONTROL_SIZE, 0, &this->control_xfer_) != ESP_OK) {
    this->control_xfer_ = nullptr;
    ESP_LOGE(TAG, "No memory for the control transfer");
    this->end_session_();
    return;
  }
  this->chip_ = desc != nullptr ? create_chip(desc->idVendor, desc->idProduct, this, this->out_ep_count_) : nullptr;
  if (this->chip_ == nullptr) {
    ESP_LOGE(TAG, "Unsupported device");
    this->end_session_();
    return;
  }

  bool ok = this->chip_->probe();
  if (ok) {
    const uint8_t *mac = this->chip_->mac();
    ESP_LOGI(TAG, "%s, %u TX paths, MAC %02X:%02X:%02X:%02X:%02X:%02X", this->chip_->name(), this->chip_->tx_paths(),
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    ok = this->load_firmware_();
  }
  if (ok)
    ok = this->chip_->init_device(this->firmware_, this->firmware_size_);
  this->free_firmware_();
  this->defer([this]() { this->report_connected_(); });
  if (!ok || !this->running()) {
    if (this->running())
      ESP_LOGE(TAG, "Chip init failed");
    this->end_session_();
    return;
  }

  if (!this->start_data_() || !this->chip_->start()) {
    ESP_LOGE(TAG, "Starting the radio failed");
    this->end_session_();
    return;
  }
  this->chip_->set_station(this->chip_->mac());
  uint8_t netif_mac[6];
  std::memcpy(netif_mac, this->chip_->mac(), sizeof(netif_mac));
  esp_netif_set_mac(this->netif_, netif_mac);
  esp_netif_action_start(this->netif_, nullptr, 0, nullptr);
  this->started_ = true;

  if (this->password_[0] != '\0' && !this->pmk_valid_) {
    this->pmk_valid_ = wpa_derive_pmk(this->password_, reinterpret_cast<const uint8_t *>(this->ssid_),
                                      std::strlen(this->ssid_), this->pmk_);
    if (!this->pmk_valid_) {
      ESP_LOGE(TAG, "Deriving the WPA2 key failed");
      this->end_session_();
      return;
    }
  }

  {
    Station station(*this, *this->chip_, this->ssid_, this->password_, this->pmk_);
    station.run();
  }
  this->end_session_();
}

bool USBWifi::ssid_taken() const {
  const auto *radio = network::addon_wifi;
  const auto *wifi = network::wifi_addon;
  return radio != nullptr && radio->connected() && wifi != nullptr && wifi->connected_to != nullptr &&
         wifi->connected_to(this->ssid_);
}

void USBWifi::end_session_() {
  this->data_running_.store(false, std::memory_order_release);
  this->stop_data_();
  this->set_bss(nullptr, false, false);
  this->flush_frames();
  if (this->link_up_.exchange(false, std::memory_order_acq_rel)) {
    this->defer([this]() { this->link_down_actions_(); });
    network::interface_state_changed();
  }
  if (this->started_) {
    esp_netif_action_stop(this->netif_, nullptr, 0, nullptr);
    this->started_ = false;
  }
  for (int i = 0; i < 400; i++) {
    bool busy = false;
    for (auto &x : this->rx_)
      busy = busy || x.state.load(std::memory_order_acquire) != XFER_FREE;
    for (auto &x : this->tx_)
      busy = busy || x.state.load(std::memory_order_acquire) != XFER_FREE;
    if (!busy)
      break;
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  if (this->chip_ != nullptr) {
    free_chip(this->chip_);
    this->chip_ = nullptr;
  }
  if (this->control_xfer_ != nullptr) {
    usb_host_transfer_free(this->control_xfer_);
    this->control_xfer_ = nullptr;
  }
  this->session_active_.store(false, std::memory_order_release);
  this->defer([this]() {
    if (this->disconnect_pending_) {
      this->disconnect_pending_ = false;
      usb_host::USBClient::disconnect();
    } else {
      this->report_connected_();
    }
  });
}

bool USBWifi::load_firmware_() {
  this->firmware_ok_.store(false, std::memory_order_release);
  this->firmware_wanted_.store(true, std::memory_order_release);
  xSemaphoreTake(this->fw_sem_, 0);
  this->defer([this]() { this->start_firmware_read_(); });
  xSemaphoreTake(this->fw_sem_, portMAX_DELAY);
  this->firmware_wanted_.store(false, std::memory_order_release);
  return this->firmware_ok_.load(std::memory_order_acquire) && this->running();
}

void USBWifi::free_firmware_() {
  if (this->firmware_ != nullptr) {
    heap_caps_free(this->firmware_);
    this->firmware_ = nullptr;
  }
  this->firmware_size_ = 0;
  this->firmware_read_ = 0;
}

void USBWifi::firmware_finish_(bool ok) {
#ifdef USE_STORAGE_WORKER
  if (this->firmware_stat_ != nullptr) {
    heap_caps_free(this->firmware_stat_);
    this->firmware_stat_ = nullptr;
  }
  if (this->firmware_file_ != nullptr) {
    heap_caps_free(this->firmware_file_);
    this->firmware_file_ = nullptr;
  }
#endif
  this->firmware_ok_.store(ok, std::memory_order_release);
  xSemaphoreGive(this->fw_sem_);
}

void USBWifi::start_firmware_read_() {
#ifdef USE_STORAGE_WORKER
  if (!this->firmware_wanted_.load(std::memory_order_acquire) || this->firmware_file_ != nullptr)
    return;
  if (storage::global_storage_registry == nullptr || storage::global_storage_worker == nullptr) {
    ESP_LOGE(TAG, "No storage for the firmware file");
    this->firmware_finish_(false);
    return;
  }
  if (!this->storage_listener_added_) {
    this->storage_listener_added_ = true;
    storage::global_storage_registry->add_on_registered_callback(
        [this](storage::Storage *) { this->start_firmware_read_(); });
  }
  this->firmware_file_ =
      static_cast<char *>(heap_caps_malloc(storage::STORAGE_VFS_PATH_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (this->firmware_file_ == nullptr) {
    this->firmware_finish_(false);
    return;
  }
  snprintf(this->firmware_file_, storage::STORAGE_VFS_PATH_MAX, "%s/%s", this->firmware_path_,
           this->chip_->firmware_name());
  const char *relative = nullptr;
  storage::PathStorage *target = storage::global_storage_registry->resolve_path(this->firmware_file_, &relative);
  if (target == nullptr) {
    ESP_LOGW(TAG, "Waiting for the storage of %s", this->firmware_file_);
    heap_caps_free(this->firmware_file_);
    this->firmware_file_ = nullptr;
    return;
  }
  this->firmware_storage_ = target;
  this->firmware_relative_ = relative;
  this->firmware_stat_ = static_cast<storage::FileStat *>(
      heap_caps_malloc(sizeof(storage::FileStat), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (this->firmware_stat_ == nullptr) {
    this->firmware_finish_(false);
    return;
  }
  const auto error = storage::global_storage_worker->async_stat(
      target, relative, this->firmware_stat_, [this](storage::StorageError e) {
        this->firmware_stat_done_(e == storage::StorageError::STORAGE_ERROR_OK);
      });
  if (error != storage::StorageError::STORAGE_ERROR_OK)
    this->firmware_finish_(false);
#else
  ESP_LOGE(TAG, "Firmware needs a storage driver");
  this->firmware_finish_(false);
#endif
}

void USBWifi::firmware_stat_done_(bool ok) {
#ifdef USE_STORAGE_WORKER
  if (!ok || this->firmware_stat_->is_dir || this->firmware_stat_->size <= 32 ||
      this->firmware_stat_->size > FIRMWARE_MAX) {
    ESP_LOGE(TAG, "Firmware file missing or invalid: %s", this->firmware_file_);
    this->firmware_finish_(false);
    return;
  }
  this->firmware_size_ = static_cast<size_t>(this->firmware_stat_->size);
  this->firmware_read_ = 0;
  this->firmware_ =
      static_cast<uint8_t *>(heap_caps_malloc(this->firmware_size_, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (this->firmware_ == nullptr) {
    ESP_LOGE(TAG, "No PSRAM for %u bytes of firmware", static_cast<unsigned>(this->firmware_size_));
    this->firmware_finish_(false);
    return;
  }
  const auto error = storage::global_storage_worker->begin_read(
      this->firmware_storage_, this->firmware_relative_, &this->firmware_stream_, [this](storage::StorageError e) {
        if (e != storage::StorageError::STORAGE_ERROR_OK) {
          this->firmware_finish_(false);
          return;
        }
        this->firmware_read_next_();
      });
  if (error != storage::StorageError::STORAGE_ERROR_OK)
    this->firmware_finish_(false);
#endif
}

void USBWifi::firmware_read_next_() {
#ifdef USE_STORAGE_WORKER
  const size_t remaining = this->firmware_size_ - this->firmware_read_;
  if (remaining == 0) {
    this->firmware_read_done_(true);
    return;
  }
  const auto error = storage::global_storage_worker->read_chunk(
      this->firmware_stream_, this->firmware_ + this->firmware_read_, remaining, &this->firmware_chunk_,
      [this](storage::StorageError e) {
        if (e != storage::StorageError::STORAGE_ERROR_OK || this->firmware_chunk_ == 0) {
          this->firmware_read_done_(false);
          return;
        }
        this->firmware_read_ += this->firmware_chunk_;
        this->firmware_read_next_();
      });
  if (error != storage::StorageError::STORAGE_ERROR_OK)
    this->firmware_read_done_(false);
#endif
}

void USBWifi::firmware_read_done_(bool ok) {
#ifdef USE_STORAGE_WORKER
  const bool complete = ok && this->firmware_read_ == this->firmware_size_;
  const auto error =
      storage::global_storage_worker->end_read(this->firmware_stream_, [this, complete](storage::StorageError e) {
        this->firmware_finish_(complete && e == storage::StorageError::STORAGE_ERROR_OK);
      });
  if (error != storage::StorageError::STORAGE_ERROR_OK)
    this->firmware_finish_(false);
#endif
}

bool USBWifi::alloc_(DataXfer &x, size_t size, uint8_t ep, usb_transfer_cb_t cb) {
  if (x.state.load(std::memory_order_acquire) != XFER_FREE)
    return false;
  if (usb_host_transfer_alloc(size, 0, &x.xfer) != ESP_OK) {
    x.xfer = nullptr;
    return false;
  }
  x.owner = this;
  x.xfer->device_handle = this->device_handle_;
  x.xfer->bEndpointAddress = ep;
  x.xfer->callback = cb;
  x.xfer->context = &x;
  x.xfer->timeout_ms = 0;
  x.state.store(XFER_IDLE, std::memory_order_release);
  return true;
}

bool USBWifi::submit_(DataXfer &x, size_t length) {
  x.xfer->num_bytes = static_cast<int>(length);
  return usb_host_transfer_submit(x.xfer) == ESP_OK;
}

void USBWifi::retire_(DataXfer &x) {
  if (x.xfer != nullptr)
    usb_host_transfer_free(x.xfer);
  x.xfer = nullptr;
  x.state.store(XFER_FREE, std::memory_order_release);
}

void USBWifi::release_slot_(DataXfer &x) {
  x.state.store(XFER_IDLE, std::memory_order_release);
  if (!this->data_running_.load(std::memory_order_acquire)) {
    uint8_t expected = XFER_IDLE;
    if (x.state.compare_exchange_strong(expected, XFER_BUSY, std::memory_order_acq_rel))
      this->retire_(x);
  }
}

DataXfer *USBWifi::take_slot_() {
  for (auto &x : this->tx_) {
    uint8_t expected = XFER_IDLE;
    if (x.state.compare_exchange_strong(expected, XFER_BUSY, std::memory_order_acq_rel))
      return &x;
  }
  return nullptr;
}

DataXfer *USBWifi::wait_slot_() {
  DataXfer *slot = this->take_slot_();
  while (slot == nullptr && this->running()) {
    if (xSemaphoreTake(this->tx_sem_, pdMS_TO_TICKS(SLOT_WAIT_MS)) != pdTRUE)
      break;
    slot = this->take_slot_();
  }
  return slot;
}

bool USBWifi::start_data_() {
  const size_t rx_size = ((RX_SIZE + this->in_mps_ - 1) / this->in_mps_) * this->in_mps_;
  this->rx_size_ = rx_size;
  bool ok = true;
  for (auto &x : this->rx_)
    ok = ok && this->alloc_(x, rx_size, this->in_ep_, USBWifi::rx_cb_);
  for (auto &x : this->tx_)
    ok = ok && this->alloc_(x, TX_SIZE, this->out_eps_[0], USBWifi::tx_cb_);
  if (!ok) {
    ESP_LOGE(TAG, "Failed to allocate the data transfers");
    this->stop_data_();
    return false;
  }
  this->data_running_.store(true, std::memory_order_release);
  for (auto &x : this->rx_) {
    x.state.store(XFER_BUSY, std::memory_order_release);
    if (!this->submit_(x, rx_size))
      ok = false;
  }
  if (!ok) {
    this->data_running_.store(false, std::memory_order_release);
    this->stop_data_();
    return false;
  }
  return true;
}

void USBWifi::stop_data_() {
  this->data_running_.store(false, std::memory_order_release);
  if (this->device_handle_ != nullptr) {
    if (this->in_ep_ != 0 && usb_host_endpoint_halt(this->device_handle_, this->in_ep_) == ESP_OK)
      usb_host_endpoint_flush(this->device_handle_, this->in_ep_);
    for (uint8_t i = 0; i < this->out_ep_count_; i++) {
      if (usb_host_endpoint_halt(this->device_handle_, this->out_eps_[i]) == ESP_OK)
        usb_host_endpoint_flush(this->device_handle_, this->out_eps_[i]);
    }
  }
  auto sweep = [this](DataXfer &x) {
    uint8_t expected = XFER_IDLE;
    if (x.state.compare_exchange_strong(expected, XFER_BUSY, std::memory_order_acq_rel))
      this->retire_(x);
  };
  for (auto &x : this->rx_)
    sweep(x);
  for (auto &x : this->tx_)
    sweep(x);
}

bool USBWifi::teardown() {
  if (!this->session_active_.load(std::memory_order_acquire)) {
    for (auto &x : this->rx_) {
      if (x.state.load(std::memory_order_acquire) != XFER_FREE)
        return false;
    }
    for (auto &x : this->tx_) {
      if (x.state.load(std::memory_order_acquire) != XFER_FREE)
        return false;
    }
  }
  return usb_host::USBClient::teardown();
}

void USBWifi::rx_cb_(usb_transfer_t *xfer) {
  auto *x = static_cast<DataXfer *>(xfer->context);
  USBWifi *self = x->owner;
  const bool running = self->data_running_.load(std::memory_order_acquire);
  const int status = xfer->status;
  if (!running || status == USB_TRANSFER_STATUS_NO_DEVICE || status == USB_TRANSFER_STATUS_CANCELED ||
      status == USB_TRANSFER_STATUS_STALL) {
    self->retire_(*x);
    return;
  }
  if (status == USB_TRANSFER_STATUS_COMPLETED && xfer->actual_num_bytes > 0)
    self->handle_rx_(xfer->data_buffer, static_cast<size_t>(xfer->actual_num_bytes));
  if (!self->submit_(*x, self->rx_size_))
    self->retire_(*x);
}

void USBWifi::tx_cb_(usb_transfer_t *xfer) {
  auto *x = static_cast<DataXfer *>(xfer->context);
  USBWifi *self = x->owner;
  self->release_slot_(*x);
  xSemaphoreGive(self->tx_sem_);
}

void USBWifi::handle_rx_(const uint8_t *data, size_t length) {
  RtlChip *chip = this->chip_;
  if (chip == nullptr)
    return;
  while (length >= chip->rx_desc_size()) {
    RxFrame frame{};
    const size_t consumed = chip->parse_rx_desc(data, length, frame);
    if (consumed == 0 || consumed > length) {
      this->rx_dropped_.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    this->dispatch_frame_(frame);
    data += consumed;
    length -= consumed;
  }
}

void USBWifi::dispatch_frame_(const RxFrame &frame) {
  if (frame.c2h) {
    if (frame.report != RX_REPORT_NONE)
      this->queue_frame_(frame.frame, frame.length, frame.rssi, false, frame.report);
    return;
  }
  if (frame.crc_error || frame.icv_error || frame.length < HEADER_SIZE)
    return;
  const uint16_t fc = static_cast<uint16_t>(frame.frame[0] | (frame.frame[1] << 8));
  const uint8_t type = (fc >> 2) & 0x03;
  const uint8_t subtype = (fc >> 4) & 0x0f;
  if (type == 0) {
    this->dispatch_management_(frame, subtype);
  } else if (type == 2) {
    this->dispatch_data_(frame, fc, subtype);
  }
}

void USBWifi::update_rssi_(int8_t rssi) {
  const int value = (this->avg_rssi_.load(std::memory_order_relaxed) * 7 + rssi) / 8;
  this->avg_rssi_.store(value, std::memory_order_relaxed);
}

void USBWifi::queue_frame_(const uint8_t *data, size_t length, int8_t rssi, bool eapol, uint8_t report) {
  auto *queued =
      static_cast<QueuedFrame *>(heap_caps_malloc(sizeof(QueuedFrame) + length, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (queued == nullptr) {
    this->rx_dropped_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  queued->length = static_cast<uint16_t>(length);
  queued->rssi = rssi;
  queued->eapol = eapol;
  queued->report = report;
  std::memcpy(queued->data, data, length);
  if (!this->frames_.push(queued)) {
    heap_caps_free(queued);
    this->rx_dropped_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  xTaskNotifyGive(this->worker_handle_);
}

void USBWifi::dispatch_management_(const RxFrame &frame, uint8_t subtype) {
  const uint8_t *data = frame.frame;
  static constexpr uint8_t BEACON = 8;
  static constexpr uint8_t PROBE_RESP = 5;
  static constexpr uint8_t ASSOC_RESP = 1;
  static constexpr uint8_t DISASSOC = 10;
  static constexpr uint8_t AUTH = 11;
  static constexpr uint8_t DEAUTH = 12;
  static constexpr uint8_t ACTION = 13;

  if (subtype == BEACON || subtype == PROBE_RESP) {
    if (this->scanning_.load(std::memory_order_acquire)) {
      this->queue_frame_(data, frame.length, frame.rssi, false);
      return;
    }
    if (this->bss_valid_.load(std::memory_order_acquire) && std::memcmp(data + 16, this->bssid_, 6) == 0) {
      this->note_beacon();
      this->update_rssi_(frame.rssi);
    }
    return;
  }
  if (!this->bss_valid_.load(std::memory_order_acquire) || std::memcmp(data + 16, this->bssid_, 6) != 0)
    return;
  if (subtype == AUTH || subtype == ASSOC_RESP || subtype == DEAUTH || subtype == DISASSOC || subtype == ACTION)
    this->queue_frame_(data, frame.length, frame.rssi, false);
}

bool USBWifi::replay_check_(uint64_t pn, uint8_t tid, bool group) {
  uint64_t *counters = group ? this->rx_pn_group_ : this->rx_pn_;
  if (tid >= TID_COUNT)
    tid = TID_COUNT - 1;
  if (pn <= counters[tid])
    return false;
  counters[tid] = pn;
  return true;
}

void USBWifi::deliver_msdu_(const uint8_t *da, const uint8_t *sa, const uint8_t *llc, size_t length, bool eapol_only,
                            int8_t rssi) {
  if (length < LLC_SIZE)
    return;
  if (std::memcmp(llc, LLC_SNAP, 6) != 0 && std::memcmp(llc, LLC_BRIDGE, 6) != 0)
    return;
  const uint16_t ethertype = static_cast<uint16_t>((llc[6] << 8) | llc[7]);
  if (ethertype == ETHERTYPE_EAPOL) {
    this->queue_frame_(llc + LLC_SIZE, length - LLC_SIZE, rssi, true);
    return;
  }
  if (eapol_only || !this->data_open_.load(std::memory_order_acquire))
    return;
  const size_t total = ETH_HEADER_SIZE + length - LLC_SIZE;
  auto *buf = static_cast<uint8_t *>(heap_caps_malloc(total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (buf == nullptr) {
    this->rx_dropped_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  std::memcpy(buf, da, 6);
  std::memcpy(buf + 6, sa, 6);
  buf[12] = llc[6];
  buf[13] = llc[7];
  std::memcpy(buf + ETH_HEADER_SIZE, llc + LLC_SIZE, length - LLC_SIZE);
  esp_netif_receive(this->netif_, buf, total, nullptr);
}

void USBWifi::dispatch_data_(const RxFrame &frame, uint16_t fc, uint8_t subtype) {
  if (subtype & 0x04)
    return;
  if ((fc & (FC_FROM_DS | FC_TO_DS)) != FC_FROM_DS)
    return;
  const uint8_t *data = frame.frame;
  size_t length = frame.length;
  if (!this->bss_valid_.load(std::memory_order_acquire) || std::memcmp(data + 10, this->bssid_, 6) != 0)
    return;

  const bool qos = (subtype & 0x08) != 0;
  size_t header = HEADER_SIZE;
  uint8_t tid = TID_COUNT - 1;
  bool amsdu = false;
  if (qos) {
    if (length < QOS_HEADER_SIZE)
      return;
    tid = data[24] & 0x0f;
    amsdu = (data[24] & 0x80) != 0;
    header = QOS_HEADER_SIZE;
    if (fc & FC_ORDER)
      header += 4;
  }
  const uint8_t *da = data + 4;
  const uint8_t *sa = data + 16;
  const bool group = (da[0] & 1) != 0;
  if (group && std::memcmp(sa, this->chip_->mac(), 6) == 0)
    return;

  const bool protected_frame = (fc & FC_PROTECTED) != 0;
  const uint8_t *body;
  size_t body_length;
  if (protected_frame) {
    if (!frame.decrypted || length < header + CCMP_HEADER_SIZE + CCMP_MIC_SIZE)
      return;
    const uint8_t *iv = data + header;
    const uint64_t pn = static_cast<uint64_t>(iv[0]) | (static_cast<uint64_t>(iv[1]) << 8) |
                        (static_cast<uint64_t>(iv[4]) << 16) | (static_cast<uint64_t>(iv[5]) << 24) |
                        (static_cast<uint64_t>(iv[6]) << 32) | (static_cast<uint64_t>(iv[7]) << 40);
    if (!this->replay_check_(pn, tid, group))
      return;
    body = iv + CCMP_HEADER_SIZE;
    body_length = length - header - CCMP_HEADER_SIZE - CCMP_MIC_SIZE;
  } else {
    if (length < header)
      return;
    body = data + header;
    body_length = length - header;
  }
  const bool eapol_only = !protected_frame && this->secured_.load(std::memory_order_acquire);

  if (amsdu) {
    size_t offset = 0;
    while (offset + ETH_HEADER_SIZE <= body_length) {
      const uint8_t *sub = body + offset;
      const size_t sub_length = static_cast<size_t>((sub[12] << 8) | sub[13]);
      if (offset + ETH_HEADER_SIZE + sub_length > body_length)
        return;
      this->deliver_msdu_(sub, sub + 6, sub + ETH_HEADER_SIZE, sub_length, eapol_only, frame.rssi);
      offset += ETH_HEADER_SIZE + sub_length;
      offset = (offset + 3) & ~static_cast<size_t>(3);
    }
    return;
  }
  this->deliver_msdu_(da, sa, body, body_length, eapol_only, frame.rssi);
}

esp_err_t USBWifi::post_attach_(esp_netif_t *netif, esp_netif_iodriver_handle h) {
  auto *glue = static_cast<NetifGlue *>(h);
  glue->base.netif = netif;
  esp_netif_driver_ifconfig_t driver{};
  driver.handle = glue->owner;
  driver.transmit = USBWifi::transmit_;
  driver.driver_free_rx_buffer = USBWifi::free_rx_buffer_;
  return esp_netif_set_driver_config(netif, &driver);
}

esp_err_t USBWifi::transmit_(void *h, void *buffer, size_t len) {
  return static_cast<USBWifi *>(h)->send_frame_(static_cast<const uint8_t *>(buffer), len);
}

void USBWifi::free_rx_buffer_(void *h, void *buffer) { heap_caps_free(buffer); }

bool USBWifi::submit_data_(DataXfer *slot, const uint8_t *da, const uint8_t *sa, uint16_t ethertype,
                           const uint8_t *payload, size_t length, bool encrypt) {
  RtlChip *chip = this->chip_;
  const size_t desc = chip->tx_desc_size();
  const bool qos = this->qos_.load(std::memory_order_acquire);
  const size_t header = qos ? QOS_HEADER_SIZE : HEADER_SIZE;
  const size_t ccmp = encrypt ? CCMP_HEADER_SIZE : 0;
  const size_t total = header + ccmp + LLC_SIZE + length;
  if (desc + total > TX_SIZE) {
    this->release_slot_(*slot);
    return false;
  }
  uint8_t *out = slot->xfer->data_buffer + desc;
  std::memset(out, 0, header);
  const uint16_t fc = static_cast<uint16_t>((qos ? 0x88 : 0x08) | FC_TO_DS | (encrypt ? FC_PROTECTED : 0));
  out[0] = static_cast<uint8_t>(fc);
  out[1] = static_cast<uint8_t>(fc >> 8);
  std::memcpy(out + 4, this->bssid_, 6);
  std::memcpy(out + 10, sa, 6);
  std::memcpy(out + 16, da, 6);
  const uint16_t sequence = static_cast<uint16_t>(this->qos_seq_.fetch_add(1, std::memory_order_relaxed) & 0x0fff);
  out[22] = static_cast<uint8_t>(sequence << 4);
  out[23] = static_cast<uint8_t>(sequence >> 4);
  uint8_t *pos = out + header;
  if (encrypt) {
    const uint32_t pn = this->tx_pn_.fetch_add(1, std::memory_order_relaxed) + 1;
    pos[0] = static_cast<uint8_t>(pn);
    pos[1] = static_cast<uint8_t>(pn >> 8);
    pos[2] = 0;
    pos[3] = 0x20;
    pos[4] = static_cast<uint8_t>(pn >> 16);
    pos[5] = static_cast<uint8_t>(pn >> 24);
    pos[6] = 0;
    pos[7] = 0;
    pos += CCMP_HEADER_SIZE;
  }
  std::memcpy(pos, LLC_SNAP, 6);
  pos[6] = static_cast<uint8_t>(ethertype >> 8);
  pos[7] = static_cast<uint8_t>(ethertype);
  std::memcpy(pos + LLC_SIZE, payload, length);

  TxFrameInfo info{};
  info.length = static_cast<uint16_t>(total);
  info.sequence = sequence;
  info.queue = TX_QUEUE_BE;
  info.broadcast = (da[0] & 1) != 0;
  info.encrypted = encrypt;
  info.management = false;
  info.data = true;
  info.qos = qos;
  info.sgi = qos && this->sgi_.load(std::memory_order_acquire);
  chip->fill_tx_desc(slot->xfer->data_buffer, info);
  uint8_t index = chip->out_endpoint_index(info.queue);
  if (index >= this->out_ep_count_)
    index = 0;
  slot->xfer->bEndpointAddress = this->out_eps_[index];
  if (!this->submit_(*slot, desc + total)) {
    this->release_slot_(*slot);
    return false;
  }
  return true;
}

esp_err_t USBWifi::send_frame_(const uint8_t *frame, size_t len) {
  if (!this->data_running_.load(std::memory_order_acquire) || !this->data_open_.load(std::memory_order_acquire))
    return ESP_FAIL;
  if (len < ETH_HEADER_SIZE)
    return ESP_ERR_INVALID_SIZE;
  DataXfer *slot = this->take_slot_();
  if (slot == nullptr)
    return ESP_ERR_TIMEOUT;
  const uint16_t ethertype = static_cast<uint16_t>((frame[12] << 8) | frame[13]);
  const bool encrypt = this->encrypted_.load(std::memory_order_acquire);
  return this->submit_data_(slot, frame, frame + 6, ethertype, frame + ETH_HEADER_SIZE, len - ETH_HEADER_SIZE, encrypt)
             ? ESP_OK
             : ESP_FAIL;
}

bool USBWifi::send_eapol(const uint8_t *eapol, size_t length) {
  DataXfer *slot = this->wait_slot_();
  if (slot == nullptr)
    return false;
  return this->submit_data_(slot, this->bssid_, this->chip_->mac(), ETHERTYPE_EAPOL, eapol, length,
                            this->encrypted_.load(std::memory_order_acquire));
}

bool USBWifi::send_management(const uint8_t *frame, size_t length) {
  DataXfer *slot = this->wait_slot_();
  if (slot == nullptr)
    return false;
  const size_t desc = this->chip_->tx_desc_size();
  if (desc + length > TX_SIZE) {
    this->release_slot_(*slot);
    return false;
  }
  uint8_t *out = slot->xfer->data_buffer + desc;
  std::memcpy(out, frame, length);
  const uint16_t sequence = static_cast<uint16_t>(this->qos_seq_.fetch_add(1, std::memory_order_relaxed) & 0x0fff);
  out[22] = static_cast<uint8_t>(sequence << 4);
  out[23] = static_cast<uint8_t>(sequence >> 4);
  TxFrameInfo info{};
  info.length = static_cast<uint16_t>(length);
  info.sequence = sequence;
  info.queue = TX_QUEUE_MGNT;
  info.broadcast = (frame[4] & 1) != 0;
  info.encrypted = false;
  info.management = true;
  info.data = false;
  info.qos = false;
  this->chip_->fill_tx_desc(slot->xfer->data_buffer, info);
  uint8_t index = this->chip_->out_endpoint_index(info.queue);
  if (index >= this->out_ep_count_)
    index = 0;
  slot->xfer->bEndpointAddress = this->out_eps_[index];
  if (!this->submit_(*slot, desc + length)) {
    this->release_slot_(*slot);
    return false;
  }
  return true;
}

QueuedFrame *USBWifi::wait_frame(uint32_t timeout_ms) {
  const uint32_t start = millis();
  for (;;) {
    QueuedFrame *frame = this->frames_.pop();
    if (frame != nullptr) {
      if (frame->report == RX_REPORT_NONE)
        return frame;
      if (this->chip_ != nullptr)
        this->chip_->handle_tx_report(frame->data, frame->length, frame->report == RX_REPORT_VALID);
      heap_caps_free(frame);
      continue;
    }
    const uint32_t elapsed = millis() - start;
    if (elapsed >= timeout_ms || !this->running())
      return nullptr;
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(timeout_ms - elapsed));
  }
}

void USBWifi::free_frame(QueuedFrame *frame) { heap_caps_free(frame); }

void USBWifi::flush_frames() {
  QueuedFrame *frame;
  while ((frame = this->frames_.pop()) != nullptr)
    heap_caps_free(frame);
}

void USBWifi::sleep(uint32_t ms) {
  const uint32_t start = millis();
  uint32_t elapsed = 0;
  while (this->running() && elapsed < ms) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ms - elapsed));
    elapsed = millis() - start;
  }
}

void USBWifi::set_bss(const uint8_t *bssid, bool qos, bool secured) {
  this->bss_valid_.store(false, std::memory_order_release);
  if (bssid == nullptr)
    return;
  std::memcpy(this->bssid_, bssid, 6);
  this->qos_.store(qos, std::memory_order_release);
  this->secured_.store(secured, std::memory_order_release);
  this->bss_valid_.store(true, std::memory_order_release);
}

void USBWifi::reset_rx_counters(uint64_t group_rsc) {
  std::memset(this->rx_pn_, 0, sizeof(this->rx_pn_));
  this->set_group_counter(group_rsc);
}

void USBWifi::set_group_counter(uint64_t group_rsc) {
  for (auto &counter : this->rx_pn_group_)
    counter = group_rsc;
}

void USBWifi::set_link(bool up) {
  this->link_up_.store(up, std::memory_order_release);
  this->defer([this, up]() {
    if (up) {
      this->link_up_actions_();
    } else {
      this->link_down_actions_();
    }
  });
  network::interface_state_changed();
}

void USBWifi::link_up_actions_() {
  ESP_LOGI(TAG, "Link up");
  esp_netif_set_hostname(this->netif_, App.get_name().c_str());
  esp_netif_action_connected(this->netif_, nullptr, 0, nullptr);
  esp_netif_dhcp_status_t status = ESP_NETIF_DHCP_INIT;
  if (esp_netif_dhcpc_get_status(this->netif_, &status) == ESP_OK && status != ESP_NETIF_DHCP_STARTED)
    esp_netif_dhcpc_start(this->netif_);
#ifdef USE_NETWORK_DEFAULT_ROUTE
  network::restore_default_dns(this->netif_);
#endif
#if USE_NETWORK_IPV6
  esp_netif_create_ip6_linklocal(this->netif_);
#endif
}

void USBWifi::hold_(bool held) {
  if (held == this->held_ || this->netif_ == nullptr)
    return;
  this->held_ = held;
  if (!held) {
    ESP_LOGI(TAG, "Standby ended");
    if (this->link_is_up())
      this->link_up_actions_();
    return;
  }
  ESP_LOGI(TAG, "Standby: a preferred interface is in the same subnet");
  esp_netif_dhcpc_stop(this->netif_);
  esp_netif_ip_info_t info{};
  esp_netif_set_ip_info(this->netif_, &info);
#ifdef USE_NETWORK_DEFAULT_ROUTE
  network::restore_default_dns(this->netif_);
#endif
  this->got_ip4_.store(false, std::memory_order_release);
  this->got_ip6_.store(false, std::memory_order_release);
  network::interface_state_changed();
}

void USBWifi::link_down_actions_() {
  ESP_LOGI(TAG, "Link down");
  this->held_ = false;
  this->got_ip4_.store(false, std::memory_order_release);
  this->got_ip6_.store(false, std::memory_order_release);
  esp_netif_action_disconnected(this->netif_, nullptr, 0, nullptr);
}

void USBWifi::ip_event_handler_(void *arg, esp_event_base_t base, int32_t id, void *data) {
  auto *self = static_cast<USBWifi *>(arg);
  if (id == IP_EVENT_ETH_GOT_IP) {
    const auto *event = static_cast<const ip_event_got_ip_t *>(data);
    if (event->esp_netif != self->netif_)
      return;
    self->got_ip4_.store(true, std::memory_order_release);
    const esp_ip4_addr_t ip = event->ip_info.ip;
    self->defer([ip]() { ESP_LOGI(TAG, "Got IP " IPSTR, IP2STR(&ip)); });
  } else if (id == IP_EVENT_ETH_LOST_IP) {
    const auto *event = static_cast<const ip_event_got_ip_t *>(data);
    if (event->esp_netif != self->netif_)
      return;
    self->got_ip4_.store(false, std::memory_order_release);
#if USE_NETWORK_IPV6
  } else if (id == IP_EVENT_GOT_IP6) {
    const auto *event = static_cast<const ip_event_got_ip6_t *>(data);
    if (event->esp_netif != self->netif_)
      return;
    self->got_ip6_.store(true, std::memory_order_release);
#endif
  }
  network::interface_state_changed();
}

}

#endif
