#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

#ifdef USE_BT_PAIRING_STORAGE
#include "esphome/components/storage/storage.h"
#include "esphome/components/storage/storage_worker.h"
#endif
#ifdef USE_BT_PAIRING_LE
#include "esphome/components/esp32_ble_tracker/esp32_ble_tracker.h"
#endif
#ifdef USE_BT_CLASSIC
#include "esphome/components/bt_host/gap_classic.h"
#endif
#if defined(USE_BT_PAIRING_HID) || defined(USE_BT_OFFLOAD)
#include "esphome/components/hid/hid_input.h"
#endif

#include <atomic>
#include <deque>
#include <string>
#include <vector>

namespace esphome::bt_host {

enum class Transport : uint8_t { CLASSIC = 0, LE = 1 };

// One paired device, in the layout the preferences blob and the file hold.
struct PairingRecord {
  uint8_t address[6];
  uint8_t transport;      // Transport
  uint8_t address_type;   // LE: esp_ble_addr_type_t
  uint32_t slot;          // fnv1 hash of the owning bt_hid / ble_client_hid id
  uint32_t device_class;  // Classic: Class of Device; LE: appearance; 0 if unknown
  char name[32];          // NUL-terminated
};
static_assert(sizeof(PairingRecord) == 48, "PairingRecord is a storage format");

// BROADCAST: a BLE device that only advertises (buttons, remotes), heard without a connection.
enum class DeviceKind : uint8_t { HID = 0, AUDIO = 1, BROADCAST = 2 };

#ifdef USE_BT_PAIRING_LE
/// FNV-1a over the manufacturer and service data of an advertisement.
uint32_t advertisement_hash(const ble_device_base::ESPBTDevice &device);
#endif

/// A device the pairing scan found.
struct ScannedDevice {
  uint8_t address[6];
  Transport transport;
  DeviceKind kind;
  uint8_t address_type;   // LE: esp_ble_addr_type_t
  uint32_t device_class;  // Classic: Class of Device; LE: appearance; 0 if unknown
  std::string name;
};

/// What a device picked from the pairing scan is handed to: bt_hid and ble_client_hid slots,
/// a2dp_source.
class PairingTarget {
 public:
  virtual ~PairingTarget() = default;
  virtual bool pairs(Transport transport, DeviceKind kind) const = 0;
  /// The slot its pairing records carry; 0 when it keeps none.
  virtual uint32_t pairing_slot() const = 0;
  /// It can take a new device without replacing one.
  virtual bool is_free() const = 0;
  /// Main loop. False when it cannot pair now.
  virtual bool pair_device(const ScannedDevice &device) = 0;
  virtual bool is_device_connected() const = 0;
  /// Connect to its device, and keep reconnecting.
  virtual void connect_device() = 0;
  /// Disconnect from its device, and stay disconnected until connect_device().
  virtual void disconnect_device() = 0;
  /// Stop a pairing it is running; the device paired before stays.
  virtual void cancel_device_pairing() {}
  /// Its slot keeps several devices (one connected at a time); else a new one replaces the old.
  virtual bool holds_many() const { return false; }
  /// The device of its slot connected now (holds_many), else nullptr.
  virtual const uint8_t *connected_address() const { return nullptr; }
  /// One of its devices: connected, connect to it (the one connected first goes), disconnect it.
  virtual bool is_address_connected(const uint8_t *address) const { return this->is_device_connected(); }
  virtual void connect_address(const uint8_t *address) { this->connect_device(); }
  virtual void disconnect_address(const uint8_t *address) { this->disconnect_device(); }
};

class BTHostSelect;

class DevicePicker {
 public:
  virtual void pair_with(size_t index) = 0;
};

struct HostRecord {
  uint8_t address[6];
  Transport transport;
  uint8_t kinds;
  bool audio;
  bool audio_slot;
  const char *name;
};

class Host {
 public:
  virtual bool host_active() const = 0;
  virtual void host_scan(uint32_t duration_ms) = 0;
  virtual void host_cancel_scan() = 0;
  virtual bool host_scanning() const = 0;
  virtual const std::vector<ScannedDevice> &host_found() const = 0;
  virtual void host_pair_found(size_t index) = 0;
  virtual bool host_pair(const std::string &address) = 0;
  virtual bool host_connect(const std::string &address) = 0;
  virtual bool host_disconnect(const std::string &address) = 0;
  virtual bool host_forget(const std::string &address) = 0;
  virtual bool host_is_connected(const std::string &address) const = 0;
  virtual size_t host_record_count() const = 0;
  virtual bool host_record(size_t index, HostRecord &out) const = 0;
  virtual bool host_paired(const uint8_t *address) const = 0;
  virtual uint8_t host_device_kinds() const = 0;
  virtual void host_pair_cancel() = 0;
  virtual bool host_pair_reply(const std::string &code) { return false; }
  virtual bool host_pair_preset() { return false; }
  virtual bool host_code_is_pin() const { return false; }
  virtual bool host_has_preset_pin() const { return false; }

