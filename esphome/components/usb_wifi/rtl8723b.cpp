// Tables after Linux rtl8xxxu, GPL-2.0-only: see NOTICE.md
#include "rtl_chip.h"

#ifdef USE_USB_WIFI

#include "rtl_regs.h"

#include "esphome/core/log.h"

#include <cstring>
#include <new>

namespace esphome::usb_wifi {

static const char *const TAG = "usb_wifi.8723b";

static const RegValue8 RTL8723B_MAC_INIT_TABLE[] = {
{0x02f,0x30},{0x035,0x00},{0x039,0x08},{0x04e,0xe0},{0x064,0x00},{0x067,0x20},{0x428,0x0a},
{0x429,0x10},{0x430,0x00},{0x431,0x00},{0x432,0x00},{0x433,0x01},{0x434,0x04},{0x435,0x05},
{0x436,0x07},{0x437,0x08},{0x43c,0x04},{0x43d,0x05},{0x43e,0x07},{0x43f,0x08},{0x440,0x5d},
{0x441,0x01},{0x442,0x00},{0x444,0x10},{0x445,0x00},{0x446,0x00},{0x447,0x00},{0x448,0x00},
{0x449,0xf0},{0x44a,0x0f},{0x44b,0x3e},{0x44c,0x10},{0x44d,0x00},{0x44e,0x00},{0x44f,0x00},
{0x450,0x00},{0x451,0xf0},{0x452,0x0f},{0x453,0x00},{0x456,0x5e},{0x460,0x66},{0x461,0x66},
{0x4c8,0xff},{0x4c9,0x08},{0x4cc,0xff},{0x4cd,0xff},{0x4ce,0x01},{0x500,0x26},{0x501,0xa2},
{0x502,0x2f},{0x503,0x00},{0x504,0x28},{0x505,0xa3},{0x506,0x5e},{0x507,0x00},{0x508,0x2b},
{0x509,0xa4},{0x50a,0x5e},{0x50b,0x00},{0x50c,0x4f},{0x50d,0xa4},{0x50e,0x00},{0x50f,0x00},
{0x512,0x1c},{0x514,0x0a},{0x516,0x0a},{0x525,0x4f},{0x550,0x10},{0x551,0x10},{0x559,0x02},
{0x55c,0x50},{0x55d,0xff},{0x605,0x30},{0x608,0x0e},{0x609,0x2a},{0x620,0xff},{0x621,0xff},
{0x622,0xff},{0x623,0xff},{0x624,0xff},{0x625,0xff},{0x626,0xff},{0x627,0xff},{0x638,0x50},
{0x63c,0x0a},{0x63d,0x0a},{0x63e,0x0e},{0x63f,0x0e},{0x640,0x40},{0x642,0x40},{0x643,0x00},
{0x652,0xc8},{0x66e,0x05},{0x700,0x21},{0x701,0x43},{0x702,0x65},{0x703,0x87},{0x708,0x21},
{0x709,0x43},{0x70a,0x65},{0x70b,0x87},{0x765,0x18},{0x76e,0x04},{0xffff,0xff},
};

static const RegValue32 RTL8723B_PHY_1T_INIT_TABLE[] = {
{0x800,0x80040000},{0x804,0x00000003},{0x808,0x0000fc00},{0x80c,0x0000000a},{0x810,0x10001331},{0x814,0x020c3d10},{0x818,0x02200385},
{0x81c,0x00000000},{0x820,0x01000100},{0x824,0x00190204},{0x828,0x00000000},{0x82c,0x00000000},{0x830,0x00000000},{0x834,0x00000000},
{0x838,0x00000000},{0x83c,0x00000000},{0x840,0x00010000},{0x844,0x00000000},{0x848,0x00000000},{0x84c,0x00000000},{0x850,0x00000000},
{0x854,0x00000000},{0x858,0x569a11a9},{0x85c,0x01000014},{0x860,0x66f60110},{0x864,0x061f0649},{0x868,0x00000000},{0x86c,0x27272700},
{0x870,0x07000760},{0x874,0x25004000},{0x878,0x00000808},{0x87c,0x00000000},{0x880,0xb0000c1c},{0x884,0x00000001},{0x888,0x00000000},
{0x88c,0xccc000c0},{0x890,0x00000800},{0x894,0xfffffffe},{0x898,0x40302010},{0x89c,0x00706050},{0x900,0x00000000},{0x904,0x00000023},
{0x908,0x00000000},{0x90c,0x81121111},{0x910,0x00000002},{0x914,0x00000201},{0xa00,0x00d047c8},{0xa04,0x80ff800c},{0xa08,0x8c838300},
{0xa0c,0x2e7f120f},{0xa10,0x9500bb78},{0xa14,0x1114d028},{0xa18,0x00881117},{0xa1c,0x89140f00},{0xa20,0x1a1b0000},{0xa24,0x090e1317},
{0xa28,0x00000204},{0xa2c,0x00d30000},{0xa70,0x101fbf00},{0xa74,0x00000007},{0xa78,0x00000900},{0xa7c,0x225b0606},{0xa80,0x21806490},
{0xb2c,0x00000000},{0xc00,0x48071d40},{0xc04,0x03a05611},{0xc08,0x000000e4},{0xc0c,0x6c6c6c6c},{0xc10,0x08800000},{0xc14,0x40000100},
{0xc18,0x08800000},{0xc1c,0x40000100},{0xc20,0x00000000},{0xc24,0x00000000},{0xc28,0x00000000},{0xc2c,0x00000000},{0xc30,0x69e9ac44},
{0xc34,0x469652af},{0xc38,0x49795994},{0xc3c,0x0a97971c},{0xc40,0x1f7c403f},{0xc44,0x000100b7},{0xc48,0xec020107},{0xc4c,0x007f037f},
{0xc50,0x69553420},{0xc54,0x43bc0094},{0xc58,0x00013149},{0xc5c,0x00250492},{0xc60,0x00000000},{0xc64,0x7112848b},{0xc68,0x47c00bff},
{0xc6c,0x00000036},{0xc70,0x2c7f000d},{0xc74,0x020610db},{0xc78,0x0000001f},{0xc7c,0x00b91612},{0xc80,0x390000e4},{0xc84,0x20f60000},
{0xc88,0x40000100},{0xc8c,0x20200000},{0xc90,0x00020e1a},{0xc94,0x00000000},{0xc98,0x00020e1a},{0xc9c,0x00007f7f},{0xca0,0x00000000},
{0xca4,0x000300a0},{0xca8,0x00000000},{0xcac,0x00000000},{0xcb0,0x00000000},{0xcb4,0x00000000},{0xcb8,0x00000000},{0xcbc,0x28000000},
{0xcc0,0x00000000},{0xcc4,0x00000000},{0xcc8,0x00000000},{0xccc,0x00000000},{0xcd0,0x00000000},{0xcd4,0x00000000},{0xcd8,0x64b22427},
{0xcdc,0x00766932},{0xce0,0x00222222},{0xce4,0x00000000},{0xce8,0x37644302},{0xcec,0x2f97d40c},{0xd00,0x00000740},{0xd04,0x40020401},
{0xd08,0x0000907f},{0xd0c,0x20010201},{0xd10,0xa0633333},{0xd14,0x3333bc53},{0xd18,0x7a8f5b6f},{0xd2c,0xcc979975},{0xd30,0x00000000},
{0xd34,0x80608000},{0xd38,0x00000000},{0xd3c,0x00127353},{0xd40,0x00000000},{0xd44,0x00000000},{0xd48,0x00000000},{0xd4c,0x00000000},
{0xd50,0x6437140a},{0xd54,0x00000000},{0xd58,0x00000282},{0xd5c,0x30032064},{0xd60,0x4653de68},{0xd64,0x04518a3c},{0xd68,0x00002101},
{0xd6c,0x2a201c16},{0xd70,0x1812362e},{0xd74,0x322c2220},{0xd78,0x000e3c24},{0xe00,0x2d2d2d2d},{0xe04,0x2d2d2d2d},{0xe08,0x0390272d},
{0xe10,0x2d2d2d2d},{0xe14,0x2d2d2d2d},{0xe18,0x2d2d2d2d},{0xe1c,0x2d2d2d2d},{0xe28,0x00000000},{0xe30,0x1000dc1f},{0xe34,0x10008c1f},
{0xe38,0x02140102},{0xe3c,0x681604c2},{0xe40,0x01007c00},{0xe44,0x01004800},{0xe48,0xfb000000},{0xe4c,0x000028d1},{0xe50,0x1000dc1f},
{0xe54,0x10008c1f},{0xe58,0x02140102},{0xe5c,0x28160d05},{0xe60,0x00000008},{0xe68,0x001b2556},{0xe6c,0x00c00096},{0xe70,0x00c00096},
{0xe74,0x01000056},{0xe78,0x01000014},{0xe7c,0x01000056},{0xe80,0x01000014},{0xe84,0x00c00096},{0xe88,0x01000056},{0xe8c,0x00c00096},
{0xed0,0x00c00096},{0xed4,0x00c00096},{0xed8,0x00c00096},{0xedc,0x000000d6},{0xee0,0x000000d6},{0xeec,0x01c00016},{0xf14,0x00000003},
{0xf4c,0x00000000},{0xf00,0x00000300},{0x820,0x01000100},{0x800,0x83040000},{0xffff,0xffffffff},
};

static const RegValue32 RTL8723BU_AGC_TABLE[] = {
{0xc78,0xfd000001},{0xc78,0xfc010001},{0xc78,0xfb020001},{0xc78,0xfa030001},{0xc78,0xf9040001},{0xc78,0xf8050001},{0xc78,0xf7060001},
{0xc78,0xf6070001},{0xc78,0xf5080001},{0xc78,0xf4090001},{0xc78,0xf30a0001},{0xc78,0xf20b0001},{0xc78,0xf10c0001},{0xc78,0xf00d0001},
{0xc78,0xef0e0001},{0xc78,0xee0f0001},{0xc78,0xed100001},{0xc78,0xec110001},{0xc78,0xeb120001},{0xc78,0xea130001},{0xc78,0xe9140001},
{0xc78,0xe8150001},{0xc78,0xe7160001},{0xc78,0xe6170001},{0xc78,0xe5180001},{0xc78,0xe4190001},{0xc78,0xe31a0001},{0xc78,0xa51b0001},
{0xc78,0xa41c0001},{0xc78,0xa31d0001},{0xc78,0x671e0001},{0xc78,0x661f0001},{0xc78,0x65200001},{0xc78,0x64210001},{0xc78,0x63220001},
{0xc78,0x4a230001},{0xc78,0x49240001},{0xc78,0x48250001},{0xc78,0x47260001},{0xc78,0x46270001},{0xc78,0x45280001},{0xc78,0x44290001},
{0xc78,0x432a0001},{0xc78,0x422b0001},{0xc78,0x292c0001},{0xc78,0x282d0001},{0xc78,0x272e0001},{0xc78,0x262f0001},{0xc78,0x0a300001},
{0xc78,0x09310001},{0xc78,0x08320001},{0xc78,0x07330001},{0xc78,0x06340001},{0xc78,0x05350001},{0xc78,0x04360001},{0xc78,0x03370001},
{0xc78,0x02380001},{0xc78,0x01390001},{0xc78,0x013a0001},{0xc78,0x013b0001},{0xc78,0x013c0001},{0xc78,0x013d0001},{0xc78,0x013e0001},
{0xc78,0x013f0001},{0xc78,0xfc400001},{0xc78,0xfb410001},{0xc78,0xfa420001},{0xc78,0xf9430001},{0xc78,0xf8440001},{0xc78,0xf7450001},
{0xc78,0xf6460001},{0xc78,0xf5470001},{0xc78,0xf4480001},{0xc78,0xf3490001},{0xc78,0xf24a0001},{0xc78,0xf14b0001},{0xc78,0xf04c0001},
{0xc78,0xef4d0001},{0xc78,0xee4e0001},{0xc78,0xed4f0001},{0xc78,0xec500001},{0xc78,0xeb510001},{0xc78,0xea520001},{0xc78,0xe9530001},
{0xc78,0xe8540001},{0xc78,0xe7550001},{0xc78,0xe6560001},{0xc78,0xe5570001},{0xc78,0xe4580001},{0xc78,0xe3590001},{0xc78,0xa65a0001},
{0xc78,0xa55b0001},{0xc78,0xa45c0001},{0xc78,0xa35d0001},{0xc78,0x675e0001},{0xc78,0x665f0001},{0xc78,0x65600001},{0xc78,0x64610001},
{0xc78,0x63620001},{0xc78,0x62630001},{0xc78,0x61640001},{0xc78,0x48650001},{0xc78,0x47660001},{0xc78,0x46670001},{0xc78,0x45680001},
{0xc78,0x44690001},{0xc78,0x436a0001},{0xc78,0x426b0001},{0xc78,0x286c0001},{0xc78,0x276d0001},{0xc78,0x266e0001},{0xc78,0x256f0001},
{0xc78,0x24700001},{0xc78,0x09710001},{0xc78,0x08720001},{0xc78,0x07730001},{0xc78,0x06740001},{0xc78,0x05750001},{0xc78,0x04760001},
{0xc78,0x03770001},{0xc78,0x02780001},{0xc78,0x01790001},{0xc78,0x017a0001},{0xc78,0x017b0001},{0xc78,0x017c0001},{0xc78,0x017d0001},
{0xc78,0x017e0001},{0xc78,0x017f0001},{0xc50,0x69553422},{0xc50,0x69553420},{0x824,0x00390204},{0xffff,0xffffffff},
};

static const RfValue RTL8723BU_RADIOA_1T_INIT_TABLE[] = {
{0x00,0x00010000},{0xb0,0x000dffe0},{0xfe,0x00000000},{0xfe,0x00000000},{0xfe,0x00000000},{0xb1,0x00000018},{0xfe,0x00000000},
{0xfe,0x00000000},{0xfe,0x00000000},{0xb2,0x00084c00},{0xb5,0x0000d2cc},{0xb6,0x000925aa},{0xb7,0x00000010},{0xb8,0x0000907f},
{0x5c,0x00000002},{0x7c,0x00000002},{0x7e,0x00000005},{0x8b,0x0006fc00},{0xb0,0x000ff9f0},{0x1c,0x000739d2},{0x1e,0x00000000},
{0xdf,0x00000780},{0x50,0x00067435},{0x51,0x0006b04e},{0x52,0x000007d2},{0x53,0x00000000},{0x54,0x00050400},{0x55,0x0004026e},
{0xdd,0x0000004c},{0x70,0x00067435},{0x71,0x0006b04e},{0x72,0x000007d2},{0x73,0x00000000},{0x74,0x00050400},{0x75,0x0004026e},
{0xef,0x00000100},{0x34,0x0000add7},{0x35,0x00005c00},{0x34,0x00009dd4},{0x35,0x00005000},{0x34,0x00008dd1},{0x35,0x00004400},
{0x34,0x00007dce},{0x35,0x00003800},{0x34,0x00006cd1},{0x35,0x00004400},{0x34,0x00005cce},{0x35,0x00003800},{0x34,0x000048ce},
{0x35,0x00004400},{0x34,0x000034ce},{0x35,0x00003800},{0x34,0x00002451},{0x35,0x00004400},{0x34,0x0000144e},{0x35,0x00003800},
{0x34,0x00000051},{0x35,0x00004400},{0xef,0x00000000},{0xef,0x00000100},{0xed,0x00000010},{0x44,0x0000add7},{0x44,0x00009dd4},
{0x44,0x00008dd1},{0x44,0x00007dce},{0x44,0x00006cc1},{0x44,0x00005cce},{0x44,0x000044d1},{0x44,0x000034ce},{0x44,0x00002451},
{0x44,0x0000144e},{0x44,0x00000051},{0xef,0x00000000},{0xed,0x00000000},{0x7f,0x00020080},{0xef,0x00002000},{0x3b,0x000380ef},
{0x3b,0x000302fe},{0x3b,0x00028ce6},{0x3b,0x000200bc},{0x3b,0x000188a5},{0x3b,0x00010fbc},{0x3b,0x00008f71},{0x3b,0x00000900},
{0xef,0x00000000},{0xed,0x00000001},{0x40,0x000380ef},{0x40,0x000302fe},{0x40,0x00028ce6},{0x40,0x000200bc},{0x40,0x000188a5},
{0x40,0x00010fbc},{0x40,0x00008f71},{0x40,0x00000900},{0xed,0x00000000},{0x82,0x00080000},{0x83,0x00008000},{0x84,0x00048d80},
{0x85,0x00068000},{0xa2,0x00080000},{0xa3,0x00008000},{0xa4,0x00048d80},{0xa5,0x00068000},{0xed,0x00000002},{0xef,0x00000002},
{0x56,0x00000032},{0x76,0x00000032},{0x01,0x00000780},{0xff,0xffffffff},
};

static constexpr size_t TX_DESC_SIZE = 40;
static constexpr size_t RX_DESC_SIZE = 24;
static constexpr uint16_t EFUSE_ID = 0x8129;
static constexpr size_t EFUSE_TX_POWER_B = 0x3a;
static constexpr size_t EFUSE_XTAL_K = 0xb9;
static constexpr size_t EFUSE_MAC = 0x107;
static constexpr size_t CCK_GROUPS = 6;
static constexpr size_t HT40_GROUPS = 5;
static constexpr uint8_t MACID_ROLE_AP = 2;
static constexpr uint8_t H2C_B_TYPE_TDMA = 0x60;
static constexpr uint8_t H2C_BT_INFO = 0x61;
static constexpr uint8_t H2C_BT_IGNORE_WLANACT = 0x63;
static constexpr uint8_t H2C_ANT_SEL_RSV = 0x65;
static constexpr uint8_t H2C_BT_MP_OPER = 0x67;
static constexpr uint8_t H2C_BT_GRANT = 0x6e;
static constexpr uint8_t BT_MP_OP_WRITE_REG_VALUE = 0x0d;

static int8_t sign4(uint8_t value) {
  value &= 0x0f;
  return static_cast<int8_t>(value >= 8 ? static_cast<int>(value) - 16 : value);
}

class Rtl8723bu final : public RtlChip {
 public:
  Rtl8723bu(ChipBus *bus, uint8_t out_endpoints) : RtlChip(bus, out_endpoints) {
    this->mac_table_ = RTL8723B_MAC_INIT_TABLE;
    this->total_page_num_ = 0xf7;
    this->page_num_hi_ = 0x0c;
    this->page_num_lo_ = 0x02;
    this->page_num_norm_ = 0x02;
    this->trxff_boundary_ = 0x3f7f;
    this->write_block_size_ = 254;
    this->adda_1t_init_ = 0x01c00014;
    this->adda_1t_path_on_ = 0x01c00014;
    this->adda_2t_path_on_a_ = 0x01c00014;
    this->adda_2t_path_on_b_ = 0x01c00014;
    this->pbp_rx_ = B_PBP_PAGE_SIZE_256;
    this->pbp_tx_ = B_PBP_PAGE_SIZE_256;
    this->ampdu_max_time_ = 0x5e;
    this->ustime_tsf_edca_ = 0x50;
    this->max_aggr_num_ = 0x0c14;
    this->has_s0s1_ = true;
    this->has_tx_report_ = true;
    this->gen2_thermal_meter_ = true;
    this->needs_full_init_ = true;
    this->init_reg_hmtfr_ = true;
    this->has_init_burst_ = true;
    this->is_multi_func_ = true;
  }

