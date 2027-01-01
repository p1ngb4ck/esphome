#include "rtl_chip.h"

#ifdef USE_USB_WIFI

#include "rtl_regs.h"

#include "esphome/core/log.h"

#include <cstring>

namespace esphome::usb_wifi {

static const char *const TAG = "usb_wifi.chip";

static constexpr uint8_t H2C_MAX_MBOX = 4;
static constexpr uint8_t H2C_EXT = 0x80;
static constexpr uint8_t H2C_JOIN_BSS_REPORT = 2;
static constexpr uint8_t H2C_SET_RSSI = 5;
static constexpr uint8_t H2C_SET_RATE_MASK = 6 | H2C_EXT;
static constexpr uint8_t H2C_8723B_BT_WLAN_CALIBRATION = 0x6d;
static constexpr int MAX_TOLERANCE = 5;

void RtlChip::gen1_h2c_(const uint8_t *data, uint8_t length) {
  const uint8_t mbox = this->next_mbox_;
  const uint16_t mbox_reg = R_HMBOX_0 + mbox * 4;
  const uint16_t mbox_ext_reg = R_HMBOX_EXT_0 + mbox * 2;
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
  uint8_t raw[6]{};
  std::memcpy(raw, data, length < sizeof(raw) ? length : sizeof(raw));
  if (length > 4)
    this->write16(mbox_ext_reg, static_cast<uint16_t>(raw[4] | (raw[5] << 8)));
  this->write32(mbox_reg, static_cast<uint32_t>(raw[0]) | (static_cast<uint32_t>(raw[1]) << 8) |
                              (static_cast<uint32_t>(raw[2]) << 16) | (static_cast<uint32_t>(raw[3]) << 24));
  this->next_mbox_ = (mbox + 1) % H2C_MAX_MBOX;
}

void RtlChip::gen1_update_rate_mask_(uint32_t mask, bool sgi) {
  uint8_t h2c[6]{};
  h2c[0] = H2C_SET_RATE_MASK;
  h2c[1] = static_cast<uint8_t>(mask >> 16);
  h2c[2] = static_cast<uint8_t>(mask >> 24);
  h2c[3] = static_cast<uint8_t>(0x80 | (sgi ? 0x20 : 0));
  h2c[4] = static_cast<uint8_t>(mask);
  h2c[5] = static_cast<uint8_t>(mask >> 8);
  this->gen1_h2c_(h2c, sizeof(h2c));
}

void RtlChip::gen1_report_connect_(bool connect) {
  uint8_t h2c[2]{};
  h2c[0] = H2C_JOIN_BSS_REPORT;
  h2c[1] = connect ? 1 : 0;
  this->gen1_h2c_(h2c, sizeof(h2c));
}

void RtlChip::gen1_report_rssi_(uint8_t macid, uint8_t rssi) {
  uint8_t h2c[4]{};
  h2c[0] = H2C_SET_RSSI;
  h2c[1] = macid;
  h2c[3] = rssi;
  this->gen1_h2c_(h2c, sizeof(h2c));
}

bool RtlChip::llt_write_(uint8_t address, uint8_t data) {
  uint32_t value = B_LLT_OP_WRITE | (static_cast<uint32_t>(address) << 8) | data;
  this->write32(R_LLT_INIT, value);
  int count = 0;
  do {
    value = this->read32(R_LLT_INIT);
    if ((value & B_LLT_OP_MASK) == B_LLT_OP_INACTIVE)
      return true;
  } while (count++ < 20 && !this->failed_);
  return false;
}

bool RtlChip::init_llt_table_() {
  const uint8_t last_tx_page = static_cast<uint8_t>(this->total_page_num_);
  const int last_entry = this->last_llt_entry_ != 0 ? this->last_llt_entry_ : 255;
  for (int i = 0; i < last_tx_page; i++) {
    if (!this->llt_write_(static_cast<uint8_t>(i), static_cast<uint8_t>(i + 1)))
      return false;
  }
  if (!this->llt_write_(last_tx_page, 0xff))
    return false;
  for (int i = last_tx_page + 1; i < last_entry; i++) {
    if (!this->llt_write_(static_cast<uint8_t>(i), static_cast<uint8_t>(i + 1)))
      return false;
  }
  return this->llt_write_(static_cast<uint8_t>(last_entry), static_cast<uint8_t>(last_tx_page + 1));
}

void RtlChip::init_burst_() {
  uint8_t val8 = this->read8(R_RXDMA_PRO_8723B);
  val8 &= static_cast<uint8_t>(~(B_RXDMA_PRO_DMA_BURST_SIZE | B_RXDMA_PRO_DMA_BURST_CNT));
  val8 |= static_cast<uint8_t>((1u << 4) | (3u << 2));
  val8 |= B_RXDMA_PRO_DMA_MODE;
  this->write8(R_RXDMA_PRO_8723B, val8);

  val8 = this->read8(R_HT_SINGLE_AMPDU_8723B);
  val8 |= B_HT_SINGLE_AMPDU_ENABLE;
  this->write8(R_HT_SINGLE_AMPDU_8723B, val8);

  this->write16(R_MAX_AGGR_NUM, this->max_aggr_num_);
  this->write8(R_AMPDU_MAX_TIME_8723B, this->ampdu_max_time_);
  this->write32(R_AGGLEN_LMT, 0xffffffff);
  this->write8(R_RX_PKT_LIMIT, 0x18);
  this->write8(R_PIFS, 0x00);
  if (this->rtl_chip_ == RtlId::R8188F) {
    this->write8(R_FWHW_TXQ_CTRL, B_FWHW_TXQ_CTRL_AMPDU_RETRY);
    this->write32(R_FAST_EDCA_CTRL, 0x03086666);
  }
  this->write8(R_USTIME_TSF_8723B, this->ustime_tsf_edca_);
  this->write8(R_USTIME_EDCA, this->ustime_tsf_edca_);

  val8 = this->read8(R_RSV_CTRL);
  val8 |= B_RSV_CTRL_WLOCK_1C | B_RSV_CTRL_DIS_PRST;
  this->write8(R_RSV_CTRL, val8);
}

bool RtlChip::request_hw_feature_() {
  if (!this->hw_feature_report_)
    return true;
  bool ready = false;
  for (int i = 0; i < 80 && !this->failed_; i++) {
    if (this->read8(R_C2HEVT_MSG_NORMAL) == B_C2H_HW_FEATURE_REPORT) {
      ready = true;
      break;
    }
    this->delay_ms(10);
  }
  if (!ready)
    return false;
  for (int i = 0; i < 13; i++)
    this->read8(R_C2HEVT_MSG_NORMAL + 2 + i);
  this->write8(R_C2HEVT_MSG_NORMAL, 0);
  return !this->failed_;
}

void RtlChip::phy_init_antenna_selection_common_() {
  uint32_t val32 = this->read32(R_PAD_CTRL1);
  val32 &= ~((1u << 20) | (1u << 24));
  this->write32(R_PAD_CTRL1, val32);

  val32 = this->read32(R_GPIO_MUXCFG);
  val32 &= ~(1u << 4);
  this->write32(R_GPIO_MUXCFG, val32);

  val32 = this->read32(R_GPIO_MUXCFG);
  val32 |= (1u << 3);
  this->write32(R_GPIO_MUXCFG, val32);

  val32 = this->read32(R_LEDCFG0);
  val32 |= (1u << 24);
  this->write32(R_LEDCFG0, val32);

  val32 = this->read32(R_LEDCFG0);
  val32 &= ~(1u << 23);
  this->write32(R_LEDCFG0, val32);

  val32 = this->read32(R_RFE_BUFFER);
  val32 |= ((1u << 0) | (1u << 1));
  this->write32(R_RFE_BUFFER, val32);

  val32 = this->read32(R_RFE_CTRL_ANTA_SRC);
  val32 &= 0xffffff00;
  val32 |= 0x77;
  this->write32(R_RFE_CTRL_ANTA_SRC, val32);

  val32 = this->read32(R_PWR_DATA);
  val32 |= B_PWR_DATA_EEPRPAD_RFE_CTRL_EN;
  this->write32(R_PWR_DATA, val32);
}

void RtlChip::disabled_to_emu_common_() {
  uint8_t val8 = this->read8(R_APS_FSMCO + 1);
  val8 &= static_cast<uint8_t>(~((1u << 3) | (1u << 7)));
  this->write8(R_APS_FSMCO + 1, val8);

  val8 = this->read8(R_GPIO_INTM + 2);
  val8 &= static_cast<uint8_t>(~(1u << 0));
  this->write8(R_GPIO_INTM + 2, val8);

  val8 = this->read8(R_APS_FSMCO + 1);
  val8 &= static_cast<uint8_t>(~((1u << 3) | (1u << 4)));
  this->write8(R_APS_FSMCO + 1, val8);
}

void RtlChip::prepare_calibrate_(uint8_t start) {
  const uint8_t h2c[2] = {H2C_8723B_BT_WLAN_CALIBRATION, start};
  this->gen2_h2c_(h2c, sizeof(h2c));
}

bool RtlChip::simularity_compare_(int result[][8], int c1, int c2) {
  uint32_t simubitmap = 0;
  int candidate[2] = {-1, -1};
  bool retval = true;
  const uint32_t bound = this->tx_paths_ > 1 ? 8 : 4;

  for (uint32_t i = 0; i < bound; i++) {
    const uint32_t diff = (result[c1][i] > result[c2][i]) ? static_cast<uint32_t>(result[c1][i] - result[c2][i])
                                                          : static_cast<uint32_t>(result[c2][i] - result[c1][i]);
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
  if (!(simubitmap & 0x0f)) {
    for (int i = 0; i < 4; i++)
      result[3][i] = result[c1][i];
  } else if (!(simubitmap & 0xf0) && this->tx_paths_ > 1) {
    for (int i = 4; i < 8; i++)
      result[3][i] = result[c1][i];
  }
  return false;
}

}

#endif
