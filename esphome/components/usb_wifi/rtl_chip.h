#pragma once

#include "esphome/core/defines.h"

#ifdef USE_USB_WIFI

#include <cstddef>
#include <cstdint>

namespace esphome::usb_wifi {

class ChipBus {
 public:
  virtual bool bus_read(uint16_t address, uint8_t *data, uint16_t length) = 0;
  virtual bool bus_write(uint16_t address, const uint8_t *data, uint16_t length) = 0;
};

struct RegValue8 {
  uint16_t reg;
  uint8_t val;
};

struct RegValue32 {
  uint16_t reg;
  uint32_t val;
};

struct RfValue {
  uint8_t reg;
  uint32_t val;
};

enum class RfPath : uint8_t { A = 0, B = 1 };

static constexpr uint8_t TX_QUEUE_BE = 0x00;
static constexpr uint8_t TX_QUEUE_BK = 0x02;
static constexpr uint8_t TX_QUEUE_VI = 0x05;
static constexpr uint8_t TX_QUEUE_VO = 0x07;
static constexpr uint8_t TX_QUEUE_BEACON = 0x10;
static constexpr uint8_t TX_QUEUE_HIGH = 0x11;
static constexpr uint8_t TX_QUEUE_MGNT = 0x12;
static constexpr uint8_t TX_QUEUE_CMD = 0x13;
static constexpr uint8_t TX_QUEUE_COUNT = 0x14;

struct TxFrameInfo {
  uint16_t length;
  uint16_t sequence;
  uint8_t queue;
  bool broadcast;
  bool encrypted;
  bool management;
  bool data;
  bool qos;
  bool sgi;
};

static constexpr uint8_t RX_REPORT_NONE = 0;
static constexpr uint8_t RX_REPORT_VALID = 1;
static constexpr uint8_t RX_REPORT_INVALID = 2;

struct RxFrame {
  const uint8_t *frame;
  uint16_t length;
  int8_t rssi;
  bool crc_error;
  bool icv_error;
  bool decrypted;
  bool c2h;
  uint8_t report;
};

enum class LinkType : uint8_t { NONE, STATION };

enum class RtlId : uint8_t { UNKNOWN, R8188C, R8188R, R8191C, R8192C, R8188E, R8188F, R8191E, R8192E, R8723B };

struct PowerDiff {
  int8_t a;
  int8_t b;
};

class RtlChip {
 public:
  RtlChip(ChipBus *bus, uint8_t out_endpoints) : bus_(bus), nr_out_eps_(out_endpoints) {}
  virtual ~RtlChip() = default;

  bool failed() const { return this->failed_; }
  bool probe();
  bool init_device(const uint8_t *firmware, size_t length);
  bool start();
  void set_station(const uint8_t *mac);

  void set_channel(uint8_t channel, bool ht);
  void set_scan_mode(bool scanning);
  void set_bssid(const uint8_t *bssid);
  void clear_bssid();
  void set_erp(bool short_preamble, bool short_slot);
  void set_basic_rates(uint32_t rate_cfg);
  void join_bss(uint32_t rate_mask, bool sgi, uint16_t aid);
  void leave_bss();
  void refresh_rate_mask(int signal, uint16_t wireless_mode, uint32_t supported_mask, bool sgi, bool force);
  void write_key(uint8_t index, uint8_t key_id, bool pairwise, const uint8_t *mac, const uint8_t *key);
  void clear_key(uint8_t index);
  void clear_all_keys();

  virtual const char *firmware_name() const = 0;
  virtual const char *name() const = 0;
  virtual size_t tx_desc_size() const = 0;
  virtual size_t rx_desc_size() const = 0;
  virtual void fill_tx_desc(uint8_t *desc, const TxFrameInfo &info) = 0;
  virtual size_t parse_rx_desc(const uint8_t *buffer, size_t length, RxFrame &frame) = 0;
  virtual void handle_tx_report(const uint8_t *report, size_t length, bool valid) {}

  const uint8_t *mac() const { return this->mac_; }
  uint8_t tx_paths() const { return this->tx_paths_; }
  uint8_t rx_paths() const { return this->rx_paths_; }
  uint8_t out_endpoint_index(uint8_t queue) const { return this->queue_endpoint_[queue]; }