  const char *firmware_name() const override { return "rtl8723bu_nic.bin"; }
  const char *name() const override { return "RTL8723BU"; }
  size_t tx_desc_size() const override { return TX_DESC_SIZE; }
  size_t rx_desc_size() const override { return RX_DESC_SIZE; }
  void fill_tx_desc(uint8_t *desc, const TxFrameInfo &info) override { this->fill_tx_desc_v2_(desc, info); }
  size_t parse_rx_desc(const uint8_t *buffer, size_t length, RxFrame &frame) override {
    return this->parse_rx_desc24_(buffer, length, frame);
  }

 protected:
  bool identify_chip_() override;
  bool parse_efuse_(const uint8_t *map) override;
  bool power_on_() override;
  void init_phy_bb_chip_() override;
  bool init_phy_rf_chip_() override;
  void phy_iq_calibrate_() override;
  void enable_rf_() override;
  void set_tx_power_(uint8_t channel, bool ht40) override;
  void usb_quirks_() override;
  void reset_8051_() override;
  void phy_init_antenna_selection_() override { this->phy_init_antenna_selection_common_(); }
  void init_aggregation_() override;
  void init_statistics_() override;
  void report_connect_(bool connect) override { this->gen2_report_connect_(0, MACID_ROLE_AP, connect); }
  void report_rssi_(uint8_t rssi) override { this->gen2_report_rssi_(0, rssi, 4); }
  int8_t cck_rssi_(uint8_t report) override;

