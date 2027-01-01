#include "rtl_chip.h"

#ifdef USE_USB_WIFI

#include "rtl_regs.h"

#include "esphome/core/log.h"

#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <algorithm>
#include <cstring>

namespace esphome::usb_wifi {

static const char *const TAG = "usb_wifi.chip";

static constexpr uint16_t MAX_REG_POLL = 500;
static constexpr uint16_t FIRMWARE_POLL_MAX = 1000;
static constexpr size_t FW_PAGE_SIZE = 4096;
static constexpr size_t FW_HEADER_SIZE = 32;
static constexpr size_t EFUSE_MAP_LEN = 512;
static constexpr uint16_t EFUSE_REAL_CONTENT_LEN = 512;
static constexpr uint8_t EFUSE_MAX_WORD_UNIT = 4;
static constexpr uint8_t H2C_MAX_MBOX = 4;
static constexpr uint8_t H2C_ROLE_AP = 2;
static constexpr uint8_t H2C_MEDIA_STATUS_RPT = 0x01;
static constexpr uint8_t H2C_MACID_CFG_RAID = 0x40;
static constexpr uint8_t H2C_RSSI_SETTING = 0x42;
static constexpr uint8_t BW_20 = 0;
static constexpr uint8_t BW_40 = 1;
static constexpr int NOISE_FLOOR_MIN = -100;
static constexpr uint8_t SNR_THRESH_HIGH = 50;
static constexpr uint8_t SNR_THRESH_LOW = 20;
static constexpr uint8_t RATR_STA_INIT = 0;
static constexpr uint8_t RATR_STA_HIGH = 1;
static constexpr uint8_t RATR_STA_MID = 2;
static constexpr uint8_t RATR_STA_LOW = 3;
static constexpr uint8_t ADDA_REGS = 16;
static constexpr uint8_t MAC_REGS = 4;
static constexpr int MAX_TOLERANCE = 5;

enum : uint8_t {
  RATEID_BGN_40M_2SS = 0,
  RATEID_BGN_40M_1SS = 1,
  RATEID_BGN_20M_2SS_BN = 2,
  RATEID_BGN_20M_1SS_BN = 3,
  RATEID_GN_N2SS = 4,
  RATEID_GN_N1SS = 5,
  RATEID_BG = 6,
  RATEID_G = 7,
  RATEID_B = 8,
};

static uint32_t field_shift(uint32_t mask) { return static_cast<uint32_t>(__builtin_ctz(mask)); }

uint8_t RtlChip::read8(uint16_t address) {
  uint8_t data[1]{};
  if (!this->bus_->bus_read(address, data, 1))
    this->failed_ = true;
  return data[0];
}

uint16_t RtlChip::read16(uint16_t address) {
  uint8_t data[2]{};
  if (!this->bus_->bus_read(address, data, 2))
    this->failed_ = true;
  return static_cast<uint16_t>(data[0] | (data[1] << 8));
}

uint32_t RtlChip::read32(uint16_t address) {
  uint8_t data[4]{};
  if (!this->bus_->bus_read(address, data, 4))
    this->failed_ = true;
  return static_cast<uint32_t>(data[0]) | (static_cast<uint32_t>(data[1]) << 8) |
         (static_cast<uint32_t>(data[2]) << 16) | (static_cast<uint32_t>(data[3]) << 24);
}

void RtlChip::write8(uint16_t address, uint8_t value) {
  if (!this->bus_->bus_write(address, &value, 1))
    this->failed_ = true;
}

void RtlChip::write16(uint16_t address, uint16_t value) {
  const uint8_t data[2] = {static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8)};
  if (!this->bus_->bus_write(address, data, 2))
    this->failed_ = true;
}

void RtlChip::write32(uint16_t address, uint32_t value) {
  const uint8_t data[4] = {static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8),
                           static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 24)};
  if (!this->bus_->bus_write(address, data, 4))
    this->failed_ = true;
}

void RtlChip::write_n(uint16_t address, const uint8_t *data, uint16_t length) {
  while (length > 0 && !this->failed_) {
    const uint16_t block = std::min<uint16_t>(length, this->write_block_size_);
    if (!this->bus_->bus_write(address, data, block))
      this->failed_ = true;
    address += block;
    data += block;
    length -= block;
  }
}

void RtlChip::delay_us(uint32_t us) { esp_rom_delay_us(us); }

void RtlChip::delay_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms) + 1); }

void RtlChip::write32_mask(uint16_t address, uint32_t mask, uint32_t value) {
  const uint32_t shift = field_shift(mask);
  const uint32_t orig = this->read32(address);
  this->write32(address, (orig & ~mask) | ((value << shift) & mask));
}

struct RfRegs {
  uint16_t hssiparm1;
  uint16_t hssiparm2;
  uint16_t lssiparm;
  uint16_t hspiread;
  uint16_t lssiread;
};

static const RfRegs RF_REGS[2] = {
    {R_FPGA0_XA_HSSI_PARM1, R_FPGA0_XA_HSSI_PARM2, R_FPGA0_XA_LSSI_PARM, R_HSPI_XA_READBACK,
     R_FPGA0_XA_LSSI_READBACK},
    {R_FPGA0_XB_HSSI_PARM1, R_FPGA0_XB_HSSI_PARM2, R_FPGA0_XB_LSSI_PARM, R_HSPI_XB_READBACK,
     R_FPGA0_XB_LSSI_READBACK},
};

uint32_t RtlChip::read_rfreg(RfPath path, uint8_t reg) {
  const RfRegs &rf = RF_REGS[static_cast<uint8_t>(path)];
  uint32_t hssia = this->read32(R_FPGA0_XA_HSSI_PARM2);
  uint32_t val32 = path != RfPath::A ? this->read32(rf.hssiparm2) : hssia;
  val32 &= ~B_FPGA0_HSSI_PARM2_ADDR_MASK;
  val32 |= static_cast<uint32_t>(reg) << B_FPGA0_HSSI_PARM2_ADDR_SHIFT;
  val32 |= B_FPGA0_HSSI_PARM2_EDGE_READ;
  hssia &= ~B_FPGA0_HSSI_PARM2_EDGE_READ;
  this->write32(R_FPGA0_XA_HSSI_PARM2, hssia);
  this->delay_us(10);
  this->write32(rf.hssiparm2, val32);
  this->delay_us(100);
  hssia |= B_FPGA0_HSSI_PARM2_EDGE_READ;
  this->write32(R_FPGA0_XA_HSSI_PARM2, hssia);
  this->delay_us(10);
  val32 = this->read32(rf.hssiparm1);
  uint32_t retval = (val32 & B_FPGA0_HSSI_PARM1_PI) ? this->read32(rf.hspiread) : this->read32(rf.lssiread);
  return retval & 0xfffff;
}

void RtlChip::write_rfreg(RfPath path, uint8_t reg, uint32_t data) {
  data &= B_FPGA0_LSSI_PARM_DATA_MASK;
  const uint32_t dataaddr = (static_cast<uint32_t>(reg) << B_FPGA0_LSSI_PARM_ADDR_SHIFT) | data;
  if (this->is_8192e_) {
    uint32_t val32 = this->read32(R_FPGA0_POWER_SAVE);
    val32 &= ~0x20000u;
    this->write32(R_FPGA0_POWER_SAVE, val32);
  }
  this->write32(RF_REGS[static_cast<uint8_t>(path)].lssiparm, dataaddr);
  this->delay_us(1);
  if (this->is_8192e_) {
    uint32_t val32 = this->read32(R_FPGA0_POWER_SAVE);
    val32 |= 0x20000u;
    this->write32(R_FPGA0_POWER_SAVE, val32);
  }
}

void RtlChip::gen2_h2c_(const uint8_t *data, uint8_t length) {
  const uint8_t mbox = this->next_mbox_;
  const uint16_t mbox_reg = R_HMBOX_0 + mbox * 4;
  const uint16_t mbox_ext_reg = R_HMBOX_EXT0_8723B + mbox * 4;
  int retry = 100;
  bool ready = false;
  do {
    if (!(this->read8(R_HMTFR) & (1u << mbox))) {
      ready = true;
      break;
    }
  } while (retry-- && !this->failed_);
  if (!ready) {
    ESP_LOGW(TAG, "H2C mailbox busy");
    return;
  }
  uint8_t raw[8]{};
  std::memcpy(raw, data, std::min<uint8_t>(length, sizeof(raw)));
  if (length > 4) {
    this->write32(mbox_ext_reg, static_cast<uint32_t>(raw[4]) | (static_cast<uint32_t>(raw[5]) << 8) |
                                    (static_cast<uint32_t>(raw[6]) << 16) |
                                    (static_cast<uint32_t>(raw[7]) << 24));
  }
  this->write32(mbox_reg, static_cast<uint32_t>(raw[0]) | (static_cast<uint32_t>(raw[1]) << 8) |
                              (static_cast<uint32_t>(raw[2]) << 16) | (static_cast<uint32_t>(raw[3]) << 24));
  this->next_mbox_ = (mbox + 1) % H2C_MAX_MBOX;
}