 protected:
  ~Host() = default;
};

class AudioHost {
 public:
  virtual bool audio_running() const = 0;
  virtual bool audio_connected() const = 0;
  virtual bool audio_streaming() const = 0;
  virtual bool audio_paging() const = 0;
  virtual bool audio_stored() const = 0;
  virtual std::string audio_name() = 0;
  virtual int32_t audio_delay_ms() const = 0;
  virtual void audio_set_delay_ms(int32_t ms) = 0;
  virtual void audio_set_paging(bool paging) = 0;
  virtual void audio_set_paging_interval(uint32_t seconds) = 0;
  virtual void audio_set_reconnect_paused(bool paused) = 0;
  virtual size_t audio_write(const uint8_t *data, size_t length, uint32_t ticks_to_wait) { return length; }
  virtual void audio_clear() {}
  virtual bool audio_has_data() const { return false; }
  virtual void audio_set_speaker_active(bool active) {}
  virtual void audio_set_speaker_finishing() {}
  virtual void audio_set_volume(uint8_t volume) {}
  virtual uint32_t audio_take_played_frames() { return 0; }

 protected:
  ~AudioHost() = default;
};

Host *active_host();
void set_active_host(Host *host);
AudioHost *active_audio();
void set_active_audio(AudioHost *audio);
void audio_changed();
CallbackManager<void()> &audio_callbacks();
void set_audio_paging(bool paging);
void set_audio_paging_interval(uint32_t seconds);
void set_audio_reconnect_paused(bool paused);
inline bool is_prompt_status(const std::string &message) { return message.rfind("Type ", 0) == 0; }

#if defined(USE_BT_PAIRING_HID) || defined(USE_BT_OFFLOAD)
uint8_t device_class_kinds(uint8_t transport, uint32_t device_class);
#endif

// The devices paired through bt_hid and ble_client_hid slots, kept across reboots in
// preferences or in a file on a storage. Bond keys stay in Bluedroid's own NVS store;
// forgetting a device also deletes its bond there.
// With max_hid_devices, it is also the HID input of every HID device paired through it: keys,
// typed text (in its layout), pointer and controls, each from the device event_device() names.
class BTHost : public Component,
               public DevicePicker,
               public Host
#ifdef USE_BT_PAIRING_LE
    ,
                  public esp32_ble_tracker::ESPBTDeviceListener
#endif
#ifdef USE_BT_PAIRING_HID
    ,
                  public hid::HIDInput
#endif
{
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  bool teardown() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  void set_max_devices(uint8_t max_devices) { this->max_devices_ = max_devices; }
  void set_preference_key(uint32_t key) { this->preference_key_ = key; }
#ifdef USE_BT_PAIRING_STORAGE
  void set_file(const char *file) { this->file_ = file; }
#endif

  /// False until the database has been read; slots wait for it before connecting.
  bool is_loaded() const { return this->loaded_; }
  const std::vector<PairingRecord> &records() const { return this->records_; }
  const PairingRecord *find_slot(uint32_t slot) const;
  const PairingRecord *find_address(const uint8_t *address) const;

  /// Adds the record, replacing the one of the same slot or address. False when full.
  bool store(const PairingRecord &record);
  void forget_slot(uint32_t slot);
  bool forget_address(const uint8_t *address);
  void forget_all();
  void log_records() const;
  /// Deletes Bluedroid's bond with the device, without touching the database.
  static void delete_bond(const uint8_t *address, Transport transport);

  /// Called for every forgotten record, before its bond is deleted.
  template<typename F> void add_on_forget_callback(F &&callback) {
    this->forget_callbacks_.add(std::forward<F>(callback));
  }

  void add_target(PairingTarget *target);
  /// HID slots in use at most (Bluetooth Classic: connected devices, BLE: paired ones); 0: no limit.
  void set_max_hid_devices(uint8_t max) { this->max_hid_devices_ = max; }
#ifdef USE_BT_PAIRING_HID
  /// A slot's HID input, forwarded as this one's.
  void add_hid_slot(hid::HIDInput *input, PairingTarget *target);
  /// Main loop: what the connected slots' devices are.
  uint8_t get_device_kinds() const override;
  uint32_t get_button_mask() const override;
  /// The device the HID event being handled came from: its name, else its address.
  const std::string &event_device() const { return this->event_device_; }
  /// The paired devices of its HID slots ("bt:AA:BB:CC:DD:EE:FF"); each types with its own layout.
  void list_devices(std::vector<hid::InputDevice> &out) const override;
  /// HIDDeviceKind bits a paired device announced: Classic in its Class of Device, LE in its appearance.
  static uint8_t record_kinds(const PairingRecord &record);
  void set_device_layout(const std::string &key, const hid::KeyboardLayout *layout) override;
  /// The HID slot the device (bt:MAC) is connected to.
  hid::HIDInput *device_input(const std::string &key) override;
  /// Pad outputs go to every slot's device.
  void rumble(uint8_t strong, uint8_t weak, uint32_t duration_ms) override {
    hid::HIDInput::rumble(strong, weak, 0);
    for (auto *input : this->hid_slots_)
      input->rumble(strong, weak, duration_ms);
  }
  void set_player_led(uint8_t player) override {
    hid::HIDInput::set_player_led(player);
    for (auto *input : this->hid_slots_)
      input->set_player_led(player);
  }
  void set_light_bar(uint8_t red, uint8_t green, uint8_t blue) override {
    hid::HIDInput::set_light_bar(red, green, blue);
    for (auto *input : this->hid_slots_)
      input->set_light_bar(red, green, blue);
  }
#endif
  /// A slot's device: its name, else its address; "" when it has none.
  std::string device_label(const PairingTarget *target) const;

  // From the slots, main loop.
  void on_pin_request(const PairingTarget *target, const std::string &pin);
  void on_passkey(const PairingTarget *target, uint32_t passkey);
  void on_connection(const PairingTarget *target, bool connected);

  /// By address, "AA:BB:CC:DD:EE:FF". False when no listed / paired device has it.
  bool pair_address(const std::string &address);
  bool connect(const std::string &address);
  bool disconnect(const std::string &address);
  bool unpair(const std::string &address);
  bool is_connected(const std::string &address) const;
  /// (device, connected) whenever a paired device connects or disconnects.
  template<typename F> void add_on_connection_callback(F &&callback) {
    this->connection_callbacks_.add(std::forward<F>(callback));
  }
  /// A configured slot owns this slot id; a record of any other id is left from an old config.
  bool slot_in_use(uint32_t slot) const;
  void set_device_select(BTHostSelect *select) { this->device_select_ = select; }
  static constexpr size_t MAX_SCANNED = 16;
  /// Lists the Bluetooth Classic and LE devices that can be paired, for duration_ms.
  void scan(uint32_t duration_ms);
  /// Stops the scan and drops a pick waiting for it to stop.
  void cancel_scan();
  bool is_scanning() const { return this->scanning_.load(); }
  const std::vector<ScannedDevice> &scanned_devices() const { return this->scanned_; }
  /// Pairs a listed device through the slot or source that takes its kind.
  void pair_with(size_t index) override;
  /// What the scan and a pick do, for the log, a screen or Home Assistant.
  /// Main loop: the scan's list changed (a device found or named), while the scan still runs too.
  template<typename F> void add_on_scanned_callback(F &&callback) {
    this->scanned_callbacks_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_status_callback(F &&callback) {
    this->status_callbacks_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_records_callback(F &&callback) {
    this->records_callbacks_.add(std::forward<F>(callback));
  }
#ifdef USE_BT_PAIRING_LE
  bool parse_device(const ble_device_base::ESPBTDevice &device) override;
#endif

  bool host_active() const override;
  void host_scan(uint32_t duration_ms) override { this->scan(duration_ms); }
  void host_cancel_scan() override { this->cancel_scan(); }
  bool host_scanning() const override { return this->is_scanning(); }
  const std::vector<ScannedDevice> &host_found() const override { return this->scanned_; }
  void host_pair_found(size_t index) override { this->pair_with(index); }
  bool host_pair(const std::string &address) override { return this->pair_address(address); }
  bool host_connect(const std::string &address) override { return this->connect(address); }
  bool host_disconnect(const std::string &address) override { return this->disconnect(address); }
  bool host_forget(const std::string &address) override { return this->unpair(address); }
  bool host_is_connected(const std::string &address) const override { return this->is_connected(address); }
  size_t host_record_count() const override { return this->records_.size(); }
  bool host_record(size_t index, HostRecord &out) const override;
  bool host_paired(const uint8_t *address) const override { return this->find_address(address) != nullptr; }
  uint8_t host_device_kinds() const override;
  void host_pair_cancel() override { this->cancel_scan(); }

 protected:
  bool is_audio_slot_(uint32_t slot) const;
  void records_changed_() { this->records_callbacks_.call(); }
  CallbackManager<void()> records_callbacks_;
  void status_(const std::string &message);
  void add_scanned_(const ScannedDevice &device);
  void publish_scanned_();
  PairingTarget *target_for_(const ScannedDevice &device, const char **reason) const;
  PairingTarget *target_of_(const uint8_t *address) const;
  void migrate_records_();
  bool slot_holds_many_(uint32_t slot) const;
  void dispatch_(const ScannedDevice &device, PairingTarget *target);
  void scan_loop_();
#ifdef USE_BT_CLASSIC
  static bool gap_handler_(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param, void *arg);
#endif
  static void remove_target_(void *self, void *, void *target);

  enum class LoadResult : uint8_t { OK, EMPTY, RETRY };
  LoadResult load_();
  bool save_();
  bool decode_(const uint8_t *data, size_t length);
  std::vector<uint8_t> encode_(bool fixed_size) const;
  void forget_index_(size_t index);
  void device_label_into_(const PairingTarget *target, std::string &out) const;
#ifdef USE_BT_PAIRING_STORAGE
  storage::PathStorage *resolve_file_(const char **rel);
  // The file, through the storage worker (the main loop never waits for it): read once, written
  // anew (a .tmp moved over it) after each change.
  void file_load_();
  void file_read_next_();
  void file_loaded_(LoadResult result);
  void file_save_();
  void file_failed_(const char *what, storage::StorageError err);
  size_t encode_into_(uint8_t *out) const;
#endif

  std::vector<PairingRecord> records_;
  CallbackManager<void(const PairingRecord &)> forget_callbacks_;
  CallbackManager<void(const std::string &)> status_callbacks_;
  CallbackManager<void()> scanned_callbacks_;
  CallbackManager<void(const std::string &, bool)> connection_callbacks_;
#ifdef USE_BT_PAIRING_HID
  std::string event_device_;
#endif
  ScannedDevice dispatched_{};
  const PairingTarget *dispatched_target_{nullptr};
  uint8_t max_hid_devices_{0};
  std::vector<PairingTarget *> targets_;
#ifdef USE_BT_PAIRING_HID
  std::vector<hid::HIDInput *> hid_slots_;
  std::vector<PairingTarget *> hid_targets_;  // the slots' targets, as hid_slots_
  struct DeviceLayout {
    uint8_t address[6];
    const hid::KeyboardLayout *layout;
  };
  std::vector<DeviceLayout> device_layouts_;
  /// The layout of the device a slot holds now; null: this input's own.
  const hid::KeyboardLayout *slot_layout_(const PairingTarget *target) const;
  void devices_changed_() { this->devices_cb_.call(); }
#endif
  std::vector<ScannedDevice> scanned_;
  BTHostSelect *device_select_{nullptr};
  Mutex found_lock_;
  std::deque<ScannedDevice> found_;  // Classic results from the BTC task
  ScannedDevice pending_{};
  PairingTarget *pending_target_{nullptr};
  uint32_t scan_until_{0};
  std::vector<std::pair<uint64_t, uint32_t>> adv_hashes_;  // first payload heard per address
  bool list_broadcast_{false};
  std::atomic<bool> scanning_{false};
  std::atomic<bool> classic_discovering_{false};
  ESPPreferenceObject pref_;
  uint32_t preference_key_{0};
  uint32_t next_attempt_ms_{0};
#ifdef USE_BT_PAIRING_STORAGE
  const char *file_{nullptr};
  uint8_t *io_buf_{nullptr};  // PSRAM, a whole database
  size_t io_len_{0};
  size_t io_got_{0};
  storage::PathStorage *io_storage_{nullptr};
  const char *io_rel_{nullptr};
  std::string io_tmp_;
  storage::StreamHandle io_handle_{};
  bool io_busy_{false};
  bool stop_saved_{false};
  uint32_t change_gen_{0};  // counts the changes; the one a write took
  uint32_t save_gen_{0};
#endif
  uint8_t max_devices_{8};
  bool loaded_{false};
  bool dirty_{false};
};

template<typename... Ts> class ForgetAllAction : public Action<Ts...>, public Parented<BTHost> {
 public:
  void play(const Ts &...x) override { this->parent_->forget_all(); }
};

template<typename... Ts> class ForgetAction : public Action<Ts...>, public Parented<BTHost> {
 public:
  TEMPLATABLE_VALUE(std::string, address)
  void play(const Ts &...x) override;
};

class HostRef {
 public:
  void set_host(Host *host) { this->fixed_ = host; }

 protected:
  Host *host_() const { return this->fixed_ != nullptr ? this->fixed_ : active_host(); }
  Host *fixed_{nullptr};
};

template<typename... Ts> class ScanAction : public Action<Ts...>, public HostRef {
 public:
  TEMPLATABLE_VALUE(uint32_t, duration)
  void play(const Ts &...x) override {
    if (Host *host = this->host_(); host != nullptr)
      host->host_scan(this->duration_.value(x...));
  }
};

template<typename... Ts> class CancelScanAction : public Action<Ts...>, public HostRef {
 public:
  void play(const Ts &...x) override {
    if (Host *host = this->host_(); host != nullptr)
      host->host_cancel_scan();
  }
};

class StatusTrigger : public Trigger<std::string> {
 public:
  explicit StatusTrigger(BTHost *parent) {
    parent->add_on_status_callback([this](const std::string &message) { this->trigger(message); });
  }
};

class ScannedTrigger : public Trigger<> {
 public:
  explicit ScannedTrigger(BTHost *parent) {
    parent->add_on_scanned_callback([this]() { this->trigger(); });
  }
};

class RecordsTrigger : public Trigger<> {
 public:
  explicit RecordsTrigger(BTHost *parent) {
    parent->add_on_records_callback([this]() { this->trigger(); });
  }
};

#ifdef USE_BT_PAIRING_HID
class DevicesTrigger : public Trigger<> {
 public:
  explicit DevicesTrigger(BTHost *parent) {
    parent->add_on_devices_callback([this]() { this->trigger(); });
  }
};
#endif

class ConnectionTrigger : public Trigger<std::string> {
 public:
  ConnectionTrigger(BTHost *parent, bool connected) {
    parent->add_on_connection_callback([this, connected](const std::string &device, bool state) {
      if (state == connected)
        this->trigger(device);
    });
  }
};

enum class HostAddressCommand : uint8_t { PAIR, CONNECT, DISCONNECT, UNPAIR };

template<HostAddressCommand C, typename... Ts> class HostAddressAction : public Action<Ts...>, public HostRef {
 public:
  TEMPLATABLE_VALUE(std::string, address)
  void play(const Ts &...x) override {
    Host *host = this->host_();
    if (host == nullptr)
      return;
    const std::string address = this->address_.value(x...);
    if (address.empty())
      return;
    if (C == HostAddressCommand::PAIR)
      host->host_pair(address);
    else if (C == HostAddressCommand::CONNECT)
      host->host_connect(address);
    else if (C == HostAddressCommand::DISCONNECT)
      host->host_disconnect(address);
    else
      host->host_forget(address);
  }
};
template<typename... Ts> using PairAction = HostAddressAction<HostAddressCommand::PAIR, Ts...>;
template<typename... Ts> using ConnectAction = HostAddressAction<HostAddressCommand::CONNECT, Ts...>;
template<typename... Ts> using DisconnectAction = HostAddressAction<HostAddressCommand::DISCONNECT, Ts...>;
template<typename... Ts> using UnpairAction = HostAddressAction<HostAddressCommand::UNPAIR, Ts...>;

template<typename... Ts> class IsConnectedCondition : public Condition<Ts...>, public HostRef {
 public:
  TEMPLATABLE_VALUE(std::string, address)
  bool check(const Ts &...x) override {
    Host *host = this->host_();
    if (host == nullptr)
      return false;
    const std::string address = this->address_.value(x...);
    return !address.empty() && host->host_is_connected(address);
  }
};

template<typename... Ts> class IsActiveCondition : public Condition<Ts...>, public HostRef {
 public:
  bool check(const Ts &...x) override {
    Host *host = this->host_();
    return host != nullptr && host->host_active();
  }
};

template<typename... Ts> class IsScanningCondition : public Condition<Ts...>, public HostRef {
 public:
  bool check(const Ts &...x) override {
    Host *host = this->host_();
    return host != nullptr && host->host_scanning();
  }
};

template<typename... Ts> class HasDeviceKindCondition : public Condition<Ts...>, public HostRef {
 public:
  TEMPLATABLE_VALUE(int, kinds)
  bool check(const Ts &...x) override {
    Host *host = this->host_();
    return host != nullptr && (host->host_device_kinds() & this->kinds_.value(x...)) != 0;
  }
};

template<typename... Ts> class PairFoundAction : public Action<Ts...>, public HostRef {
 public:
  TEMPLATABLE_VALUE(int, index)
  void play(const Ts &...x) override {
    Host *host = this->host_();
    if (host == nullptr)
      return;
    const int index = this->index_.value(x...);
    if (index >= 0 && static_cast<size_t>(index) < host->host_found().size())
      host->host_pair_found(static_cast<size_t>(index));
  }
};

template<typename... Ts> class PairReplyAction : public Action<Ts...>, public HostRef {
 public:
  TEMPLATABLE_VALUE(std::string, code)
  void play(const Ts &...x) override {
    if (Host *host = this->host_(); host != nullptr)
      host->host_pair_reply(this->code_.value(x...));
  }
};

template<typename... Ts> class PairCancelAction : public Action<Ts...>, public HostRef {
 public:
  void play(const Ts &...x) override {
    if (Host *host = this->host_(); host != nullptr)
      host->host_pair_cancel();
  }
};

template<typename... Ts> class PairPresetAction : public Action<Ts...>, public HostRef {
 public:
  void play(const Ts &...x) override {
    if (Host *host = this->host_(); host != nullptr)
      host->host_pair_preset();
  }
};

template<typename... Ts> class CodeIsPinCondition : public Condition<Ts...>, public HostRef {
 public:
  bool check(const Ts &...x) override {
    Host *host = this->host_();
    return host != nullptr && host->host_code_is_pin();
  }
};

template<typename... Ts> class HasPresetPinCondition : public Condition<Ts...>, public HostRef {
 public:
  bool check(const Ts &...x) override {
    Host *host = this->host_();
    return host != nullptr && host->host_has_preset_pin();
  }
};

template<typename... Ts> class StatusIsPromptCondition : public Condition<Ts...> {
 public:
  TEMPLATABLE_VALUE(std::string, message)
  bool check(const Ts &...x) override { return is_prompt_status(this->message_.value(x...)); }
};

template<typename... Ts> class StateReadAction : public Action<Ts...>, public HostRef {
 public:
  Trigger<bool, int, int> *get_read_trigger() { return &this->read_trigger_; }
  void play(const Ts &...x) override {
    Host *host = this->host_();
    if (host == nullptr) {
      this->read_trigger_.trigger(false, 0, 0);
      return;
    }
    this->read_trigger_.trigger(host->host_scanning(), static_cast<int>(host->host_found().size()),
                                static_cast<int>(host->host_record_count()));
  }

 protected:
  Trigger<bool, int, int> read_trigger_;
};

template<typename... Ts> class FoundReadAction : public Action<Ts...>, public HostRef {
 public:
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, offset)
  Trigger<int, std::string, std::string, int, bool, bool> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<int> *get_missing_trigger() { return &this->missing_trigger_; }
  void play(const Ts &...x) override {
    const int index = this->index_.value(x...) + (this->offset_.has_value() ? this->offset_.value(x...) : 0);
    Host *host = this->host_();
    if (host == nullptr || index < 0 || static_cast<size_t>(index) >= host->host_found().size()) {
      this->missing_trigger_.trigger(index);
      return;
    }
    const ScannedDevice &device = host->host_found()[static_cast<size_t>(index)];
    char mac[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
    format_mac_addr_upper(device.address, mac);
    this->read_trigger_.trigger(index, device.name, std::string(mac), static_cast<int>(device.kind),
                                device.transport == Transport::LE, host->host_paired(device.address));
  }

 protected:
  Trigger<int, std::string, std::string, int, bool, bool> read_trigger_;
  Trigger<int> missing_trigger_;
};

template<typename... Ts> class RecordReadAction : public Action<Ts...>, public HostRef {
 public:
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, offset)
  Trigger<int, std::string, std::string, bool, bool, int, bool> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<int> *get_missing_trigger() { return &this->missing_trigger_; }
  void play(const Ts &...x) override {
    const int index = this->index_.value(x...) + (this->offset_.has_value() ? this->offset_.value(x...) : 0);
    Host *host = this->host_();
    HostRecord record{};
    if (host == nullptr || index < 0 || !host->host_record(static_cast<size_t>(index), record)) {
      this->missing_trigger_.trigger(index);
      return;
    }
    char mac[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
    format_mac_addr_upper(record.address, mac);
    const std::string address(mac);
    this->read_trigger_.trigger(index, std::string(record.name != nullptr ? record.name : ""), address,
                                record.transport == Transport::LE, host->host_is_connected(address),
                                static_cast<int>(record.kinds), record.audio_slot);
  }

 protected:
  Trigger<int, std::string, std::string, bool, bool, int, bool> read_trigger_;
  Trigger<int> missing_trigger_;
};

inline bool find_connected(Host *host, int wanted, HostRecord &record, std::string &address) {
  if (host == nullptr || wanted < 0)
    return false;
  int found = 0;
  const size_t count = host->host_record_count();
  for (size_t i = 0; i < count; i++) {
    if (!host->host_record(i, record))
      continue;
    char mac[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
    format_mac_addr_upper(record.address, mac);
    address = mac;
    if (host->host_is_connected(address) && found++ == wanted)
      return true;
  }
  return false;
}

template<typename... Ts> class HasConnectedCondition : public Condition<Ts...>, public HostRef {
 public:
  TEMPLATABLE_VALUE(int, index)
  bool check(const Ts &...x) override {
    HostRecord record{};
    std::string address;
    return find_connected(this->host_(), this->index_.value(x...), record, address);
  }
};

template<typename... Ts> class ConnectedReadAction : public Action<Ts...>, public HostRef {
 public:
  TEMPLATABLE_VALUE(int, index)
  Trigger<int, std::string, std::string, bool, int, bool> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<int> *get_missing_trigger() { return &this->missing_trigger_; }
  void play(const Ts &...x) override {
    const int index = this->index_.value(x...);
    HostRecord record{};
    std::string address;
    if (!find_connected(this->host_(), index, record, address)) {
      this->missing_trigger_.trigger(index);
      return;
    }
    this->read_trigger_.trigger(index, std::string(record.name != nullptr ? record.name : ""), address,
                                record.transport == Transport::LE, static_cast<int>(record.kinds), record.audio);
  }

 protected:
  Trigger<int, std::string, std::string, bool, int, bool> read_trigger_;
  Trigger<int> missing_trigger_;
};

template<typename... Ts> class AudioReadAction : public Action<Ts...> {
 public:
  Trigger<std::string, bool, bool, bool, int> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<> *get_none_trigger() { return &this->none_trigger_; }
  void play(const Ts &...x) override {
    AudioHost *audio = active_audio();
    if (audio == nullptr || !audio->audio_stored()) {
      this->none_trigger_.trigger();
      return;
    }
    this->read_trigger_.trigger(audio->audio_name(), audio->audio_connected(), audio->audio_streaming(),
                                audio->audio_paging(), static_cast<int>(audio->audio_delay_ms()));
  }

 protected:
  Trigger<std::string, bool, bool, bool, int> read_trigger_;
  Trigger<> none_trigger_;
};

template<typename... Ts> class AudioSetDelayAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, delay)
  void set_step(int step) { this->step_ = step; }
  void play(const Ts &...x) override {
    AudioHost *audio = active_audio();
    if (audio == nullptr || !audio->audio_connected())
      return;
    int value = this->delay_.value(x...);
    if (this->step_ > 1) {
      const int half = this->step_ / 2;
      value = value >= 0 ? (value + half) / this->step_ * this->step_ : -((-value + half) / this->step_ * this->step_);
    }
    audio->audio_set_delay_ms(static_cast<int32_t>(value));
  }

 protected:
  int step_{1};
};

template<typename... Ts> class AudioSetPagingAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(bool, paging)
  void play(const Ts &...x) override { set_audio_paging(this->paging_.value(x...)); }
};

template<typename... Ts> class AudioSetPagingIntervalAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, seconds)
  void play(const Ts &...x) override {
    const int seconds = this->seconds_.value(x...);
    if (seconds > 0 && seconds <= 0xFFFF)
      set_audio_paging_interval(static_cast<uint32_t>(seconds));
  }
};