 private:
  void write_btreg_(uint8_t reg, uint8_t data);
  void set_ps_tdma_(uint8_t arg1, uint8_t arg2, uint8_t arg3, uint8_t arg4, uint8_t arg5);
  void leave_iqk_();
  void enter_iqk_();
  bool emu_to_active_();
  int iqk_path_a_();
  int rx_iqk_path_a_();
  void iqcalibrate_(int result[][8], int t);

  uint8_t cck_b_[CCK_GROUPS]{};
  uint8_t ht40_b_[HT40_GROUPS]{};
  int8_t ofdm_diff_b_{0};
  int8_t ht20_diff_b_{0};
};

bool Rtl8723bu::identify_chip_() {
  const uint32_t sys_cfg = this->read32(R_SYS_CFG);
  this->chip_cut_ = static_cast<uint8_t>((sys_cfg & B_SYS_CFG_CHIP_VERSION_MASK) >> 12);
  if (sys_cfg & B_SYS_CFG_TRP_VAUX_EN) {
    ESP_LOGE(TAG, "Unsupported test chip");
    return false;
  }

  this->rtl_chip_ = RtlId::R8723B;
  this->rf_paths_ = 1;
  this->rx_paths_ = 1;
  this->tx_paths_ = 1;

  uint32_t val32 = this->read32(R_MULTI_FUNC_CTRL);
  this->has_bluetooth_ = (val32 & B_MULTI_BT_FUNC_EN) != 0;

  val32 = this->read32(R_GPIO_OUTSTS);
  this->rom_rev_ = static_cast<uint8_t>((val32 & B_GPIO_RF_RL_ID) >> 28);

  this->config_endpoints_sie_();
  if (this->ep_tx_count_ == 0)
    return this->config_endpoints_no_sie_() && !this->failed_;
  return !this->failed_;
}

void Rtl8723bu::write_btreg_(uint8_t reg, uint8_t data) {
  uint8_t h2c[5]{};
  h2c[0] = H2C_BT_MP_OPER;
  h2c[1] = 0;
  h2c[2] = BT_MP_OP_WRITE_REG_VALUE;
  h2c[3] = data;
  this->gen2_h2c_(h2c, sizeof(h2c));

  std::memset(h2c, 0, sizeof(h2c));
  h2c[0] = H2C_BT_MP_OPER;
  h2c[1] = 1u << 4;
  h2c[2] = BT_MP_OP_WRITE_REG_VALUE;
  h2c[4] = reg;
  this->gen2_h2c_(h2c, sizeof(h2c));
}

void Rtl8723bu::set_ps_tdma_(uint8_t arg1, uint8_t arg2, uint8_t arg3, uint8_t arg4, uint8_t arg5) {
  const uint8_t h2c[6] = {H2C_B_TYPE_TDMA, arg1, arg2, arg3, arg4, arg5};
  this->gen2_h2c_(h2c, sizeof(h2c));
}

void Rtl8723bu::reset_8051_() {
  uint8_t val8 = this->read8(R_RSV_CTRL);
  val8 &= static_cast<uint8_t>(~(1u << 1));
  this->write8(R_RSV_CTRL, val8);

  val8 = this->read8(R_RSV_CTRL + 1);
  val8 &= static_cast<uint8_t>(~(1u << 0));
  this->write8(R_RSV_CTRL + 1, val8);

  uint16_t sys_func = this->read16(R_SYS_FUNC);
  sys_func &= static_cast<uint16_t>(~B_SYS_FUNC_CPU_ENABLE);
  this->write16(R_SYS_FUNC, sys_func);

  val8 = this->read8(R_RSV_CTRL);
  val8 &= static_cast<uint8_t>(~(1u << 1));
  this->write8(R_RSV_CTRL, val8);

  val8 = this->read8(R_RSV_CTRL + 1);
  val8 |= (1u << 0);
  this->write8(R_RSV_CTRL + 1, val8);

  sys_func |= B_SYS_FUNC_CPU_ENABLE;
  this->write16(R_SYS_FUNC, sys_func);
}

void Rtl8723bu::set_tx_power_(uint8_t channel, bool ht40) {
  int group;
  if (channel < 3) {
    group = 0;
  } else if (channel < 6) {
    group = 1;
  } else if (channel < 9) {
    group = 2;
  } else if (channel < 12) {
    group = 3;
  } else {
    group = 4;
  }

  const uint32_t cck = this->cck_b_[group];
  uint32_t val32 = this->read32(R_TX_AGC_A_CCK1_MCS32);
  val32 &= 0xffff00ff;
  val32 |= (cck << 8);
  this->write32(R_TX_AGC_A_CCK1_MCS32, val32);

  val32 = this->read32(R_TX_AGC_B_CCK11_A_CCK2_11);
  val32 &= 0xff;
  val32 |= ((cck << 8) | (cck << 16) | (cck << 24));
  this->write32(R_TX_AGC_B_CCK11_A_CCK2_11, val32);

  const uint32_t ofdmbase = static_cast<uint8_t>(this->ht40_b_[group] + this->ofdm_diff_b_);
  const uint32_t ofdm = ofdmbase | ofdmbase << 8 | ofdmbase << 16 | ofdmbase << 24;
  this->write32(R_TX_AGC_A_RATE18_06, ofdm);
  this->write32(R_TX_AGC_A_RATE54_24, ofdm);

  const uint32_t mcsbase = static_cast<uint8_t>(this->ht40_b_[group] + (ht40 ? 0 : this->ht20_diff_b_));
  const uint32_t mcs = mcsbase | mcsbase << 8 | mcsbase << 16 | mcsbase << 24;
  this->write32(R_TX_AGC_A_MCS03_MCS00, mcs);
  this->write32(R_TX_AGC_A_MCS07_MCS04, mcs);
}

bool Rtl8723bu::parse_efuse_(const uint8_t *map) {
  if (static_cast<uint16_t>(map[0] | (map[1] << 8)) != EFUSE_ID)
    return false;
  std::memcpy(this->mac_, map + EFUSE_MAC, sizeof(this->mac_));
  std::memcpy(this->cck_b_, map + EFUSE_TX_POWER_B, sizeof(this->cck_b_));
  std::memcpy(this->ht40_b_, map + EFUSE_TX_POWER_B + CCK_GROUPS, sizeof(this->ht40_b_));
  const uint8_t diff = map[EFUSE_TX_POWER_B + CCK_GROUPS + HT40_GROUPS];
  this->ofdm_diff_b_ = sign4(diff);
  this->ht20_diff_b_ = sign4(diff >> 4);
  this->default_crystal_cap_ = map[EFUSE_XTAL_K] & 0x3f;
  return true;
}

void Rtl8723bu::init_phy_bb_chip_() {
  uint16_t val16 = this->read16(R_SYS_FUNC);
  val16 |= B_SYS_FUNC_BB_GLB_RSTN | B_SYS_FUNC_BBRSTB | B_SYS_FUNC_DIO_RF;
  this->write16(R_SYS_FUNC, val16);

  this->write32(R_S0S1_PATH_SWITCH, 0x00);

  this->write8(R_RF_CTRL, B_RF_ENABLE | B_RF_RSTB | B_RF_SDMRSTB);

  this->write8(R_SYS_FUNC, 0xe3);
  this->write8(R_AFE_XTAL_CTRL + 1, 0x80);
  this->init_phy_regs_(RTL8723B_PHY_1T_INIT_TABLE);
  this->init_phy_regs_(RTL8723BU_AGC_TABLE);
}

bool Rtl8723bu::init_phy_rf_chip_() {
  const bool ok = this->init_phy_rf_(RTL8723BU_RADIOA_1T_INIT_TABLE, RfPath::A);
  this->write_rfreg(RfPath::A, 0xb0, 0xdfbe0);
  this->write_rfreg(RfPath::A, B_RF6052_REG_MODE_AG, 0x8c01);
  this->delay_ms(200);
  this->write_rfreg(RfPath::A, 0xb0, 0xdffe0);
  return ok;
}

void Rtl8723bu::leave_iqk_() {
  uint32_t val32 = this->read32(R_FPGA0_IQK);
  val32 &= 0x000000ff;
  this->write32(R_FPGA0_IQK, val32);
}

void Rtl8723bu::enter_iqk_() {
  uint32_t val32 = this->read32(R_FPGA0_IQK);
  val32 &= 0x000000ff;
  val32 |= 0x80800000;
  this->write32(R_FPGA0_IQK, val32);
}

int Rtl8723bu::iqk_path_a_() {
  int result = 0;
  const uint32_t path_sel = this->read32(R_S0S1_PATH_SWITCH);

  this->leave_iqk_();

  uint32_t val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_WE_LUT);
  val32 |= 0x80000;
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, val32);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x20000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0003f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0xc7f87);

  this->write32(R_TX_IQK, 0x01007c00);
  this->write32(R_RX_IQK, 0x01004800);

  this->write32(R_TX_IQK_TONE_A, 0x18008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x38008c1c);
  this->write32(R_TX_IQK_TONE_B, 0x38008c1c);
  this->write32(R_RX_IQK_TONE_B, 0x38008c1c);

  this->write32(R_TX_IQK_PI_A, 0x821403ea);
  this->write32(R_RX_IQK_PI_A, 0x28110000);
  this->write32(R_TX_IQK_PI_B, 0x82110000);
  this->write32(R_RX_IQK_PI_B, 0x28110000);

  this->write32(R_IQK_AGC_RSP, 0x00462911);

  this->enter_iqk_();

  this->write32(R_S0S1_PATH_SWITCH, 0x00000280);
  this->write32(R_BT_CONTROL_8723BU, 0x00000800);

  this->write32(R_IQK_AGC_PTS, 0xf9000000);
  this->write32(R_IQK_AGC_PTS, 0xf8000000);

  this->delay_ms(1);

  this->write32(R_S0S1_PATH_SWITCH, path_sel);

  this->leave_iqk_();

  const uint32_t reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_e94 = this->read32(R_TX_POWER_BEFORE_IQK_A);
  const uint32_t reg_e9c = this->read32(R_TX_POWER_AFTER_IQK_A);

  val32 = (reg_e9c >> 16) & 0x3ff;
  if (val32 & 0x200)
    val32 = 0x400 - val32;

  if (!(reg_eac & (1u << 28)) && ((reg_e94 & 0x03ff0000) != 0x01420000) && ((reg_e9c & 0x03ff0000) != 0x00420000) &&
      ((reg_e94 & 0x03ff0000) < 0x01100000) && ((reg_e94 & 0x03ff0000) > 0x00f00000) && val32 < 0xf)
    result |= 0x01;

  return result;
}