void RtlChip::gen2_update_rate_mask_(uint32_t mask, uint8_t rate_id, bool sgi, bool ht40, uint8_t macid) {
  uint8_t h2c[8]{};
  h2c[0] = H2C_MACID_CFG_RAID;
  h2c[1] = macid;
  h2c[2] = static_cast<uint8_t>(rate_id | (sgi ? 0x80 : 0));
  h2c[3] = ht40 ? BW_40 : BW_20;
  h2c[4] = static_cast<uint8_t>(mask);
  h2c[5] = static_cast<uint8_t>(mask >> 8);
  h2c[6] = static_cast<uint8_t>(mask >> 16);
  h2c[7] = static_cast<uint8_t>(mask >> 24);
  this->gen2_h2c_(h2c, sizeof(h2c));
}

void RtlChip::gen2_report_connect_(uint8_t macid, uint8_t role, bool connect) {
  uint8_t h2c[3]{};
  h2c[0] = H2C_MEDIA_STATUS_RPT;
  h2c[1] = static_cast<uint8_t>((connect ? 1 : 0) | ((role << 4) & 0xf0));
  h2c[2] = macid;
  this->gen2_h2c_(h2c, sizeof(h2c));
}

void RtlChip::gen2_report_rssi_(uint8_t macid, uint8_t rssi, uint8_t size) {
  uint8_t h2c[8]{};
  h2c[0] = H2C_RSSI_SETTING;
  h2c[1] = macid;
  h2c[3] = rssi;
  this->gen2_h2c_(h2c, size);
}

void RtlChip::gen2_config_channel_(uint8_t channel, bool ht) {
  uint16_t rf_mode_bw = this->read16(R_WMAC_TRXPTCL_CTL);
  rf_mode_bw &= ~B_WMAC_TRXPTCL_CTL_BW_MASK;
  rf_mode_bw |= B_WMAC_TRXPTCL_CTL_BW_20;

  uint32_t val32 = this->read32(R_FPGA0_RF_MODE);
  val32 &= ~B_FPGA_RF_MODE;
  this->write32(R_FPGA0_RF_MODE, val32);

  val32 = this->read32(R_FPGA1_RF_MODE);
  val32 &= ~B_FPGA_RF_MODE;
  this->write32(R_FPGA1_RF_MODE, val32);

  val32 = this->read32(R_OFDM0_TX_PSDO_NOISE_WEIGHT);
  val32 &= ~((1u << 30) | (1u << 31));
  this->write32(R_OFDM0_TX_PSDO_NOISE_WEIGHT, val32);

  for (uint8_t i = 0; i < this->rf_paths_; i++) {
    const RfPath path = static_cast<RfPath>(i);
    val32 = this->read_rfreg(path, B_RF6052_REG_MODE_AG);
    val32 &= ~B_MODE_AG_CHANNEL_MASK;
    val32 |= channel;
    this->write_rfreg(path, B_RF6052_REG_MODE_AG, val32);
  }

  this->write16(R_WMAC_TRXPTCL_CTL, rf_mode_bw);
  this->write8(R_DATA_SUBCHANNEL, 0);

  const uint8_t sifs = ht ? 0x0e : 0x0a;
  this->write8(R_SIFS_CCK + 1, sifs);
  this->write8(R_SIFS_OFDM + 1, sifs);
  this->write16(R_R2T_SIFS, 0x0808);
  this->write16(R_T2T_SIFS, 0x0a0a);

  for (uint8_t i = 0; i < this->rf_paths_; i++) {
    const RfPath path = static_cast<RfPath>(i);
    val32 = this->read_rfreg(path, B_RF6052_REG_MODE_AG);
    val32 &= ~B_MODE_AG_BW_MASK;
    val32 |= B_MODE_AG_BW_20MHZ_8723B;
    this->write_rfreg(path, B_RF6052_REG_MODE_AG, val32);
  }
}

void RtlChip::set_channel(uint8_t channel, bool ht) {
  this->set_tx_power_(channel, false);
  this->config_channel_(channel, ht);
}

void RtlChip::config_endpoints_sie_() {
  const uint16_t val16 = this->read16(R_NORMAL_SIE_EP_TX);
  if (val16 & B_NORMAL_SIE_EP_TX_HIGH_MASK) {
    this->ep_tx_high_queue_ = true;
    this->ep_tx_count_++;
  }
  if (val16 & B_NORMAL_SIE_EP_TX_NORMAL_MASK) {
    this->ep_tx_normal_queue_ = true;
    this->ep_tx_count_++;
  }
  if (val16 & B_NORMAL_SIE_EP_TX_LOW_MASK) {
    this->ep_tx_low_queue_ = true;
    this->ep_tx_count_++;
  }
}

bool RtlChip::config_endpoints_no_sie_() {
  switch (this->nr_out_eps_) {
    case 6:
    case 5:
    case 4:
    case 3:
      this->ep_tx_low_queue_ = true;
      this->ep_tx_count_++;
      [[fallthrough]];
    case 2:
      this->ep_tx_normal_queue_ = true;
      this->ep_tx_count_++;
      [[fallthrough]];
    case 1:
      this->ep_tx_high_queue_ = true;
      this->ep_tx_count_++;
      break;
    default:
      ESP_LOGE(TAG, "Unsupported USB TX endpoints");
      return false;
  }
  return true;
}

bool RtlChip::read_efuse8_(uint16_t offset, uint8_t *data) {
  this->write8(R_EFUSE_CTRL + 1, offset & 0xff);
  uint8_t val8 = this->read8(R_EFUSE_CTRL + 2);
  val8 &= 0xfc;
  val8 |= (offset >> 8) & 0x03;
  this->write8(R_EFUSE_CTRL + 2, val8);

  val8 = this->read8(R_EFUSE_CTRL + 3);
  this->write8(R_EFUSE_CTRL + 3, val8 & 0x7f);

  uint32_t val32 = this->read32(R_EFUSE_CTRL);
  int i;
  for (i = 0; i < MAX_REG_POLL && !this->failed_; i++) {
    val32 = this->read32(R_EFUSE_CTRL);
    if (val32 & (1u << 31))
      break;
  }
  if (i >= MAX_REG_POLL || this->failed_)
    return false;

  this->delay_us(50);
  val32 = this->read32(R_EFUSE_CTRL);
  *data = static_cast<uint8_t>(val32);
  return true;
}

bool RtlChip::read_efuse_(uint8_t *map) {
  uint16_t val16 = this->read16(R_9346CR);
  if (val16 & B_EEPROM_ENABLE)
    this->has_eeprom_ = true;

  if (this->is_multi_func_) {
    uint32_t val32 = this->read32(R_EFUSE_TEST);
    val32 = (val32 & ~B_EFUSE_SELECT_MASK) | B_EFUSE_WIFI_SELECT;
    this->write32(R_EFUSE_TEST, val32);
  }

  this->write8(R_EFUSE_ACCESS, B_EFUSE_ACCESS_ENABLE);

  val16 = this->read16(R_SYS_ISO_CTRL);
  if (!(val16 & B_SYS_ISO_PWC_EV12V)) {
    val16 |= B_SYS_ISO_PWC_EV12V;
    this->write16(R_SYS_ISO_CTRL, val16);
  }
  val16 = this->read16(R_SYS_FUNC);
  if (!(val16 & B_SYS_FUNC_ELDR)) {
    val16 |= B_SYS_FUNC_ELDR;
    this->write16(R_SYS_FUNC, val16);
  }
  val16 = this->read16(R_SYS_CLKR);
  if (!(val16 & B_SYS_CLK_LOADER_ENABLE) || !(val16 & B_SYS_CLK_ANA8M)) {
    val16 |= (B_SYS_CLK_LOADER_ENABLE | B_SYS_CLK_ANA8M);
    this->write16(R_SYS_CLKR, val16);
  }

  std::memset(map, 0xff, EFUSE_MAP_LEN);

  bool ok = true;
  uint16_t efuse_addr = 0;
  while (efuse_addr < EFUSE_REAL_CONTENT_LEN && !this->failed_) {
    uint8_t header;
    if (!this->read_efuse8_(efuse_addr++, &header)) {
      ok = false;
      break;
    }
    if (header == 0xff)
      break;

    uint16_t offset;
    uint8_t word_mask;
    if ((header & 0x1f) == 0x0f) {
      offset = (header & 0xe0) >> 5;
      uint8_t extheader;
      if (!this->read_efuse8_(efuse_addr++, &extheader)) {
        ok = false;
        break;
      }
      if ((extheader & 0x0f) == 0x0f)
        continue;
      offset |= (extheader & 0xf0) >> 1;
      word_mask = extheader & 0x0f;
    } else {
      offset = (header >> 4) & 0x0f;
      word_mask = header & 0x0f;
    }

    uint16_t map_addr = offset * 8;
    for (uint8_t i = 0; i < EFUSE_MAX_WORD_UNIT; i++) {
      if (word_mask & (1u << i)) {
        map_addr += 2;
        continue;
      }
      uint8_t val8;
      if (!this->read_efuse8_(efuse_addr++, &val8)) {
        ok = false;
        break;
      }
      if (map_addr >= EFUSE_MAP_LEN - 1) {
        ESP_LOGE(TAG, "EFUSE corrupt");
        ok = false;
        break;
      }
      map[map_addr++] = val8;
      if (!this->read_efuse8_(efuse_addr++, &val8)) {
        ok = false;
        break;
      }
      map[map_addr++] = val8;
    }
    if (!ok)
      break;
  }

  this->write8(R_EFUSE_ACCESS, B_EFUSE_ACCESS_DISABLE);
  return ok && !this->failed_;
}