template<typename... Ts> class AudioSetReconnectPausedAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(bool, paused)
  void play(const Ts &...x) override { set_audio_reconnect_paused(this->paused_.value(x...)); }
};

template<typename... Ts> class AudioIsPagingCondition : public Condition<Ts...> {
 public:
  bool check(const Ts &...x) override {
    AudioHost *audio = active_audio();
    return audio != nullptr && audio->audio_paging();
  }
};

template<typename... Ts> class AudioIsConnectedCondition : public Condition<Ts...> {
 public:
  bool check(const Ts &...x) override {
    AudioHost *audio = active_audio();
    return audio != nullptr && audio->audio_connected();
  }
};

#ifdef USE_BT_PAIRING_HID
/// on_key: (device, key, pressed); with a key set, only that one.
class DeviceKeyTrigger : public Trigger<std::string, std::string, bool> {
 public:
  explicit DeviceKeyTrigger(BTHost *parent) {
    parent->add_on_key_event_callback([this, parent](uint16_t page, uint16_t usage, bool pressed) {
      if (this->any_ || (page == this->page_ && usage == this->usage_))
        this->trigger(parent->event_device(), hid::key_name(page, usage), pressed);
    });
  }
  void set_key(uint16_t page, uint16_t usage) {
    this->page_ = page;
    this->usage_ = usage;
    this->any_ = false;
  }