int Rtl8723bu::rx_iqk_path_a_() {
  int result = 0;
  const uint32_t path_sel = this->read32(R_S0S1_PATH_SWITCH);

  this->leave_iqk_();

  uint32_t val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_WE_LUT);
  val32 |= 0x80000;
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, val32);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0001f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0xf7fb7);

  this->write32(R_TX_IQK, 0x01007c00);
  this->write32(R_RX_IQK, 0x01004800);

  this->write32(R_TX_IQK_TONE_A, 0x18008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x38008c1c);
  this->write32(R_TX_IQK_TONE_B, 0x38008c1c);
  this->write32(R_RX_IQK_TONE_B, 0x38008c1c);

  this->write32(R_TX_IQK_PI_A, 0x82160ff0);
  this->write32(R_RX_IQK_PI_A, 0x28110000);
  this->write32(R_TX_IQK_PI_B, 0x82110000);
  this->write32(R_RX_IQK_PI_B, 0x28110000);

  this->write32(R_IQK_AGC_RSP, 0x0046a911);

  this->enter_iqk_();

  this->write32(R_S0S1_PATH_SWITCH, 0x00000280);
  this->write32(R_BT_CONTROL_8723BU, 0x00000800);

  this->write32(R_IQK_AGC_PTS, 0xf9000000);
  this->write32(R_IQK_AGC_PTS, 0xf8000000);

  this->delay_ms(1);

  this->write32(R_S0S1_PATH_SWITCH, path_sel);

  this->leave_iqk_();

  uint32_t reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_e94 = this->read32(R_TX_POWER_BEFORE_IQK_A);
  const uint32_t reg_e9c = this->read32(R_TX_POWER_AFTER_IQK_A);

  val32 = (reg_e9c >> 16) & 0x3ff;
  if (val32 & 0x200)
    val32 = 0x400 - val32;

  if (!(!(reg_eac & (1u << 28)) && ((reg_e94 & 0x03ff0000) != 0x01420000) && ((reg_e9c & 0x03ff0000) != 0x00420000) &&
        ((reg_e94 & 0x03ff0000) < 0x01100000) && ((reg_e94 & 0x03ff0000) > 0x00f00000) && val32 < 0xf))
    return result;
  result |= 0x01;

  val32 = 0x80007c00 | (reg_e94 & 0x3ff0000) | ((reg_e9c & 0x3ff0000) >> 16);
  this->write32(R_TX_IQK, val32);

  this->leave_iqk_();
  val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_WE_LUT);
  val32 |= 0x80000;
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, val32);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0001f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0xf7d77);

  this->write_rfreg(RfPath::A, B_RF6052_REG_GAIN_CCA, 0xf80);
  this->write_rfreg(RfPath::A, B_RF6052_REG_UNKNOWN_55, 0x4021f);

  this->write32(R_RX_IQK, 0x01004800);

  this->write32(R_TX_IQK_TONE_A, 0x38008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x18008c1c);
  this->write32(R_TX_IQK_TONE_B, 0x38008c1c);
  this->write32(R_RX_IQK_TONE_B, 0x38008c1c);

  this->write32(R_TX_IQK_PI_A, 0x82110000);
  this->write32(R_RX_IQK_PI_A, 0x2816001f);
  this->write32(R_TX_IQK_PI_B, 0x82110000);
  this->write32(R_RX_IQK_PI_B, 0x28110000);

  this->write32(R_IQK_AGC_RSP, 0x0046a8d1);

  this->enter_iqk_();

  this->write32(R_S0S1_PATH_SWITCH, 0x00000280);
  this->write32(R_BT_CONTROL_8723BU, 0x00000800);

  this->write32(R_IQK_AGC_PTS, 0xf9000000);
  this->write32(R_IQK_AGC_PTS, 0xf8000000);

  this->delay_ms(1);

  this->write32(R_S0S1_PATH_SWITCH, path_sel);

  this->leave_iqk_();

  reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_ea4 = this->read32(R_RX_POWER_BEFORE_IQK_A_2);

  this->write_rfreg(RfPath::A, B_RF6052_REG_GAIN_CCA, 0x780);

  val32 = (reg_eac >> 16) & 0x3ff;
  if (val32 & 0x200)
    val32 = 0x400 - val32;

  if (!(reg_eac & (1u << 27)) && ((reg_ea4 & 0x03ff0000) != 0x01320000) && ((reg_eac & 0x03ff0000) != 0x00360000) &&
      ((reg_ea4 & 0x03ff0000) < 0x01100000) && ((reg_ea4 & 0x03ff0000) > 0x00f00000) && val32 < 0xf)
    result |= 0x02;

  return result;
}