bool RtlChip::probe() {
  if (!this->identify_chip_())
    return false;
  uint8_t *map = static_cast<uint8_t *>(heap_caps_malloc(EFUSE_MAP_LEN, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (map == nullptr) {
    ESP_LOGE(TAG, "No PSRAM for the EFUSE map");
    return false;
  }
  bool ok = this->read_efuse_(map);
  if (ok)
    ok = this->parse_efuse_(map);
  heap_caps_free(map);
  return ok && !this->failed_;
}

void RtlChip::reset_8051_() {
  uint8_t val8 = this->read8(R_RSV_CTRL + 1);
  val8 &= static_cast<uint8_t>(~(1u << 0));
  this->write8(R_RSV_CTRL + 1, val8);

  uint16_t sys_func = this->read16(R_SYS_FUNC);
  sys_func &= ~B_SYS_FUNC_CPU_ENABLE;
  this->write16(R_SYS_FUNC, sys_func);

  val8 = this->read8(R_RSV_CTRL + 1);
  val8 |= (1u << 0);
  this->write8(R_RSV_CTRL + 1, val8);

  sys_func |= B_SYS_FUNC_CPU_ENABLE;
  this->write16(R_SYS_FUNC, sys_func);
}

bool RtlChip::start_firmware_() {
  uint32_t val32 = 0;
  int i;
  for (i = 0; i < FIRMWARE_POLL_MAX && !this->failed_; i++) {
    val32 = this->read32(R_MCU_FW_DL);
    if (val32 & B_MCU_FW_DL_CSUM_REPORT)
      break;
  }
  if (i >= FIRMWARE_POLL_MAX || this->failed_) {
    ESP_LOGW(TAG, "Firmware checksum poll timed out");
    return false;
  }

  val32 = this->read32(R_MCU_FW_DL);
  val32 |= B_MCU_FW_DL_READY;
  val32 &= ~B_MCU_WINT_INIT_READY;
  this->write32(R_MCU_FW_DL, val32);

  this->reset_8051_();

  for (i = 0; i < FIRMWARE_POLL_MAX && !this->failed_; i++) {
    val32 = this->read32(R_MCU_FW_DL);
    if (val32 & B_MCU_WINT_INIT_READY)
      break;
    this->delay_us(100);
  }
  if (i >= FIRMWARE_POLL_MAX || this->failed_) {
    ESP_LOGW(TAG, "Firmware failed to start");
    return false;
  }
  if (this->init_reg_hmtfr_)
    this->write8(R_HMTFR, 0x0f);
  return true;
}

bool RtlChip::download_firmware_(const uint8_t *data, size_t length) {
  uint8_t val8 = this->read8(R_SYS_FUNC + 1);
  val8 |= 4;
  this->write8(R_SYS_FUNC + 1, val8);

  uint16_t val16 = this->read16(R_SYS_FUNC);
  val16 |= B_SYS_FUNC_CPU_ENABLE;
  this->write16(R_SYS_FUNC, val16);

  val8 = this->read8(R_MCU_FW_DL);
  if (val8 & B_MCU_FW_RAM_SEL) {
    this->write8(R_MCU_FW_DL, 0x00);
    this->reset_8051_();
  }

  val8 = this->read8(R_MCU_FW_DL);
  val8 |= B_MCU_FW_DL_ENABLE;
  this->write8(R_MCU_FW_DL, val8);

  uint32_t val32 = this->read32(R_MCU_FW_DL);
  val32 &= ~(1u << 19);
  this->write32(R_MCU_FW_DL, val32);

  val8 = this->read8(R_MCU_FW_DL);
  val8 |= B_MCU_FW_DL_CSUM_REPORT;
  this->write8(R_MCU_FW_DL, val8);

  const size_t pages = length / FW_PAGE_SIZE;
  const size_t remainder = length % FW_PAGE_SIZE;
  for (size_t i = 0; i < pages && !this->failed_; i++) {
    val8 = this->read8(R_MCU_FW_DL + 2) & 0xF8;
    val8 |= static_cast<uint8_t>(i);
    this->write8(R_MCU_FW_DL + 2, val8);
    this->write_n(R_FW_START_ADDRESS, data, FW_PAGE_SIZE);
    data += FW_PAGE_SIZE;
  }
  if (remainder != 0 && !this->failed_) {
    val8 = this->read8(R_MCU_FW_DL + 2) & 0xF8;
    val8 |= static_cast<uint8_t>(pages);
    this->write8(R_MCU_FW_DL + 2, val8);
    this->write_n(R_FW_START_ADDRESS, data, static_cast<uint16_t>(remainder));
  }

  val16 = this->read16(R_MCU_FW_DL);
  val16 &= static_cast<uint16_t>(~B_MCU_FW_DL_ENABLE);
  this->write16(R_MCU_FW_DL, val16);
  return !this->failed_;
}

bool RtlChip::init_mac_() {
  const RegValue8 *array = this->mac_table_;
  for (int i = 0;; i++) {
    const uint16_t reg = array[i].reg;
    const uint8_t val = array[i].val;
    if (reg == 0xffff && val == 0xff)
      break;
    this->write8(reg, val);
    if (this->failed_)
      return false;
  }
  switch (this->rtl_chip_) {
    case RtlId::R8188C:
    case RtlId::R8188R:
    case RtlId::R8191C:
    case RtlId::R8192C:
      this->write8(R_MAX_AGGR_NUM, 0x0a);
      break;
    case RtlId::R8188E:
      this->write16(R_MAX_AGGR_NUM, 0x0707);
      break;
    default:
      break;
  }
  return !this->failed_;
}

bool RtlChip::init_phy_regs_(const RegValue32 *array) {
  for (int i = 0;; i++) {
    const uint16_t reg = array[i].reg;
    const uint32_t val = array[i].val;
    if (reg == 0xffff && val == 0xffffffff)
      break;
    this->write32(reg, val);
    if (this->failed_)
      return false;
    this->delay_us(1);
  }
  return true;
}

void RtlChip::set_crystal_cap_field_(uint16_t reg, uint32_t xtal1, uint32_t xtal0, uint8_t crystal_cap) {
  if (crystal_cap == this->crystal_cap_)
    return;
  uint32_t val32 = this->read32(reg);
  val32 &= ~(xtal1 | xtal0);
  val32 |= ((static_cast<uint32_t>(crystal_cap) << field_shift(xtal1)) & xtal1) |
           ((static_cast<uint32_t>(crystal_cap) << field_shift(xtal0)) & xtal0);
  this->write32(reg, val32);
  this->crystal_cap_ = crystal_cap;
}

void RtlChip::set_crystal_cap_(uint8_t crystal_cap) {
  this->set_crystal_cap_field_(R_MAC_PHY_CTRL, B_XTAL1, B_XTAL0, crystal_cap);
}

void RtlChip::init_phy_bb_() {
  uint32_t val32;
  this->init_phy_bb_chip_();

  if (this->tx_paths_ == 1 && this->rx_paths_ == 2) {
    val32 = this->read32(R_FPGA0_TX_INFO);
    val32 &= ~((1u << 0) | (1u << 1));
    val32 |= (1u << 1);
    this->write32(R_FPGA0_TX_INFO, val32);

    val32 = this->read32(R_FPGA1_TX_INFO);
    val32 &= ~0x300033u;
    val32 |= 0x200022u;
    this->write32(R_FPGA1_TX_INFO, val32);

    val32 = this->read32(R_CCK0_AFE_SETTING);
    val32 &= ~B_CCK0_AFE_RX_MASK;
    val32 &= 0x00ffffffu;
    val32 |= 0x40000000u;
    val32 |= B_CCK0_AFE_RX_ANT_B;
    this->write32(R_CCK0_AFE_SETTING, val32);

    val32 = this->read32(R_OFDM0_TRX_PATH_ENABLE);
    val32 &= ~(B_OFDM_RF_PATH_RX_MASK | B_OFDM_RF_PATH_TX_MASK);
    val32 |= (B_OFDM_RF_PATH_RX_A | B_OFDM_RF_PATH_RX_B | B_OFDM_RF_PATH_TX_B);
    this->write32(R_OFDM0_TRX_PATH_ENABLE, val32);

    val32 = this->read32(R_OFDM0_AGC_PARM1);
    val32 &= ~((1u << 4) | (1u << 5));
    val32 |= (1u << 4);
    this->write32(R_OFDM0_AGC_PARM1, val32);

    static const uint16_t REGS[] = {R_TX_CCK_RFON, R_TX_CCK_BBON, R_TX_OFDM_RFON, R_TX_OFDM_BBON, R_TX_TO_TX};
    for (const uint16_t reg : REGS) {
      val32 = this->read32(reg);
      val32 &= ~((1u << 27) | (1u << 26));
      val32 |= (1u << 27);
      this->write32(reg, val32);
    }
  }

  if (this->has_crystal_cap_)
    this->set_crystal_cap_(this->default_crystal_cap_);

  if (this->is_8192e_)
    this->write32(R_AFE_XTAL_CTRL, 0x000f81fb);
}

bool RtlChip::init_rf_regs_(const RfValue *array, RfPath path) {
  for (int i = 0;; i++) {
    const uint8_t reg = array[i].reg;
    const uint32_t val = array[i].val;
    if (reg == 0xff && val == 0xffffffff)
      break;
    switch (reg) {
      case 0xfe:
        this->delay_ms(50);
        continue;
      case 0xfd:
        this->delay_ms(5);
        continue;
      case 0xfc:
        this->delay_ms(1);
        continue;
      case 0xfb:
        this->delay_us(50);
        continue;
      case 0xfa:
        this->delay_us(5);
        continue;
      case 0xf9:
        this->delay_us(1);
        continue;
      default:
        break;
    }
    this->write_rfreg(path, reg, val);
    if (this->failed_)
      return false;
    this->delay_us(1);
  }
  return true;
}

bool RtlChip::init_phy_rf_(const RfValue *table, RfPath path) {
  const uint16_t reg_sw_ctrl = path == RfPath::A ? R_FPGA0_XA_RF_SW_CTRL : R_FPGA0_XB_RF_SW_CTRL;
  const uint16_t reg_int_oe = path == RfPath::A ? R_FPGA0_XA_RF_INT_OE : R_FPGA0_XB_RF_INT_OE;
  const uint16_t reg_hssi_parm2 = path == RfPath::A ? R_FPGA0_XA_HSSI_PARM2 : R_FPGA0_XB_HSSI_PARM2;

  uint16_t rfsi_rfenv = this->read16(reg_sw_ctrl);
  rfsi_rfenv &= B_FPGA0_RF_RFENV;

  uint32_t val32 = this->read32(reg_int_oe);
  val32 |= (1u << 20);
  this->write32(reg_int_oe, val32);
  this->delay_us(1);

  val32 = this->read32(reg_int_oe);
  val32 |= (1u << 4);
  this->write32(reg_int_oe, val32);
  this->delay_us(1);

  val32 = this->read32(reg_hssi_parm2);
  val32 &= ~B_FPGA0_HSSI_3WIRE_ADDR_LEN;
  this->write32(reg_hssi_parm2, val32);
  this->delay_us(1);

  val32 = this->read32(reg_hssi_parm2);
  val32 &= ~B_FPGA0_HSSI_3WIRE_DATA_LEN;
  this->write32(reg_hssi_parm2, val32);
  this->delay_us(1);

  this->init_rf_regs_(table, path);

  uint16_t val16 = this->read16(reg_sw_ctrl);
  val16 &= static_cast<uint16_t>(~B_FPGA0_RF_RFENV);
  val16 |= rfsi_rfenv;
  this->write16(reg_sw_ctrl, val16);
  return !this->failed_;
}

bool RtlChip::auto_llt_table_() {
  uint32_t val32 = this->read32(R_AUTO_LLT);
  val32 |= B_AUTO_LLT_INIT_LLT;
  this->write32(R_AUTO_LLT, val32);
  for (int i = 500; i > 0 && !this->failed_; i--) {
    val32 = this->read32(R_AUTO_LLT);
    if (!(val32 & B_AUTO_LLT_INIT_LLT))
      return true;
    this->delay_us(3);
  }
  ESP_LOGW(TAG, "LLT table init failed");
  return false;
}

void RtlChip::init_queue_reserved_page_() {
  uint32_t hq = 0;
  uint32_t lq = 0;
  uint32_t nq = 0;
  const uint32_t eq = 0;

  if (this->ep_tx_high_queue_)
    hq = this->page_num_hi_;
  if (this->ep_tx_low_queue_)
    lq = this->page_num_lo_;
  if (this->ep_tx_normal_queue_)
    nq = this->page_num_norm_;

  uint32_t val32 = (nq << B_RQPN_NPQ_SHIFT) | (eq << B_RQPN_EPQ_SHIFT);
  this->write32(R_RQPN_NPQ, val32);

  const uint32_t pubq = this->total_page_num_ - hq - lq - nq - 1;
  val32 = B_RQPN_LOAD;
  val32 |= (hq << B_RQPN_HI_PQ_SHIFT);
  val32 |= (lq << B_RQPN_LO_PQ_SHIFT);
  val32 |= (pubq << B_RQPN_PUB_PQ_SHIFT);
  this->write32(R_RQPN, val32);
}

bool RtlChip::init_queue_priority_() {
  uint16_t hi = 0;
  uint16_t lo = 0;
  uint16_t hiq = 0, mgq = 0, bkq = 0, beq = 0, viq = 0, voq = 0;
  int hip = 0, mgp = 0, bkp = 0, bep = 0, vip = 0, vop = 0;
  bool ok = true;

  switch (this->ep_tx_count_) {
    case 1:
      if (this->ep_tx_high_queue_) {
        hi = B_TRXDMA_QUEUE_HIGH;
      } else if (this->ep_tx_low_queue_) {
        hi = B_TRXDMA_QUEUE_LOW;
      } else if (this->ep_tx_normal_queue_) {
        hi = B_TRXDMA_QUEUE_NORMAL;
      } else {
        ok = false;
      }
      hiq = mgq = bkq = beq = viq = voq = hi;
      break;
    case 2:
      if (this->ep_tx_high_queue_ && this->ep_tx_low_queue_) {
        hi = B_TRXDMA_QUEUE_HIGH;
        lo = B_TRXDMA_QUEUE_LOW;
      } else if (this->ep_tx_normal_queue_ && this->ep_tx_low_queue_) {
        hi = B_TRXDMA_QUEUE_NORMAL;
        lo = B_TRXDMA_QUEUE_LOW;
      } else if (this->ep_tx_high_queue_ && this->ep_tx_normal_queue_) {
        hi = B_TRXDMA_QUEUE_HIGH;
        lo = B_TRXDMA_QUEUE_NORMAL;
      } else {
        ok = false;
      }
      hiq = hi;
      mgq = hi;
      bkq = lo;
      beq = lo;
      viq = hi;
      voq = hi;
      bkp = 1;
      bep = 1;
      break;
    case 3:
      beq = B_TRXDMA_QUEUE_LOW;
      bkq = B_TRXDMA_QUEUE_LOW;
      viq = B_TRXDMA_QUEUE_NORMAL;
      voq = B_TRXDMA_QUEUE_HIGH;
      mgq = B_TRXDMA_QUEUE_HIGH;
      hiq = B_TRXDMA_QUEUE_HIGH;
      hip = hiq ^ 3;
      mgp = mgq ^ 3;
      bkp = bkq ^ 3;
      bep = beq ^ 3;
      vip = viq ^ 3;
      vop = viq ^ 3;
      break;
    default:
      ok = false;
      break;
  }

  if (!ok)
    return false;

  uint16_t val16 = this->read16(R_TRXDMA_CTRL);
  val16 &= 0x7;
  val16 |= (voq << B_TRXDMA_CTRL_VOQ_SHIFT) | (viq << B_TRXDMA_CTRL_VIQ_SHIFT) |
           (beq << B_TRXDMA_CTRL_BEQ_SHIFT) | (bkq << B_TRXDMA_CTRL_BKQ_SHIFT) |
           (mgq << B_TRXDMA_CTRL_MGQ_SHIFT) | (hiq << B_TRXDMA_CTRL_HIQ_SHIFT);
  this->write16(R_TRXDMA_CTRL, val16);

  this->queue_endpoint_[TX_QUEUE_VO] = static_cast<uint8_t>(vop);
  this->queue_endpoint_[TX_QUEUE_VI] = static_cast<uint8_t>(vip);
  this->queue_endpoint_[TX_QUEUE_BE] = static_cast<uint8_t>(bep);
  this->queue_endpoint_[TX_QUEUE_BK] = static_cast<uint8_t>(bkp);
  this->queue_endpoint_[TX_QUEUE_BEACON] = 0;
  this->queue_endpoint_[TX_QUEUE_MGNT] = static_cast<uint8_t>(mgp);
  this->queue_endpoint_[TX_QUEUE_HIGH] = static_cast<uint8_t>(hip);
  this->queue_endpoint_[TX_QUEUE_CMD] = 0;
  return !this->failed_;
}

void RtlChip::lc_calibrate_() {
  uint32_t rf_amode = 0;
  uint32_t rf_bmode = 0;
  const uint32_t lstf = this->read32(R_OFDM1_LSTF);

  if (lstf & B_OFDM_LSTF_MASK) {
    this->write32(R_OFDM1_LSTF, lstf & ~B_OFDM_LSTF_MASK);
    rf_amode = this->read_rfreg(RfPath::A, B_RF6052_REG_AC);
    this->write_rfreg(RfPath::A, B_RF6052_REG_AC, (rf_amode & 0x8ffff) | 0x10000);
    if (this->tx_paths_ > 1) {
      rf_bmode = this->read_rfreg(RfPath::B, B_RF6052_REG_AC);
      this->write_rfreg(RfPath::B, B_RF6052_REG_AC, (rf_bmode & 0x8ffff) | 0x10000);
    }
  } else {
    this->write8(R_TXPAUSE, 0xff);
  }

  if (this->has_s0s1_)
    this->write_rfreg(RfPath::A, B_RF6052_REG_S0S1, 0xdfbe0);
  uint32_t val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_MODE_AG);
  val32 |= 0x08000;
  this->write_rfreg(RfPath::A, B_RF6052_REG_MODE_AG, val32);

  this->delay_ms(100);

  if (this->has_s0s1_)
    this->write_rfreg(RfPath::A, B_RF6052_REG_S0S1, 0xdffe0);

  if (lstf & B_OFDM_LSTF_MASK) {
    this->write32(R_OFDM1_LSTF, lstf);
    this->write_rfreg(RfPath::A, B_RF6052_REG_AC, rf_amode);
    if (this->tx_paths_ > 1)
      this->write_rfreg(RfPath::B, B_RF6052_REG_AC, rf_bmode);
  } else {
    this->write8(R_TXPAUSE, 0x00);
  }
}

void RtlChip::save_mac_regs_(const uint16_t *regs, uint32_t *backup) {
  int i;
  for (i = 0; i < MAC_REGS - 1; i++)
    backup[i] = this->read8(regs[i]);
  backup[i] = this->read32(regs[i]);
}

void RtlChip::restore_mac_regs_(const uint16_t *regs, const uint32_t *backup) {
  int i;
  for (i = 0; i < MAC_REGS - 1; i++)
    this->write8(regs[i], static_cast<uint8_t>(backup[i]));
  this->write32(regs[i], backup[i]);
}

void RtlChip::save_regs_(const uint16_t *regs, uint32_t *backup, int count) {
  for (int i = 0; i < count; i++)
    backup[i] = this->read32(regs[i]);
}

void RtlChip::restore_regs_(const uint16_t *regs, const uint32_t *backup, int count) {
  for (int i = 0; i < count; i++)
    this->write32(regs[i], backup[i]);
}

void RtlChip::path_adda_on_(const uint16_t *regs, bool path_a_on) {
  uint32_t path_on;
  if (this->tx_paths_ == 1) {
    path_on = this->adda_1t_path_on_;
    this->write32(regs[0], this->adda_1t_init_);
  } else {
    path_on = path_a_on ? this->adda_2t_path_on_a_ : this->adda_2t_path_on_b_;
    this->write32(regs[0], path_on);
  }
  for (int i = 1; i < ADDA_REGS; i++)
    this->write32(regs[i], path_on);
}

void RtlChip::mac_calibration_(const uint16_t *regs, const uint32_t *backup) {
  int i = 0;
  this->write8(regs[i], 0x3f);
  for (i = 1; i < MAC_REGS - 1; i++)
    this->write8(regs[i], static_cast<uint8_t>(backup[i] & ~(1u << 3)));
  this->write8(regs[i], static_cast<uint8_t>(backup[i] & ~(1u << 5)));
}

bool RtlChip::gen2_simularity_compare_(int result[][8], int c1, int c2) {
  uint32_t simubitmap = 0;
  int candidate[2] = {-1, -1};
  bool retval = true;
  const uint32_t bound = this->tx_paths_ > 1 ? 8 : 4;

  for (uint32_t i = 0; i < bound; i++) {
    int tmp1;
    int tmp2;
    if (i & 1) {
      tmp1 = (result[c1][i] & 0x00000200) ? (result[c1][i] | static_cast<int>(0xfffffc00)) : result[c1][i];
      tmp2 = (result[c2][i] & 0x00000200) ? (result[c2][i] | static_cast<int>(0xfffffc00)) : result[c2][i];
    } else {
      tmp1 = result[c1][i];
      tmp2 = result[c2][i];
    }
    const uint32_t diff = (tmp1 > tmp2) ? static_cast<uint32_t>(tmp1 - tmp2) : static_cast<uint32_t>(tmp2 - tmp1);
    if (diff > MAX_TOLERANCE) {
      if ((i == 2 || i == 6) && !simubitmap) {
        if (result[c1][i] + result[c1][i + 1] == 0) {
          candidate[i / 4] = c2;
        } else if (result[c2][i] + result[c2][i + 1] == 0) {
          candidate[i / 4] = c1;
        } else {
          simubitmap |= (1u << i);
        }
      } else {
        simubitmap |= (1u << i);
      }
    }
  }

  if (simubitmap == 0) {
    for (uint32_t i = 0; i < bound / 4; i++) {
      if (candidate[i] >= 0) {
        for (uint32_t j = i * 4; j < (i + 1) * 4 - 2; j++)
          result[3][j] = result[candidate[i]][j];
        retval = false;
      }
    }
    return retval;
  }
  if (!(simubitmap & 0x03)) {
    for (int i = 0; i < 2; i++)
      result[3][i] = result[c1][i];
  }
  if (!(simubitmap & 0x0c)) {
    for (int i = 2; i < 4; i++)
      result[3][i] = result[c1][i];
  }
  if (!(simubitmap & 0x30) && this->tx_paths_ > 1) {
    for (int i = 4; i < 6; i++)
      result[3][i] = result[c1][i];
  }
  if (!(simubitmap & 0xc0) && this->tx_paths_ > 1) {
    for (int i = 6; i < 8; i++)
      result[3][i] = result[c1][i];
  }
  return false;
}

void RtlChip::fill_iqk_matrix_a_(bool iqk_ok, int result[][8], int candidate, bool tx_only) {
  if (!iqk_ok)
    return;
  uint32_t val32 = this->read32(R_OFDM0_XA_TX_IQ_IMBALANCE);
  const uint32_t oldval = val32 >> 22;

  uint32_t x = result[candidate][0];
  if (x & 0x00000200)
    x |= 0xfffffc00;
  const uint32_t tx0_a = (x * oldval) >> 8;

  val32 = this->read32(R_OFDM0_XA_TX_IQ_IMBALANCE);
  val32 &= ~0x3ffu;
  val32 |= tx0_a;
  this->write32(R_OFDM0_XA_TX_IQ_IMBALANCE, val32);

  val32 = this->read32(R_OFDM0_ENERGY_CCA_THRES);
  val32 &= ~(1u << 31);
  if ((x * oldval >> 7) & 0x1)
    val32 |= (1u << 31);
  this->write32(R_OFDM0_ENERGY_CCA_THRES, val32);

  int y = result[candidate][1];
  if (y & 0x00000200)
    y |= static_cast<int>(0xfffffc00);
  const int tx0_c = (y * static_cast<int>(oldval)) >> 8;

  val32 = this->read32(R_OFDM0_XC_TX_AFE);
  val32 &= ~0xf0000000u;
  val32 |= static_cast<uint32_t>((tx0_c & 0x3c0) >> 6) << 28;
  this->write32(R_OFDM0_XC_TX_AFE, val32);

  val32 = this->read32(R_OFDM0_XA_TX_IQ_IMBALANCE);
  val32 &= ~0x003f0000u;
  val32 |= static_cast<uint32_t>(tx0_c & 0x3f) << 16;
  this->write32(R_OFDM0_XA_TX_IQ_IMBALANCE, val32);

  val32 = this->read32(R_OFDM0_ENERGY_CCA_THRES);
  val32 &= ~(1u << 29);
  if ((y * static_cast<int>(oldval) >> 7) & 0x1)
    val32 |= (1u << 29);
  this->write32(R_OFDM0_ENERGY_CCA_THRES, val32);

  if (tx_only)
    return;

  uint32_t reg = result[candidate][2];
  val32 = this->read32(R_OFDM0_XA_RX_IQ_IMBALANCE);
  val32 &= ~0x3ffu;
  val32 |= (reg & 0x3ff);
  this->write32(R_OFDM0_XA_RX_IQ_IMBALANCE, val32);

  reg = result[candidate][3] & 0x3F;
  val32 = this->read32(R_OFDM0_XA_RX_IQ_IMBALANCE);
  val32 &= ~0xfc00u;
  val32 |= ((reg << 10) & 0xfc00);
  this->write32(R_OFDM0_XA_RX_IQ_IMBALANCE, val32);

  reg = (result[candidate][3] >> 6) & 0xF;
  val32 = this->read32(R_OFDM0_RX_IQ_EXT_ANTA);
  val32 &= ~0xf0000000u;
  val32 |= (reg << 28);
  this->write32(R_OFDM0_RX_IQ_EXT_ANTA, val32);
}

void RtlChip::fill_iqk_matrix_b_(bool iqk_ok, int result[][8], int candidate, bool tx_only) {
  if (!iqk_ok)
    return;
  uint32_t val32 = this->read32(R_OFDM0_XB_TX_IQ_IMBALANCE);
  const uint32_t oldval = val32 >> 22;

  uint32_t x = result[candidate][4];
  if (x & 0x00000200)
    x |= 0xfffffc00;
  const uint32_t tx1_a = (x * oldval) >> 8;

  val32 = this->read32(R_OFDM0_XB_TX_IQ_IMBALANCE);
  val32 &= ~0x3ffu;
  val32 |= tx1_a;
  this->write32(R_OFDM0_XB_TX_IQ_IMBALANCE, val32);

  val32 = this->read32(R_OFDM0_ENERGY_CCA_THRES);
  val32 &= ~(1u << 27);
  if ((x * oldval >> 7) & 0x1)
    val32 |= (1u << 27);
  this->write32(R_OFDM0_ENERGY_CCA_THRES, val32);

  int y = result[candidate][5];
  if (y & 0x00000200)
    y |= static_cast<int>(0xfffffc00);
  const int tx1_c = (y * static_cast<int>(oldval)) >> 8;

  val32 = this->read32(R_OFDM0_XD_TX_AFE);
  val32 &= ~0xf0000000u;
  val32 |= static_cast<uint32_t>((tx1_c & 0x3c0) >> 6) << 28;
  this->write32(R_OFDM0_XD_TX_AFE, val32);

  val32 = this->read32(R_OFDM0_XB_TX_IQ_IMBALANCE);
  val32 &= ~0x003f0000u;
  val32 |= static_cast<uint32_t>(tx1_c & 0x3f) << 16;
  this->write32(R_OFDM0_XB_TX_IQ_IMBALANCE, val32);

  val32 = this->read32(R_OFDM0_ENERGY_CCA_THRES);
  val32 &= ~(1u << 25);
  if ((y * static_cast<int>(oldval) >> 7) & 0x1)
    val32 |= (1u << 25);
  this->write32(R_OFDM0_ENERGY_CCA_THRES, val32);

  if (tx_only)
    return;

  uint32_t reg = result[candidate][6];
  val32 = this->read32(R_OFDM0_XB_RX_IQ_IMBALANCE);
  val32 &= ~0x3ffu;
  val32 |= (reg & 0x3ff);
  this->write32(R_OFDM0_XB_RX_IQ_IMBALANCE, val32);

  reg = result[candidate][7] & 0x3f;
  val32 = this->read32(R_OFDM0_XB_RX_IQ_IMBALANCE);
  val32 &= ~0xfc00u;
  val32 |= ((reg << 10) & 0xfc00);
  this->write32(R_OFDM0_XB_RX_IQ_IMBALANCE, val32);

  reg = (result[candidate][7] >> 6) & 0xf;
  val32 = this->read32(R_OFDM0_AGC_RSSI_TABLE);
  val32 &= ~0x0000f000u;
  val32 |= (reg << 12);
  this->write32(R_OFDM0_AGC_RSSI_TABLE, val32);
}

bool RtlChip::init_device(const uint8_t *firmware, size_t length) {
  if (length <= FW_HEADER_SIZE)
    return false;
  const uint16_t signature = static_cast<uint16_t>(firmware[0] | (firmware[1] << 8));
  switch (signature & 0xfff0) {
    case 0x92e0:
    case 0x92c0:
    case 0x88e0:
    case 0x88c0:
    case 0x5300:
    case 0x2300:
    case 0x88f0:
    case 0x10b0:
    case 0x92f0:
      break;
    default:
      ESP_LOGE(TAG, "Invalid firmware signature 0x%04X", signature);
      return false;
  }
  ESP_LOGI(TAG, "Firmware version %u.%u", static_cast<unsigned>(firmware[4] | (firmware[5] << 8)),
           static_cast<unsigned>(firmware[6]));

  uint8_t val8 = this->read8(R_CR);
  uint16_t val16 = this->read16(R_SYS_CLKR);
  bool macpower = !(val8 == 0xea || !(val16 & B_SYS_CLK_MAC_CLK_ENABLE));
  if (this->needs_full_init_)
    macpower = false;

  if (!this->power_on_()) {
    ESP_LOGE(TAG, "Power on failed");
    return false;
  }

  if (!macpower)
    this->init_queue_reserved_page_();

  if (!this->init_queue_priority_()) {
    ESP_LOGE(TAG, "Queue priority setup failed");
    return false;
  }

  this->write16(R_TRXFF_BNDY + 2, this->trxff_boundary_);

  if (this->hw_feature_report_)
    this->write8(R_C2HEVT_MSG_NORMAL, B_C2H_HW_FEATURE_DUMP);

  bool downloaded = false;
  for (int retry = 5; retry >= 0 && !downloaded; retry--) {
    this->failed_ = false;
    downloaded = this->download_firmware_(firmware + FW_HEADER_SIZE, length - FW_HEADER_SIZE);
  }
  if (!downloaded) {
    ESP_LOGE(TAG, "Firmware download failed");
    return false;
  }
  if (!this->start_firmware_())
    return false;

  if (!this->request_hw_feature_()) {
    ESP_LOGE(TAG, "Hardware feature report failed");
    return false;
  }

  this->phy_init_antenna_selection_();

  if (!this->init_mac_()) {
    ESP_LOGE(TAG, "MAC init failed");
    return false;
  }
  this->init_phy_bb_();
  if (!this->init_phy_rf_chip_()) {
    ESP_LOGE(TAG, "RF init failed");
    return false;
  }

  if (this->rtl_chip_ != RtlId::R8723B && this->rtl_chip_ != RtlId::R8192E && this->rtl_chip_ != RtlId::R8188E)
    this->write32(R_FPGA0_TX_INFO, 0x00000003);

  uint32_t val32 = B_FPGA0_RF_TRSW | B_FPGA0_RF_TRSWB | B_FPGA0_RF_ANTSW | B_FPGA0_RF_ANTSWB |
                   ((B_FPGA0_RF_ANTSW | B_FPGA0_RF_ANTSWB) << B_FPGA0_RF_BD_CTRL_SHIFT);
  if (!this->no_pape_)
    val32 |= (B_FPGA0_RF_PAPE | (B_FPGA0_RF_PAPE << B_FPGA0_RF_BD_CTRL_SHIFT));
  this->write32(R_FPGA0_XAB_RF_SW_CTRL, val32);

  if (this->rtl_chip_ != RtlId::R8192E && this->rtl_chip_ != RtlId::R8188E)
    this->write32(R_FPGA0_XA_RF_INT_OE, 0x66f60210);

  if (!macpower) {
    val8 = static_cast<uint8_t>(this->total_page_num_ + 1);
    this->write8(R_TXPKTBUF_BCNQ_BDNY, val8);
    this->write8(R_TXPKTBUF_MGQ_BDNY, val8);
    this->write8(R_TXPKTBUF_WMAC_LBK_BF_HD, val8);
    this->write8(R_TRXFF_BNDY, val8);
    this->write8(R_TDECTRL + 1, val8);
  }

  val8 = static_cast<uint8_t>((this->pbp_rx_ << B_PBP_PAGE_SIZE_RX_SHIFT) | (this->pbp_tx_ << B_PBP_PAGE_SIZE_TX_SHIFT));
  if (this->rtl_chip_ != RtlId::R8192E)
    this->write8(R_PBP, val8);

  if (!macpower) {
    if (!this->llt_init_())
      return false;
    this->usb_quirks_();

    if (this->has_tx_report_) {
      val8 = this->read8(R_TX_REPORT_CTRL);
      if (this->rtl_chip_ == RtlId::R8188E)
        val8 |= (1u << 0);
      val8 |= B_TX_REPORT_CTRL_TIMER_ENABLE;
      this->write8(R_TX_REPORT_CTRL, val8);
      this->write8(R_TX_REPORT_CTRL + 1, 0x02);
      this->write16(R_TX_REPORT_TIME, 0xcdf0);
      val8 = this->read8(0xa3);
      val8 &= 0xf8;
      this->write8(0xa3, val8);
    }
  }

  this->write8(R_RX_DRVINFO_SZ, 4);

  if (this->rtl_chip_ == RtlId::R8192E) {
    this->write32(R_HIMR0, 0x00);
    this->write32(R_HIMR1, 0x00);
  } else if (this->rtl_chip_ == RtlId::R8188F) {
    this->write32(R_HISR0, 0xffffffff);
    this->write32(R_HISR1, 0xffffffff);
  } else if (this->rtl_chip_ == RtlId::R8188E) {
    this->write32(R_HISR0, 0xffffffff);
    this->write32(R_HIMR0, B_IMR0_PSTIMEOUT | B_IMR0_TBDER | B_IMR0_CPWM | B_IMR0_CPWM2);
    this->write32(R_HIMR1, B_IMR1_TXERR | B_IMR1_RXERR | B_IMR1_TXFOVW | B_IMR1_RXFOVW);
    val8 = this->read8(R_USB_SPECIAL_OPTION);
    val8 |= B_USB_SPEC_INT_BULK_SELECT;
    this->write8(R_USB_SPECIAL_OPTION, val8);
  } else {
    this->write32(R_HISR, 0xffffffff);
    this->write32(R_HIMR, 0xffffffff);
  }

  val32 = B_RCR_ACCEPT_PHYS_MATCH | B_RCR_ACCEPT_MCAST | B_RCR_ACCEPT_BCAST | B_RCR_ACCEPT_MGMT_FRAME |
          B_RCR_HTC_LOC_CTRL | B_RCR_APPEND_PHYSTAT | B_RCR_APPEND_ICV | B_RCR_APPEND_MIC;
  this->write32(R_RCR, val32);
  this->regrcr_ = val32;

  if (this->init_reg_rxfltmap_) {
    this->write16(R_RXFLTMAP2, 0xffff);
    this->write16(R_RXFLTMAP1, 0x400);
    this->write16(R_RXFLTMAP0, 0xffff);
  } else {
    this->write32(R_MAR, 0xffffffff);
    this->write32(R_MAR + 4, 0xffffffff);
  }

  val32 = this->read32(R_RESPONSE_RATE_SET);
  val32 &= ~B_RESPONSE_RATE_BITMAP_ALL;
  val32 |= B_RESPONSE_RATE_RRSR_CCK_ONLY_1M;
  this->write32(R_RESPONSE_RATE_SET, val32);

  this->write16(R_SPEC_SIFS, static_cast<uint16_t>(((0x10u << B_SPEC_SIFS_CCK_SHIFT) & B_SPEC_SIFS_CCK_MASK) |
                                                    ((0x10u << B_SPEC_SIFS_OFDM_SHIFT) & B_SPEC_SIFS_OFDM_MASK)));
  this->write16(R_RETRY_LIMIT,
                static_cast<uint16_t>(((0x30u << B_RETRY_LIMIT_SHORT_SHIFT) & B_RETRY_LIMIT_SHORT_MASK) |
                                      ((0x30u << B_RETRY_LIMIT_LONG_SHIFT) & B_RETRY_LIMIT_LONG_MASK)));
  this->write16(R_SPEC_SIFS, static_cast<uint16_t>(((0x0au << B_SPEC_SIFS_CCK_SHIFT) & B_SPEC_SIFS_CCK_MASK) |
                                                    ((0x10u << B_SPEC_SIFS_OFDM_SHIFT) & B_SPEC_SIFS_OFDM_MASK)));

  this->write16(R_MAC_SPEC_SIFS, 0x100a);
  this->write16(R_SIFS_CCK, 0x100a);
  this->write16(R_SIFS_OFDM, 0x100a);

  this->write32(R_EDCA_BE_PARAM, 0x005ea42b);
  this->write32(R_EDCA_BK_PARAM, 0x0000a44f);
  this->write32(R_EDCA_VI_PARAM, 0x005ea324);
  this->write32(R_EDCA_VO_PARAM, 0x002fa226);

  this->write32(R_DARFRC, 0x00000000);
  this->write32(R_DARFRC + 4, 0x10080404);
  this->write32(R_RARFRC, 0x04030201);
  this->write32(R_RARFRC + 4, 0x08070605);

  val8 = this->read8(R_FWHW_TXQ_CTRL);
  val8 |= B_FWHW_TXQ_CTRL_AMPDU_RETRY;
  this->write8(R_FWHW_TXQ_CTRL, val8);

  this->write8(R_ACKTO, 0x40);

  val16 = B_BEACON_DISABLE_TSF_UPDATE | (B_BEACON_DISABLE_TSF_UPDATE << 8);
  this->write16(R_BEACON_CTRL, val16);
  this->write16(R_TBTT_PROHIBIT, 0x6404);
  if (this->rtl_chip_ != RtlId::R8188F)
    this->write8(R_DRIVER_EARLY_INT, B_DRIVER_EARLY_INT_TIME);
  this->write8(R_BEACON_DMA_TIME, B_BEACON_DMA_ATIME_INT_TIME);
  this->write16(R_BEACON_TCFG, 0x660F);

  if (this->has_init_burst_)
    this->init_burst_();
  this->init_aggregation_();
  if (this->init_reg_pkt_life_time_) {
    this->write16(R_PKT_VO_VI_LIFE_TIME, 0x0400);
    this->write16(R_PKT_BE_BK_LIFE_TIME, 0x0400);
  }

  val32 = this->read32(R_FPGA0_RF_MODE);
  val32 |= (B_FPGA_RF_MODE_CCK | B_FPGA_RF_MODE_OFDM);
  this->write32(R_FPGA0_RF_MODE, val32);

  this->write32(R_CAM_CMD, B_CAM_CMD_POLLING | (1u << 30));

  this->set_tx_power_(1, false);

  if (this->rtl_chip_ != RtlId::R8192E && this->rtl_chip_ != RtlId::R8188F && this->rtl_chip_ != RtlId::R8192C) {
    val8 = this->read8(R_LEDCFG2);
    val8 |= B_LEDCFG2_DPDT_SELECT;
    this->write8(R_LEDCFG2, val8);
  }

  this->write8(R_HWSEQ_CTRL, 0xff);
  this->write32(R_BAR_MODE_CTRL, 0x0201ffff);
  if (this->rtl_chip_ != RtlId::R8188F && this->rtl_chip_ != RtlId::R8188E)
    this->write16(R_FAST_EDCA_CTRL, 0);

  this->init_statistics_();

  if (this->is_8192e_) {
    val8 = this->read8(R_QUEUE_CTRL);
    val8 &= static_cast<uint8_t>(~(1u << 3));
    this->write8(R_QUEUE_CTRL, val8);
    this->write8(R_ACLK_MON, 0x00);
  } else if (this->rtl_chip_ == RtlId::R8188F || this->rtl_chip_ == RtlId::R8188E) {
    val8 = this->read8(R_GPIO_MUXCFG);
    val8 &= static_cast<uint8_t>(~B_GPIO_MUXCFG_IO_SEL_ENBT);
    this->write8(R_GPIO_MUXCFG, val8);
  }

  if (this->rtl_chip_ == RtlId::R8188F)
    this->write8(R_CCK_PD_THRESH, B_CCK_PD_TYPE1_LV1_TH);

  this->lc_calibrate_();
  this->phy_iq_calibrate_();

  if (this->gen2_thermal_meter_) {
    if (this->rtl_chip_ == RtlId::R8188F) {
      val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_T_METER_8723B);
      val32 |= 0x30000;
      this->write_rfreg(RfPath::A, B_RF6052_REG_T_METER_8723B, val32);
    } else {
      this->write_rfreg(RfPath::A, B_RF6052_REG_T_METER_8723B, 0x37cf8);
    }
  } else {
    this->write_rfreg(RfPath::A, B_RF6052_REG_T_METER, 0x60);
  }

  val8 = (30000 + B_NAV_UPPER_UNIT - 1) / B_NAV_UPPER_UNIT;
  this->write8(R_NAV_UPPER, val8);

  if (this->is_8192e_ || this->rtl_chip_ == RtlId::R8188E)
    this->write8(R_USB_HRPWM, 0x00);

  val32 = this->read32(R_FWHW_TXQ_CTRL);
  val32 |= B_FWHW_TXQ_CTRL_XMIT_MGMT_ACK;
  this->write32(R_FWHW_TXQ_CTRL, val32);

  if (this->is_8192e_) {
    val32 = this->read32(R_AFE_MISC);
    this->write8(R_8192E_LDOV12_CTRL, 0x75);
    val32 &= 0xfff00fff;
    val32 |= 0x0007e000;
    this->write32(R_AFE_MISC, val32);

    val32 = this->read32(R_FPGA0_XA_HSSI_PARM2);
    const bool cck_high = (val32 & B_FPGA0_HSSI_PARM2_CCK_HIGH_PWR) != 0;
    this->cck_agc_report_type_ = cck_high ? 1 : 0;
    val32 = this->read32(R_FPGA0_XB_HSSI_PARM2);
    if (cck_high != ((val32 & B_FPGA0_HSSI_PARM2_CCK_HIGH_PWR) != 0)) {
      if (cck_high) {
        val32 |= B_FPGA0_HSSI_PARM2_CCK_HIGH_PWR;
      } else {
        val32 &= ~B_FPGA0_HSSI_PARM2_CCK_HIGH_PWR;
      }
      this->write32(R_FPGA0_XB_HSSI_PARM2, val32);
    }
    val32 = this->read32(R_AGC_RPT);
    if (cck_high) {
      val32 |= B_AGC_RPT_CCK;
    } else {
      val32 &= ~B_AGC_RPT_CCK;
    }
    this->write32(R_AGC_RPT, val32);
  }

  this->init_done_();

  return !this->failed_;
}