 protected:
  uint16_t page_{0};
  uint16_t usage_{0};
  bool any_{true};
};

class DeviceTextTrigger : public Trigger<std::string, std::string> {
 public:
  explicit DeviceTextTrigger(BTHost *parent) {
    parent->add_on_text_callback(
        [this, parent](const std::string &text) { this->trigger(parent->event_device(), text); });
  }
};

class DevicePointerTrigger : public Trigger<std::string, int, int, int, int, int> {
 public:
  explicit DevicePointerTrigger(BTHost *parent) {
    parent->add_on_pointer_callback(
        [this, parent](int16_t dx, int16_t dy, int16_t wheel, int16_t pan, uint8_t buttons) {
          this->trigger(parent->event_device(), dx, dy, wheel, pan, buttons);
        });
  }
};

class DeviceControlTrigger : public Trigger<std::string, std::string, int> {
 public:
  explicit DeviceControlTrigger(BTHost *parent) {
    parent->add_on_control_callback([this, parent](uint16_t page, uint16_t usage, int32_t value) {
      this->trigger(parent->event_device(), hid::key_name(page, usage), value);
    });
  }
};
#endif

template<typename... Ts> class LogAction : public Action<Ts...>, public Parented<BTHost> {
 public:
  void play(const Ts &...x) override { this->parent_->log_records(); }
};

bool parse_address(const std::string &text, uint8_t *address);

template<typename... Ts> void ForgetAction<Ts...>::play(const Ts &...x) {
  uint8_t address[6];
  if (parse_address(this->address_.value(x...), address))
    this->parent_->forget_address(address);
}

}  // namespace esphome::bt_host

#endif  // USE_ESP32