void Rtl8723bu::iqcalibrate_(int result[][8], int t) {
  static const uint16_t ADDA[16] = {R_FPGA0_XCD_SWITCH_CTRL, R_BLUETOOTH, R_RX_WAIT_CCA, R_TX_CCK_RFON,
                                    R_TX_CCK_BBON, R_TX_OFDM_RFON, R_TX_OFDM_BBON, R_TX_TO_RX,
                                    R_TX_TO_TX, R_RX_CCK, R_RX_OFDM, R_RX_WAIT_RIFS,
                                    R_RX_TO_RX, R_STANDBY, R_SLEEP, R_PMPD_ANAEN};
  static const uint16_t MAC[4] = {R_TXPAUSE, R_BEACON_CTRL, R_BEACON_CTRL_1, R_GPIO_MUXCFG};
  static const uint16_t BB[9] = {R_OFDM0_TRX_PATH_ENABLE, R_OFDM0_TR_MUX_PAR, R_FPGA0_XCD_RF_SW_CTRL,
                                 R_CONFIG_ANT_A, R_CONFIG_ANT_B, R_FPGA0_XAB_RF_SW_CTRL,
                                 R_FPGA0_XA_RF_INT_OE, R_FPGA0_XB_RF_INT_OE, R_FPGA0_RF_MODE};
  const int retry = 2;
  const uint8_t xa_agc = static_cast<uint8_t>(this->read32(R_OFDM0_XA_AGC_CORE1) & 0xff);

  if (t == 0) {
    this->save_regs_(ADDA, this->adda_backup_, 16);
    this->save_mac_regs_(MAC, this->mac_backup_);
    this->save_regs_(BB, this->bb_backup_, 9);
  }

  this->path_adda_on_(ADDA, true);

  this->mac_calibration_(MAC, this->mac_backup_);

  uint32_t val32 = this->read32(R_CCK0_AFE_SETTING);
  val32 |= 0x0f000000;
  this->write32(R_CCK0_AFE_SETTING, val32);

  this->write32(R_OFDM0_TRX_PATH_ENABLE, 0x03a05600);
  this->write32(R_OFDM0_TR_MUX_PAR, 0x000800e4);
  this->write32(R_FPGA0_XCD_RF_SW_CTRL, 0x22204000);

  this->leave_iqk_();

  val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_WE_LUT);
  val32 |= 0x80000;
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, val32);

  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0001f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0xf7fb7);

  val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_UNKNOWN_ED);
  val32 |= 0x20;
  this->write_rfreg(RfPath::A, B_RF6052_REG_UNKNOWN_ED, val32);

  this->write_rfreg(RfPath::A, B_RF6052_REG_UNKNOWN_43, 0x60fbd);

  for (int i = 0; i < retry; i++) {
    if (this->iqk_path_a_() == 0x01) {
      this->leave_iqk_();
      val32 = this->read32(R_TX_POWER_BEFORE_IQK_A);
      result[t][0] = (val32 >> 16) & 0x3ff;
      val32 = this->read32(R_TX_POWER_AFTER_IQK_A);
      result[t][1] = (val32 >> 16) & 0x3ff;
      break;
    }
  }

  for (int i = 0; i < retry; i++) {
    if (this->rx_iqk_path_a_() == 0x03) {
      val32 = this->read32(R_RX_POWER_BEFORE_IQK_A_2);
      result[t][2] = (val32 >> 16) & 0x3ff;
      val32 = this->read32(R_RX_POWER_AFTER_IQK_A_2);
      result[t][3] = (val32 >> 16) & 0x3ff;
      break;
    }
  }

  this->leave_iqk_();

  if (t == 0)
    return;

  this->restore_regs_(ADDA, this->adda_backup_, 16);
  this->restore_mac_regs_(MAC, this->mac_backup_);
  this->restore_regs_(BB, this->bb_backup_, 9);

  val32 = this->read32(R_OFDM0_XA_AGC_CORE1);
  val32 &= 0xffffff00;
  this->write32(R_OFDM0_XA_AGC_CORE1, val32 | 0x50);
  this->write32(R_OFDM0_XA_AGC_CORE1, val32 | xa_agc);

  this->write32(R_TX_IQK_TONE_A, 0x01008c00);
  this->write32(R_RX_IQK_TONE_A, 0x01008c00);
}