void RtlChip::set_mac_(const uint8_t *mac) {
  for (int i = 0; i < 6; i++)
    this->write8(R_MACID + i, mac[i]);
}

void RtlChip::set_bssid(const uint8_t *bssid) {
  for (int i = 0; i < 6; i++)
    this->write8(R_BSSID + i, bssid[i]);
}

void RtlChip::clear_bssid() {
  static const uint8_t ZERO[6] = {};
  this->set_bssid(ZERO);
}

void RtlChip::set_linktype_(LinkType linktype) {
  const uint8_t type = linktype == LinkType::STATION ? B_MSR_LINKTYPE_STATION : B_MSR_LINKTYPE_NONE;
  uint8_t val8 = this->read8(R_MSR) & 0x0c;
  val8 |= type;
  this->write8(R_MSR, val8);
}

void RtlChip::stop_tx_beacon_() {
  uint8_t val8 = this->read8(R_FWHW_TXQ_CTRL + 2);
  val8 &= static_cast<uint8_t>(~(1u << 6));
  this->write8(R_FWHW_TXQ_CTRL + 2, val8);
  this->write8(R_TBTT_PROHIBIT + 1, 0x64);
  val8 = this->read8(R_TBTT_PROHIBIT + 2);
  val8 &= static_cast<uint8_t>(~(1u << 0));
  this->write8(R_TBTT_PROHIBIT + 2, val8);
}

