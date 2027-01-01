#include "rtl_chip.h"

#ifdef USE_USB_WIFI

#include <cstring>

namespace esphome::usb_wifi {

static constexpr size_t TX_DESC32_SIZE = 32;
static constexpr size_t TX_DESC40_SIZE = 40;
static constexpr size_t RX_DESC16_SIZE = 24;
static constexpr size_t RX_DESC24_SIZE = 24;
static constexpr uint8_t TXDESC_OWN = 1u << 7;
static constexpr uint8_t TXDESC_BROADMULTICAST = 1u << 0;
static constexpr uint8_t TXDESC_LAST_SEGMENT = 1u << 2;
static constexpr uint8_t TXDESC_FIRST_SEGMENT = 1u << 3;
static constexpr uint32_t TXDESC_QUEUE_SHIFT = 8;
static constexpr uint32_t TXDESC_SEC_AES = 0x00c00000;
static constexpr uint32_t TXDESC32_AGG_BREAK = 1u << 6;
static constexpr uint32_t TXDESC32_SEQ_SHIFT = 16;
static constexpr uint32_t TXDESC32_QOS = 1u << 6;
static constexpr uint32_t TXDESC32_USE_DRIVER_RATE = 1u << 8;
static constexpr uint32_t TXDESC32_PT_STAGE_SHIFT = 15;
static constexpr uint32_t TXDESC32_SHORT_GI = 1u << 6;
static constexpr uint32_t TXDESC32_RETRY_LIMIT_ENABLE = 1u << 17;
static constexpr uint32_t TXDESC32_RETRY_LIMIT_SHIFT = 18;
static constexpr uint32_t TXDESC_ANTENNA_SELECT_A = 1u << 24;
static constexpr uint32_t TXDESC_ANTENNA_SELECT_B = 1u << 25;
static constexpr uint32_t TXDESC_ANTENNA_SELECT_C = 1u << 29;
static constexpr uint32_t TXDESC40_AGG_BREAK = 1u << 16;
static constexpr uint32_t TXDESC40_USE_DRIVER_RATE = 1u << 8;
static constexpr uint32_t TXDESC40_DATA_RATE_FB_SHIFT = 8;
static constexpr uint32_t TXDESC40_RETRY_LIMIT_ENABLE = 1u << 17;
static constexpr uint32_t TXDESC40_RETRY_LIMIT_SHIFT = 18;
static constexpr uint32_t TXDESC40_HW_SEQ_ENABLE = 1u << 15;
static constexpr uint32_t TXDESC40_SEQ_SHIFT = 12;
static constexpr uint8_t DESC_RATE_6M = 0x04;
static constexpr uint8_t RX_ENC_NONE = 0;

static void put_le16(uint8_t *p, uint16_t value) {
  p[0] = static_cast<uint8_t>(value);
  p[1] = static_cast<uint8_t>(value >> 8);
}

static void put_le32(uint8_t *p, uint32_t value) {
  put_le16(p, static_cast<uint16_t>(value));
  put_le16(p + 2, static_cast<uint16_t>(value >> 16));
}

static uint32_t get_le32(const uint8_t *p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

static void tx_common(uint8_t *desc, size_t desc_size, const TxFrameInfo &info) {
  std::memset(desc, 0, desc_size);
  put_le16(desc, info.length);
  desc[2] = static_cast<uint8_t>(desc_size);
  desc[3] = static_cast<uint8_t>(TXDESC_OWN | TXDESC_FIRST_SEGMENT | TXDESC_LAST_SEGMENT |
                                 (info.broadcast ? TXDESC_BROADMULTICAST : 0));
  uint32_t txdw1 = static_cast<uint32_t>(info.queue) << TXDESC_QUEUE_SHIFT;
  if (info.encrypted)
    txdw1 |= TXDESC_SEC_AES;
  put_le32(desc + 4, txdw1);
}

static void tx_csum(uint8_t *desc) {
  uint16_t csum = 0;
  put_le16(desc + 28, 0);
  for (int i = 0; i < 16; i++)
    csum = static_cast<uint16_t>(csum ^ static_cast<uint16_t>(desc[i * 2] | (desc[i * 2 + 1] << 8)));
  put_le16(desc + 28, csum);
}

void RtlChip::fill_tx_desc_v1_(uint8_t *desc, const TxFrameInfo &info) {
  tx_common(desc, TX_DESC32_SIZE, info);
  uint32_t txdw1 = get_le32(desc + 4);
  txdw1 |= TXDESC32_AGG_BREAK;
  uint32_t txdw4 = 0;
  uint32_t txdw5 = 0;
  if (info.data)
    txdw5 |= 0x0001ff00;
  if (info.management) {
    txdw5 = (6u << TXDESC32_RETRY_LIMIT_SHIFT) | TXDESC32_RETRY_LIMIT_ENABLE;
    txdw4 |= TXDESC32_USE_DRIVER_RATE;
  }
  if (info.qos)
    txdw4 |= TXDESC32_QOS;
  if (info.sgi)
    txdw5 |= TXDESC32_SHORT_GI;
  put_le32(desc + 4, txdw1);
  put_le32(desc + 12, static_cast<uint32_t>(info.sequence & 0xfff) << TXDESC32_SEQ_SHIFT);
  put_le32(desc + 16, txdw4);
  put_le32(desc + 20, txdw5);
  tx_csum(desc);
}

void RtlChip::fill_tx_desc_v2_(uint8_t *desc, const TxFrameInfo &info) {
  tx_common(desc, TX_DESC40_SIZE, info);
  uint32_t txdw2 = TXDESC40_AGG_BREAK;
  uint32_t txdw3 = 0;
  uint32_t txdw4 = 0;
  if (info.data)
    txdw4 |= (0x1fu << TXDESC40_DATA_RATE_FB_SHIFT);
  uint32_t txdw8 = 0;
  const uint32_t txdw9 = static_cast<uint32_t>(info.sequence & 0xfff) << TXDESC40_SEQ_SHIFT;
  if (info.management) {
    txdw3 |= TXDESC40_USE_DRIVER_RATE;
    txdw4 = (6u << TXDESC40_RETRY_LIMIT_SHIFT) | TXDESC40_RETRY_LIMIT_ENABLE;
  }
  if (!info.qos)
    txdw8 |= TXDESC40_HW_SEQ_ENABLE;
  put_le32(desc + 8, txdw2);
  put_le32(desc + 12, txdw3);
  put_le32(desc + 16, txdw4);
  put_le32(desc + 32, txdw8);
  put_le32(desc + 36, txdw9);
  tx_csum(desc);
}

void RtlChip::fill_tx_desc_v3_(uint8_t *desc, const TxFrameInfo &info, uint8_t rate, uint8_t pt_stage, bool rate_sgi) {
  tx_common(desc, TX_DESC32_SIZE, info);
  uint32_t txdw2 = TXDESC40_AGG_BREAK | TXDESC_ANTENNA_SELECT_A | TXDESC_ANTENNA_SELECT_B;
  uint32_t txdw4 = 0;
  uint32_t txdw5 = 0;
  if (info.data) {
    txdw5 = rate;
    txdw4 |= TXDESC32_USE_DRIVER_RATE;
    txdw4 |= static_cast<uint32_t>(pt_stage & 0x7) << TXDESC32_PT_STAGE_SHIFT;
    txdw5 |= 0x0001ff00;
  }
  if (info.management) {
    txdw5 = (6u << TXDESC32_RETRY_LIMIT_SHIFT) | TXDESC32_RETRY_LIMIT_ENABLE;
    txdw4 |= TXDESC32_USE_DRIVER_RATE;
  }
  if (info.qos)
    txdw4 |= TXDESC32_QOS;
  if (info.sgi && rate_sgi)
    txdw5 |= TXDESC32_SHORT_GI;
  put_le32(desc + 8, txdw2);
  put_le32(desc + 12, static_cast<uint32_t>(info.sequence & 0xfff) << TXDESC32_SEQ_SHIFT);
  put_le32(desc + 16, txdw4);
  put_le32(desc + 20, txdw5);
  put_le16(desc + 30, static_cast<uint16_t>(TXDESC_ANTENNA_SELECT_C >> 16));
  tx_csum(desc);
}

size_t RtlChip::parse_rx_desc16_(const uint8_t *buffer, size_t length, RxFrame &frame) {
  if (length < RX_DESC16_SIZE)
    return 0;
  const uint32_t d0 = get_le32(buffer);
  const uint32_t d3 = get_le32(buffer + 12);
  const uint32_t d4 = get_le32(buffer + 16);

  const size_t pkt_len = d0 & 0x3fff;
  const size_t drvinfo_sz = ((d0 >> 16) & 0x0f) * 8;
  const size_t shift = (d0 >> 24) & 0x03;
  const size_t data_offset = RX_DESC16_SIZE + drvinfo_sz + shift;
  const size_t pkt_offset = (pkt_len + drvinfo_sz + shift + RX_DESC16_SIZE + 127) & ~static_cast<size_t>(127);
  const uint8_t rpt_sel = (d3 >> 14) & 0x03;

  if (rpt_sel != 0) {
    if (RX_DESC16_SIZE + pkt_len > length)
      return 0;
    frame.c2h = true;
    frame.frame = buffer + RX_DESC16_SIZE;
    frame.length = static_cast<uint16_t>(pkt_len & 0x3ff);
    if (rpt_sel == 2)
      frame.report = (d4 & 1) ? RX_REPORT_VALID : RX_REPORT_INVALID;
    return pkt_offset > length ? length : pkt_offset;
  }

  if (data_offset + pkt_len > length)
    return 0;
  frame.frame = buffer + data_offset;
  frame.length = static_cast<uint16_t>(pkt_len);
  frame.crc_error = (d0 >> 14) & 1;
  frame.icv_error = (d0 >> 15) & 1;
  const uint8_t security = (d0 >> 20) & 0x07;
  const bool swdec = (d0 >> 27) & 1;
  frame.decrypted = !swdec && security != RX_ENC_NONE;
  frame.rssi = -100;
  const bool phy_stats = (d0 >> 26) & 1;
  if (phy_stats && drvinfo_sz >= 6) {
    const uint8_t *stats = buffer + RX_DESC16_SIZE;
    const uint8_t rxmcs = d3 & 0x3f;
    const bool rxht = (d3 >> 6) & 1;
    if (!rxht && rxmcs < DESC_RATE_6M) {
      frame.rssi = this->cck_rssi_(stats[5]);
    } else {
      frame.rssi = static_cast<int8_t>((stats[4] >> 1) - 110);
    }
  }
  return pkt_offset > length ? length : pkt_offset;
}

size_t RtlChip::parse_rx_desc24_(const uint8_t *buffer, size_t length, RxFrame &frame) {
  if (length < RX_DESC24_SIZE)
    return 0;
  const uint32_t d0 = get_le32(buffer);
  const uint32_t d2 = get_le32(buffer + 8);
  const uint32_t d3 = get_le32(buffer + 12);

  const size_t pkt_len = d0 & 0x3fff;
  const size_t drvinfo_sz = ((d0 >> 16) & 0x0f) * 8;
  const size_t shift = (d0 >> 24) & 0x03;
  const size_t data_offset = RX_DESC24_SIZE + drvinfo_sz + shift;
  if (data_offset + pkt_len > length)
    return 0;
  const size_t pkt_offset = (pkt_len + drvinfo_sz + shift + RX_DESC24_SIZE + 7) & ~static_cast<size_t>(7);

  frame.frame = buffer + data_offset;
  frame.length = static_cast<uint16_t>(pkt_len);
  frame.crc_error = (d0 >> 14) & 1;
  frame.icv_error = (d0 >> 15) & 1;
  frame.c2h = (d2 >> 28) & 1;
  const uint8_t security = (d0 >> 20) & 0x07;
  const bool swdec = (d0 >> 27) & 1;
  frame.decrypted = !swdec && security != RX_ENC_NONE;
  frame.rssi = -100;

  const bool phy_stats = (d0 >> 26) & 1;
  if (phy_stats && drvinfo_sz >= 6) {
    const uint8_t *stats = buffer + RX_DESC24_SIZE;
    const uint8_t rxmcs = d3 & 0x7f;
    if (rxmcs < DESC_RATE_6M) {
      frame.rssi = this->cck_rssi_(stats[5]);
    } else {
      frame.rssi = static_cast<int8_t>((stats[4] >> 1) - 110);
    }
  }
  return pkt_offset > length ? length : pkt_offset;
}

}

#endif