void Rtl8723bu::phy_iq_calibrate_() {
  int result[4][8];
  std::memset(result, 0, sizeof(result));
  int candidate = -1;

  this->prepare_calibrate_(1);

  const uint32_t bt_control = this->read32(R_BT_CONTROL_8723BU);

  for (int i = 0; i < 3; i++) {
    this->iqcalibrate_(result, i);

    if (i == 1 && this->gen2_simularity_compare_(result, 0, 1)) {
      candidate = 0;
      break;
    }

    if (i == 2) {
      if (this->gen2_simularity_compare_(result, 0, 2)) {
        candidate = 0;
        break;
      }
      if (this->gen2_simularity_compare_(result, 1, 2)) {
        candidate = 1;
      } else {
        int reg_tmp = 0;
        for (int j = 0; j < 8; j++)
          reg_tmp += result[3][j];
        candidate = reg_tmp != 0 ? 3 : -1;
      }
    }
  }

  if (candidate >= 0 && result[candidate][0] != 0)
    this->fill_iqk_matrix_a_(true, result, candidate, result[candidate][2] == 0);

  this->write32(R_BT_CONTROL_8723BU, bt_control);

  uint32_t val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_WE_LUT);
  val32 |= 0x80000;
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, val32);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x18000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0001f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0xe6177);
  val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_UNKNOWN_ED);
  val32 |= 0x20;
  this->write_rfreg(RfPath::A, B_RF6052_REG_UNKNOWN_ED, val32);
  this->write_rfreg(RfPath::A, 0x43, 0x300bd);

  this->prepare_calibrate_(0);
}