bool RtlChip::start() {
  this->enable_rf_();
  this->write16(R_RXFLTMAP2, 0xffff);
  this->write16(R_RXFLTMAP0, 0xffff);
  this->write32_mask(R_OFDM0_XA_AGC_CORE1, B_OFDM0_X_AGC_CORE1_IGI_MASK, 0x1e);
  return !this->failed_;
}

void RtlChip::set_station(const uint8_t *mac) {
  this->stop_tx_beacon_();
  uint8_t val8 = this->read8(R_BEACON_CTRL);
  val8 |= B_BEACON_ATIM | B_BEACON_FUNCTION_ENABLE | B_BEACON_DISABLE_TSF_UPDATE;
  this->write8(R_BEACON_CTRL, val8);
  this->set_linktype_(LinkType::STATION);
  this->set_mac_(mac);
}

void RtlChip::update_filter_(bool promiscuous) {
  uint32_t rcr = this->regrcr_;
  rcr &= ~B_RCR_ACCEPT_CRC32;
  if (promiscuous) {
    rcr &= ~(B_RCR_CHECK_BSSID_BEACON | B_RCR_CHECK_BSSID_MATCH);
  } else {
    rcr |= B_RCR_CHECK_BSSID_BEACON | B_RCR_CHECK_BSSID_MATCH;
  }
  rcr &= ~B_RCR_ACCEPT_CTRL_FRAME;
  rcr &= ~B_RCR_ACCEPT_AP;
  rcr &= ~B_RCR_ACCEPT_PM;
  this->write32(R_RCR, rcr);
  this->regrcr_ = rcr;
}