 protected:
  uint8_t read8(uint16_t address);
  uint16_t read16(uint16_t address);
  uint32_t read32(uint16_t address);
  void write8(uint16_t address, uint8_t value);
  void write16(uint16_t address, uint16_t value);
  void write32(uint16_t address, uint32_t value);
  void write_n(uint16_t address, const uint8_t *data, uint16_t length);
  void delay_us(uint32_t us);
  void delay_ms(uint32_t ms);

  uint32_t read_rfreg(RfPath path, uint8_t reg);
  void write_rfreg(RfPath path, uint8_t reg, uint32_t data);
  void write32_mask(uint16_t address, uint32_t mask, uint32_t value);

  bool read_efuse_(uint8_t *map);
  bool read_efuse8_(uint16_t offset, uint8_t *data);
  virtual void reset_8051_();
  bool download_firmware_(const uint8_t *data, size_t length);
  bool start_firmware_();
  bool init_mac_();
  bool init_phy_regs_(const RegValue32 *table);
  void init_phy_bb_();
  bool init_rf_regs_(const RfValue *table, RfPath path);
  bool init_phy_rf_(const RfValue *table, RfPath path);
  bool auto_llt_table_();
  bool llt_write_(uint8_t address, uint8_t data);
  bool init_llt_table_();
  virtual bool llt_init_() { return this->auto_llt_table_(); }
  bool init_queue_priority_();
  void init_queue_reserved_page_();
  virtual void set_crystal_cap_(uint8_t crystal_cap);
  void set_crystal_cap_field_(uint16_t reg, uint32_t xtal1, uint32_t xtal0, uint8_t crystal_cap);
  void init_burst_();
  bool request_hw_feature_();
  void phy_init_antenna_selection_common_();
  void disabled_to_emu_common_();
  void prepare_calibrate_(uint8_t start);
  bool simularity_compare_(int result[][8], int c1, int c2);
  void gen1_h2c_(const uint8_t *data, uint8_t length);
  void gen1_update_rate_mask_(uint32_t mask, bool sgi);
  void gen1_report_connect_(bool connect);
  void gen1_report_rssi_(uint8_t macid, uint8_t rssi);
  virtual void phy_init_antenna_selection_() {}
  virtual void init_aggregation_() {}
  virtual void init_statistics_() {}
  virtual void init_done_() {}
  virtual int8_t cck_rssi_(uint8_t report) = 0;
  void fill_tx_desc_v1_(uint8_t *desc, const TxFrameInfo &info);
  void fill_tx_desc_v2_(uint8_t *desc, const TxFrameInfo &info);
  void fill_tx_desc_v3_(uint8_t *desc, const TxFrameInfo &info, uint8_t rate, uint8_t pt_stage, bool rate_sgi);
  size_t parse_rx_desc16_(const uint8_t *buffer, size_t length, RxFrame &frame);
  size_t parse_rx_desc24_(const uint8_t *buffer, size_t length, RxFrame &frame);
  void config_endpoints_sie_();
  bool config_endpoints_no_sie_();
  void set_linktype_(LinkType type);
  void stop_tx_beacon_();
  void set_mac_(const uint8_t *mac);
  void update_filter_(bool promiscuous);

  void gen2_h2c_(const uint8_t *data, uint8_t length);
  void gen2_update_rate_mask_(uint32_t mask, uint8_t rate_id, bool sgi, bool ht40, uint8_t macid);
  void gen2_report_connect_(uint8_t macid, uint8_t role, bool connect);
  void gen2_report_rssi_(uint8_t macid, uint8_t rssi, uint8_t size = 8);
  void gen2_config_channel_(uint8_t channel, bool ht);
  virtual void lc_calibrate_();
  bool gen2_simularity_compare_(int result[][8], int c1, int c2);
  void fill_iqk_matrix_a_(bool iqk_ok, int result[][8], int candidate, bool tx_only);
  void fill_iqk_matrix_b_(bool iqk_ok, int result[][8], int candidate, bool tx_only);
  void save_regs_(const uint16_t *regs, uint32_t *backup, int count);
  void restore_regs_(const uint16_t *regs, const uint32_t *backup, int count);
  void save_mac_regs_(const uint16_t *regs, uint32_t *backup);
  void restore_mac_regs_(const uint16_t *regs, const uint32_t *backup);
  void path_adda_on_(const uint16_t *regs, bool path_a_on);
  void mac_calibration_(const uint16_t *regs, const uint32_t *backup);