bool Rtl8723bu::emu_to_active_() {
  uint8_t val8 = this->read8(R_LDOA15_CTRL);
  val8 |= B_LDOA15_ENABLE;
  this->write8(R_LDOA15_CTRL, val8);

  val8 = this->read8(0x0067);
  val8 &= static_cast<uint8_t>(~(1u << 4));
  this->write8(0x0067, val8);

  this->delay_ms(1);

  val8 = this->read8(R_SYS_ISO_CTRL);
  val8 &= static_cast<uint8_t>(~B_SYS_ISO_ANALOG_IPS);
  this->write8(R_SYS_ISO_CTRL, val8);

  uint32_t val32 = this->read8(R_APS_FSMCO);
  val32 &= ~B_APS_FSMCO_SW_LPS;
  this->write32(R_APS_FSMCO, val32);

  int count;
  for (count = 500; count > 0 && !this->failed_; count--) {
    if (this->read32(R_APS_FSMCO) & (1u << 17))
      break;
    this->delay_us(10);
  }
  if (count == 0 || this->failed_)
    return false;

  val32 = this->read32(R_APS_FSMCO);
  val32 |= B_APS_FSMCO_WLON_RESET;
  this->write32(R_APS_FSMCO, val32);

  val32 = this->read32(R_APS_FSMCO);
  val32 &= ~B_APS_FSMCO_HW_POWERDOWN;
  this->write32(R_APS_FSMCO, val32);

  val32 = this->read32(R_APS_FSMCO);
  val32 &= ~(B_APS_FSMCO_HW_SUSPEND | B_APS_FSMCO_PCIE);
  this->write32(R_APS_FSMCO, val32);

  val32 = this->read32(R_APS_FSMCO);
  val32 |= B_APS_FSMCO_MAC_ENABLE;
  this->write32(R_APS_FSMCO, val32);

  bool cleared = false;
  for (count = 500; count > 0 && !this->failed_; count--) {
    if ((this->read32(R_APS_FSMCO) & B_APS_FSMCO_MAC_ENABLE) == 0) {
      cleared = true;
      break;
    }
    this->delay_us(10);
  }
  if (!cleared)
    return false;

  val8 = this->read8(R_AFE_MISC);
  val8 |= B_AFE_MISC_WL_XTAL_CTRL;
  this->write8(R_AFE_MISC, val8);

  val8 = this->read8(R_GPIO_INTM + 1);
  val8 |= (1u << 1);
  this->write8(R_GPIO_INTM + 1, val8);

  val8 = this->read8(R_GPIO_IO_SEL_2 + 1);
  val8 |= (1u << 1);
  this->write8(R_GPIO_IO_SEL_2 + 1, val8);

  val8 = this->read8(R_GPIO_IO_SEL_2);
  val8 &= static_cast<uint8_t>(~(1u << 1));
  this->write8(R_GPIO_IO_SEL_2, val8);

  val8 = this->read8(R_HSIMR);
  val8 |= (1u << 0);
  this->write8(R_HSIMR, val8);

  val8 = this->read8(R_HSIMR + 2);
  val8 |= (1u << 1);
  this->write8(R_HSIMR + 2, val8);

  val8 = this->read8(R_MULTI_FUNC_CTRL);
  val8 |= B_MULTI_WIFI_HW_ROF_EN;
  this->write8(R_MULTI_FUNC_CTRL, val8);

  val8 = this->read8(R_MULTI_FUNC_CTRL + 1);
  val8 |= (1u << 6);
  this->write8(R_MULTI_FUNC_CTRL + 1, val8);

  return !this->failed_;
}