void RtlChip::set_scan_mode(bool scanning) {
  uint8_t val8 = this->read8(R_BEACON_CTRL);
  if (scanning) {
    val8 |= B_BEACON_DISABLE_TSF_UPDATE;
  } else {
    val8 &= static_cast<uint8_t>(~B_BEACON_DISABLE_TSF_UPDATE);
  }
  this->write8(R_BEACON_CTRL, val8);
  this->update_filter_(scanning);
}

void RtlChip::set_erp(bool short_preamble, bool short_slot) {
  uint32_t val32 = this->read32(R_RESPONSE_RATE_SET);
  if (short_preamble) {
    val32 |= B_RSR_ACK_SHORT_PREAMBLE;
  } else {
    val32 &= ~B_RSR_ACK_SHORT_PREAMBLE;
  }
  this->write32(R_RESPONSE_RATE_SET, val32);
  this->write8(R_SLOT, short_slot ? 9 : 20);
}

void RtlChip::set_basic_rates(uint32_t rate_cfg) {
  rate_cfg &= B_RESPONSE_RATE_BITMAP_ALL;
  uint32_t val32 = this->read32(R_RESPONSE_RATE_SET);
  val32 &= B_RESPONSE_RATE_RRSR_INIT_2G;
  val32 |= rate_cfg;
  this->write32(R_RESPONSE_RATE_SET, val32);
  uint8_t rate_idx = 0;
  if (rate_cfg != 0)
    rate_idx = static_cast<uint8_t>(31 - __builtin_clz(rate_cfg));
  this->write8(R_INIRTS_RATE_SEL, rate_idx);
}