  virtual bool identify_chip_() = 0;
  virtual bool parse_efuse_(const uint8_t *map) = 0;
  virtual bool power_on_() = 0;
  virtual void init_phy_bb_chip_() = 0;
  virtual bool init_phy_rf_chip_() = 0;
  virtual void phy_iq_calibrate_() = 0;
  virtual void enable_rf_() = 0;
  virtual void set_tx_power_(uint8_t channel, bool ht40) = 0;
  virtual void usb_quirks_() = 0;
  virtual void config_channel_(uint8_t channel, bool ht) { this->gen2_config_channel_(channel, ht); }
  virtual void update_rate_mask_(uint32_t mask, uint8_t rate_id, bool sgi, bool ht40) {
    this->gen2_update_rate_mask_(mask, rate_id, sgi, ht40, 0);
  }
  virtual void report_connect_(bool connect) = 0;
  virtual void report_rssi_(uint8_t rssi) { this->gen2_report_rssi_(0, rssi); }

  ChipBus *bus_;
  const RegValue8 *mac_table_{nullptr};
  uint16_t total_page_num_{0};
  uint16_t page_num_hi_{0};
  uint16_t page_num_lo_{0};
  uint16_t page_num_norm_{0};
  uint16_t trxff_boundary_{0};
  uint16_t write_block_size_{64};
  uint32_t adda_1t_init_{0};
  uint32_t adda_1t_path_on_{0};
  uint32_t adda_2t_path_on_a_{0};
  uint32_t adda_2t_path_on_b_{0};
  uint32_t regrcr_{0};
  uint32_t adda_backup_[16]{};
  uint32_t mac_backup_[4]{};
  uint32_t bb_backup_[9]{};
  uint32_t rate_mask_{0};
  uint8_t mac_[6]{};
  uint8_t rssi_level_{0};
  uint8_t chip_cut_{0};
  uint8_t rom_rev_{0};
  uint8_t tx_paths_{0};
  uint8_t rx_paths_{0};
  uint8_t rf_paths_{0};
  uint8_t ep_tx_count_{0};
  uint8_t nr_out_eps_{0};
  uint8_t next_mbox_{0};
  uint8_t default_crystal_cap_{0};
  uint8_t crystal_cap_{0};
  uint8_t queue_endpoint_[TX_QUEUE_COUNT]{};
  uint8_t cam_map_{0};
  uint8_t cck_agc_report_type_{0};
  RtlId rtl_chip_{RtlId::UNKNOWN};
  uint8_t pbp_rx_{0};
  uint8_t pbp_tx_{0};
  uint8_t ampdu_max_time_{0};
  uint8_t ustime_tsf_edca_{0};
  uint16_t max_aggr_num_{0};
  uint16_t last_llt_entry_{0};
  bool vendor_umc_{false};
  bool has_bluetooth_{false};
  bool is_multi_func_{false};
  bool has_crystal_cap_{true};
  bool has_tx_report_{false};
  bool has_init_burst_{false};
  bool hw_feature_report_{false};
  bool init_reg_rxfltmap_{false};
  bool init_reg_pkt_life_time_{false};
  bool init_reg_hmtfr_{false};
  bool no_pape_{false};
  bool pi_enabled_{false};
  bool needs_full_init_{false};
  bool gen2_thermal_meter_{false};
  bool has_s0s1_{false};
  bool is_8192e_{false};
  bool ep_tx_high_queue_{false};
  bool ep_tx_normal_queue_{false};
  bool ep_tx_low_queue_{false};
  bool has_eeprom_{false};
  bool failed_{false};
};

RtlChip *create_chip(uint16_t vid, uint16_t pid, ChipBus *bus, uint8_t out_endpoints);
void free_chip(RtlChip *chip);
bool chip_known(uint16_t vid, uint16_t pid);

RtlChip *create_rtl8192eu(void *memory, ChipBus *bus, uint8_t out_endpoints);
RtlChip *create_rtl8188eu(void *memory, ChipBus *bus, uint8_t out_endpoints);
RtlChip *create_rtl8188fu(void *memory, ChipBus *bus, uint8_t out_endpoints);
RtlChip *create_rtl8192cu(void *memory, ChipBus *bus, uint8_t out_endpoints);
RtlChip *create_rtl8723bu(void *memory, ChipBus *bus, uint8_t out_endpoints);

static constexpr size_t RTL_CHIP_OBJECT_MAX = 700;

}

#endif