bool Rtl8723bu::power_on_() {
  this->disabled_to_emu_common_();

  if (!this->emu_to_active_())
    return false;

  uint16_t val16 = this->read16(R_CR);
  val16 |= (B_CR_HCI_TXDMA_ENABLE | B_CR_HCI_RXDMA_ENABLE | B_CR_TXDMA_ENABLE | B_CR_RXDMA_ENABLE |
            B_CR_PROTOCOL_ENABLE | B_CR_SCHEDULE_ENABLE | B_CR_MAC_TX_ENABLE | B_CR_MAC_RX_ENABLE |
            B_CR_SECURITY_ENABLE | B_CR_CALTIMER_ENABLE);
  this->write16(R_CR, val16);

  this->write8(R_PAD_CTRL1 + 3, 0x20);

  val16 = this->read16(R_SYS_FUNC);
  val16 |= B_SYS_FUNC_BBRSTB | B_SYS_FUNC_BB_GLB_RSTN;
  this->write16(R_SYS_FUNC, val16);

  this->write8(R_BT_CONTROL_8723BU + 1, 0x18);
  this->write8(R_WLAN_ACT_CONTROL_8723B, 0x04);
  this->write32(R_S0S1_PATH_SWITCH, 0x00);
  this->write8(0xfe08, 0x01);

  val16 = this->read16(R_PWR_DATA);
  val16 |= B_PWR_DATA_EEPRPAD_RFE_CTRL_EN;
  this->write16(R_PWR_DATA, val16);

  uint32_t val32 = this->read32(R_LEDCFG0);
  val32 |= B_LEDCFG0_DPDT_SELECT;
  this->write32(R_LEDCFG0, val32);

  uint8_t val8 = this->read8(R_PAD_CTRL1);
  val8 &= static_cast<uint8_t>(~B_PAD_CTRL1_SW_DPDT_SEL_DATA);
  this->write8(R_PAD_CTRL1, val8);

  return !this->failed_;
}

void Rtl8723bu::enable_rf_() {
  uint32_t val32 = this->read32(R_RX_WAIT_CCA);
  val32 |= ((1u << 22) | (1u << 23));
  this->write32(R_RX_WAIT_CCA, val32);

  this->write8(0x0790, 0x05);
  this->write8(0x0778, 0x01);

  uint8_t val8 = this->read8(R_GPIO_MUXCFG);
  val8 |= (1u << 5);
  this->write8(R_GPIO_MUXCFG, val8);

  this->write_rfreg(RfPath::A, B_RF6052_REG_IQADJ_G1, 0x780);

  this->write_btreg_(0x3c, 0x15);

  const uint8_t bt_grant[2] = {H2C_BT_GRANT, 0};
  this->gen2_h2c_(bt_grant, sizeof(bt_grant));

  this->write8(R_WLAN_ACT_CONTROL_8723B, 0x0c);

  val8 = this->read8(0x0067);
  val8 |= (1u << 5);
  this->write8(0x0067, val8);

  val32 = this->read32(R_PWR_DATA);
  val32 |= B_PWR_DATA_EEPRPAD_RFE_CTRL_EN;
  this->write32(R_PWR_DATA, val32);

  this->write8(0x0974, 0xff);

  val32 = this->read32(R_RFE_BUFFER);
  val32 |= ((1u << 0) | (1u << 1));
  this->write32(R_RFE_BUFFER, val32);

  this->write8(R_RFE_CTRL_ANTA_SRC, 0x77);

  val32 = this->read32(R_LEDCFG0);
  val32 &= ~(1u << 24);
  val32 |= (1u << 23);
  this->write32(R_LEDCFG0, val32);

  val8 = this->read8(R_PAD_CTRL1);
  val8 &= static_cast<uint8_t>(~(1u << 0));
  this->write8(R_PAD_CTRL1, val8);

  const uint8_t ant_sel[3] = {H2C_ANT_SEL_RSV, 1, 0};
  this->gen2_h2c_(ant_sel, sizeof(ant_sel));

  this->write32(R_S0S1_PATH_SWITCH, 0x80);

  this->set_ps_tdma_(0x08, 0x00, 0x00, 0x00, 0x00);

  this->write32(R_BT_COEX_TABLE1, 0x55555555);
  this->write32(R_BT_COEX_TABLE2, 0x55555555);
  this->write32(R_BT_COEX_TABLE3, 0x00ffffff);
  this->write8(R_BT_COEX_TABLE4, 0x03);

  const uint8_t bt_info[2] = {H2C_BT_INFO, 1u << 0};
  this->gen2_h2c_(bt_info, sizeof(bt_info));

  const uint8_t ignore_wlan[2] = {H2C_BT_IGNORE_WLANACT, 0};
  this->gen2_h2c_(ignore_wlan, sizeof(ignore_wlan));
}

void Rtl8723bu::usb_quirks_() {
  uint32_t val32 = this->read32(R_TXDMA_OFFSET_CHK);
  val32 |= B_TXDMA_OFFSET_DROP_DATA_EN;
  this->write32(R_TXDMA_OFFSET_CHK, val32);
}

void Rtl8723bu::init_aggregation_() {
  uint8_t agg_ctrl = this->read8(R_TRXDMA_CTRL);
  agg_ctrl &= static_cast<uint8_t>(~B_TRXDMA_CTRL_RXDMA_AGG_EN);

  uint32_t agg_rx = this->read32(R_RXDMA_AGG_PG_TH);
  agg_rx &= ~B_RXDMA_USB_AGG_ENABLE;
  agg_rx &= ~0xff0fu;

  this->write8(R_TRXDMA_CTRL, agg_ctrl);
  this->write32(R_RXDMA_AGG_PG_TH, agg_rx);
}

void Rtl8723bu::init_statistics_() {
  this->write16(R_NHM_TIMER_8723B + 2, 0x2710);
  this->write16(R_NHM_TH9_TH10_8723B + 2, 0xffff);
  this->write32(R_NHM_TH3_TO_TH0_8723B, 0xffffff52);
  this->write32(R_NHM_TH7_TO_TH4_8723B, 0xffffffff);

  uint32_t val32 = this->read32(R_FPGA0_IQK);
  val32 |= 0xff;
  this->write32(R_FPGA0_IQK, val32);

  val32 = this->read32(R_NHM_TH9_TH10_8723B);
  val32 |= (1u << 8) | (1u << 9) | (1u << 10);
  this->write32(R_NHM_TH9_TH10_8723B, val32);

  val32 = this->read32(R_OFDM0_FA_RSTC);
  val32 |= (1u << 7);
  this->write32(R_OFDM0_FA_RSTC, val32);
}

int8_t Rtl8723bu::cck_rssi_(uint8_t report) {
  const uint8_t lna_idx = static_cast<uint8_t>((report & 0xe0) >> 5);
  const uint8_t vga_idx = report & 0x1f;
  int rx_pwr_all = 0;

  switch (lna_idx) {
    case 6:
      rx_pwr_all = -34 - (2 * vga_idx);
      break;
    case 4:
      rx_pwr_all = -14 - (2 * vga_idx);
      break;
    case 1:
      rx_pwr_all = 6 - (2 * vga_idx);
      break;
    case 0:
      rx_pwr_all = 16 - (2 * vga_idx);
      break;
    default:
      break;
  }
  return static_cast<int8_t>(rx_pwr_all);
}

RtlChip *create_rtl8723bu(void *memory, ChipBus *bus, uint8_t out_endpoints) {
  static_assert(sizeof(Rtl8723bu) <= RTL_CHIP_OBJECT_MAX, "chip object too large");
  return new (memory) Rtl8723bu(bus, out_endpoints);
}

}

#endif