void RtlChip::join_bss(uint32_t rate_mask, bool sgi, uint16_t aid) {
  this->rate_mask_ = rate_mask;
  this->rssi_level_ = RATR_STA_INIT;
  this->set_linktype_(LinkType::STATION);
  this->update_rate_mask_(rate_mask, 0, sgi, false);
  this->write8(R_BCN_MAX_ERR, 0xff);
  this->stop_tx_beacon_();
  this->write16(R_BCN_PSR_RPT, static_cast<uint16_t>(0xc000 | aid));
  this->report_connect_(true);
  this->update_filter_(false);
}

void RtlChip::leave_bss() {
  uint8_t val8 = this->read8(R_BEACON_CTRL);
  val8 |= B_BEACON_DISABLE_TSF_UPDATE;
  this->write8(R_BEACON_CTRL, val8);
  this->report_connect_(false);
  this->clear_bssid();
}

void RtlChip::refresh_rate_mask(int signal, uint16_t wireless_mode, uint32_t supported_mask, bool sgi, bool force) {
  if (signal < NOISE_FLOOR_MIN) {
    signal = NOISE_FLOOR_MIN;
  } else if (signal > 0) {
    signal = 0;
  }
  const uint8_t snr = static_cast<uint8_t>(signal - NOISE_FLOOR_MIN);
  this->report_rssi_(snr);

  uint8_t snr_thresh_high = SNR_THRESH_HIGH;
  uint8_t snr_thresh_low = SNR_THRESH_LOW;
  const uint8_t go_up_gap = 5;
  switch (this->rssi_level_) {
    case RATR_STA_MID:
      snr_thresh_high += go_up_gap;
      break;
    case RATR_STA_LOW:
      snr_thresh_high += go_up_gap;
      snr_thresh_low += go_up_gap;
      break;
    default:
      break;
  }

  uint8_t rssi_level;
  if (snr > snr_thresh_high) {
    rssi_level = RATR_STA_HIGH;
  } else if (snr > snr_thresh_low) {
    rssi_level = RATR_STA_MID;
  } else {
    rssi_level = RATR_STA_LOW;
  }
  if (rssi_level == this->rssi_level_ && !force)
    return;

  uint32_t rate_bitmap = supported_mask;
  uint8_t ratr_idx;
  const bool two_ss = this->tx_paths_ == 2 && this->rx_paths_ == 2;
  switch (wireless_mode) {
    case B_WIRELESS_MODE_B:
      ratr_idx = RATEID_B;
      if (rate_bitmap & 0x0000000c) {
        rate_bitmap &= 0x0000000d;
      } else {
        rate_bitmap &= 0x0000000f;
      }
      break;
    case B_WIRELESS_MODE_G:
      ratr_idx = RATEID_G;
      if (rssi_level == RATR_STA_HIGH) {
        rate_bitmap &= 0x00000f00;
      } else {
        rate_bitmap &= 0x00000ff0;
      }
      break;
    case (B_WIRELESS_MODE_B | B_WIRELESS_MODE_G):
      ratr_idx = RATEID_BG;
      if (rssi_level == RATR_STA_HIGH) {
        rate_bitmap &= 0x00000f00;
      } else if (rssi_level == RATR_STA_MID) {
        rate_bitmap &= 0x00000ff0;
      } else {
        rate_bitmap &= 0x00000ff5;
      }
      break;
    case B_WIRELESS_MODE_N_24G:
    case (B_WIRELESS_MODE_G | B_WIRELESS_MODE_N_24G):
      ratr_idx = two_ss ? RATEID_GN_N2SS : RATEID_GN_N1SS;
      break;
    case (B_WIRELESS_MODE_B | B_WIRELESS_MODE_G | B_WIRELESS_MODE_N_24G):
    case (B_WIRELESS_MODE_B | B_WIRELESS_MODE_N_24G):
      ratr_idx = two_ss ? RATEID_BGN_20M_2SS_BN : RATEID_BGN_20M_1SS_BN;
      if (two_ss) {
        if (rssi_level == RATR_STA_HIGH) {
          rate_bitmap &= 0x0f8f0000;
        } else if (rssi_level == RATR_STA_MID) {
          rate_bitmap &= 0x0f8ff000;
        } else {
          rate_bitmap &= 0x0f8ff005;
        }
      } else {
        if (rssi_level == RATR_STA_HIGH) {
          rate_bitmap &= 0x000f0000;
        } else if (rssi_level == RATR_STA_MID) {
          rate_bitmap &= 0x000ff000;
        } else {
          rate_bitmap &= 0x000ff005;
        }
      }
      break;
    default:
      ratr_idx = RATEID_BGN_40M_2SS;
      rate_bitmap &= 0x0fffffff;
      break;
  }

  this->rssi_level_ = rssi_level;
  this->update_rate_mask_(rate_bitmap, ratr_idx, sgi, false);
}

void RtlChip::write_key(uint8_t index, uint8_t key_id, bool pairwise, const uint8_t *mac, const uint8_t *key) {
  uint16_t val16 = this->read16(R_CR);
  val16 |= B_CR_SECURITY_ENABLE;
  this->write16(R_CR, val16);

  uint8_t val8 = B_SEC_CFG_TX_SEC_ENABLE | B_SEC_CFG_TXBC_USE_DEFKEY | B_SEC_CFG_RX_SEC_ENABLE |
                 B_SEC_CFG_RXBC_USE_DEFKEY;
  val8 |= B_SEC_CFG_TX_USE_DEFKEY | B_SEC_CFG_RX_USE_DEFKEY;
  this->write8(R_SECURITY_CFG, val8);

  static constexpr uint32_t CIPHER_CCMP = 0x000fac04;
  const uint32_t addr = static_cast<uint32_t>(index) << B_CAM_CMD_KEY_SHIFT;
  uint32_t ctrl = ((CIPHER_CCMP & 0x0f) << 2) | key_id | B_CAM_WRITE_VALID;
  if (!pairwise)
    ctrl |= (1u << 6);

  for (int j = 5; j >= 0; j--) {
    uint32_t val32;
    switch (j) {
      case 0:
        val32 = ctrl | (static_cast<uint32_t>(mac[0]) << 16) | (static_cast<uint32_t>(mac[1]) << 24);
        break;
      case 1:
        val32 = static_cast<uint32_t>(mac[2]) | (static_cast<uint32_t>(mac[3]) << 8) |
                (static_cast<uint32_t>(mac[4]) << 16) | (static_cast<uint32_t>(mac[5]) << 24);
        break;
      default: {
        const int i = (j - 2) << 2;
        val32 = static_cast<uint32_t>(key[i]) | (static_cast<uint32_t>(key[i + 1]) << 8) |
                (static_cast<uint32_t>(key[i + 2]) << 16) | (static_cast<uint32_t>(key[i + 3]) << 24);
        break;
      }
    }
    this->write32(R_CAM_WRITE, val32);
    this->write32(R_CAM_CMD, B_CAM_CMD_POLLING | B_CAM_CMD_WRITE | (addr + j));
    this->delay_us(100);
  }
  this->cam_map_ |= static_cast<uint8_t>(1u << index);
}

void RtlChip::clear_key(uint8_t index) {
  this->write32(R_CAM_WRITE, 0x00000000);
  this->write32(R_CAM_CMD, B_CAM_CMD_POLLING | B_CAM_CMD_WRITE | (static_cast<uint32_t>(index) << B_CAM_CMD_KEY_SHIFT));
  this->cam_map_ &= static_cast<uint8_t>(~(1u << index));
}

void RtlChip::clear_all_keys() {
  for (uint8_t i = 0; i < 8; i++) {
    if (this->cam_map_ & (1u << i))
      this->clear_key(i);
  }
}

void free_chip(RtlChip *chip) {
  if (chip == nullptr)
    return;
  chip->~RtlChip();
  heap_caps_free(chip);
}

}

#endif
