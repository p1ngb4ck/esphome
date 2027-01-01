// Tables after Linux rtl8xxxu, GPL-2.0-only: see NOTICE.md
#include "rtl_chip.h"

#ifdef USE_USB_WIFI

#include "rtl_regs.h"

#include "esphome/core/log.h"

#include <cstdlib>
#include <cstring>
#include <new>

namespace esphome::usb_wifi {

static const char *const TAG = "usb_wifi.8188f";

static const RegValue8 RTL8188F_MAC_INIT_TABLE[] = {
{0x024,0xDF},{0x025,0x07},{0x02B,0x1C},{0x283,0x20},{0x421,0x0F},{0x428,0x0A},{0x429,0x10},
{0x430,0x00},{0x431,0x00},{0x432,0x00},{0x433,0x01},{0x434,0x04},{0x435,0x05},{0x436,0x07},
{0x437,0x08},{0x43C,0x04},{0x43D,0x05},{0x43E,0x07},{0x43F,0x08},{0x440,0x5D},{0x441,0x01},
{0x442,0x00},{0x444,0x10},{0x445,0x00},{0x446,0x00},{0x447,0x00},{0x448,0x00},{0x449,0xF0},
{0x44A,0x0F},{0x44B,0x3E},{0x44C,0x10},{0x44D,0x00},{0x44E,0x00},{0x44F,0x00},{0x450,0x00},
{0x451,0xF0},{0x452,0x0F},{0x453,0x00},{0x456,0x5E},{0x460,0x44},{0x461,0x44},{0x4BC,0xC0},
{0x4C8,0xFF},{0x4C9,0x08},{0x4CC,0xFF},{0x4CD,0xFF},{0x4CE,0x01},{0x500,0x26},{0x501,0xA2},
{0x502,0x2F},{0x503,0x00},{0x504,0x28},{0x505,0xA3},{0x506,0x5E},{0x507,0x00},{0x508,0x2B},
{0x509,0xA4},{0x50A,0x5E},{0x50B,0x00},{0x50C,0x4F},{0x50D,0xA4},{0x50E,0x00},{0x50F,0x00},
{0x512,0x1C},{0x514,0x0A},{0x516,0x0A},{0x525,0x4F},{0x550,0x10},{0x551,0x10},{0x559,0x02},
{0x55C,0x28},{0x55D,0xFF},{0x605,0x30},{0x608,0x0E},{0x609,0x2A},{0x620,0xFF},{0x621,0xFF},
{0x622,0xFF},{0x623,0xFF},{0x624,0xFF},{0x625,0xFF},{0x626,0xFF},{0x627,0xFF},{0x638,0x28},
{0x63C,0x0A},{0x63D,0x0A},{0x63E,0x0E},{0x63F,0x0E},{0x640,0x40},{0x642,0x40},{0x643,0x00},
{0x652,0xC8},{0x66E,0x05},{0x700,0x21},{0x701,0x43},{0x702,0x65},{0x703,0x87},{0x708,0x21},
{0x709,0x43},{0x70A,0x65},{0x70B,0x87},{0xffff,0xff},
};

static const RegValue32 RTL8188FU_PHY_INIT_TABLE[] = {
{0x800,0x80045700},{0x804,0x00000001},{0x808,0x0000FC00},{0x80C,0x0000000A},{0x810,0x10001331},{0x814,0x020C3D10},{0x818,0x00200385},
{0x81C,0x00000000},{0x820,0x01000100},{0x824,0x00390204},{0x828,0x00000000},{0x82C,0x00000000},{0x830,0x00000000},{0x834,0x00000000},
{0x838,0x00000000},{0x83C,0x00000000},{0x840,0x00010000},{0x844,0x00000000},{0x848,0x00000000},{0x84C,0x00000000},{0x850,0x00030000},
{0x854,0x00000000},{0x858,0x569A569A},{0x85C,0x569A569A},{0x860,0x00000130},{0x864,0x00000000},{0x868,0x00000000},{0x86C,0x27272700},
{0x870,0x00000000},{0x874,0x25004000},{0x878,0x00000808},{0x87C,0x004F0201},{0x880,0xB0000B1E},{0x884,0x00000007},{0x888,0x00000000},
{0x88C,0xCCC000C0},{0x890,0x00000800},{0x894,0xFFFFFFFE},{0x898,0x40302010},{0x89C,0x00706050},{0x900,0x00000000},{0x904,0x00000023},
{0x908,0x00000000},{0x90C,0x81121111},{0x910,0x00000002},{0x914,0x00000201},{0x948,0x99000000},{0x94C,0x00000010},{0x950,0x20003000},
{0x954,0x4A880000},{0x958,0x4BC5D87A},{0x95C,0x04EB9B79},{0x96C,0x00000003},{0xA00,0x00D047C8},{0xA04,0x80FF800C},{0xA08,0x8C898300},
{0xA0C,0x2E7F120F},{0xA10,0x9500BB78},{0xA14,0x1114D028},{0xA18,0x00881117},{0xA1C,0x89140F00},{0xA20,0xD1D80000},{0xA24,0x5A7DA0BD},
{0xA28,0x0000223B},{0xA2C,0x00D30000},{0xA70,0x101FBF00},{0xA74,0x00000007},{0xA78,0x00000900},{0xA7C,0x225B0606},{0xA80,0x218075B1},
{0xA84,0x00120000},{0xA88,0x040C0000},{0xA8C,0x12345678},{0xA90,0xABCDEF00},{0xA94,0x001B1B89},{0xA98,0x05100000},{0xA9C,0x3F000000},
{0xAA0,0x00000000},{0xB2C,0x00000000},{0xC00,0x48071D40},{0xC04,0x03A05611},{0xC08,0x000000E4},{0xC0C,0x6C6C6C6C},{0xC10,0x18800000},
{0xC14,0x40000100},{0xC18,0x08800000},{0xC1C,0x40000100},{0xC20,0x00000000},{0xC24,0x00000000},{0xC28,0x00000000},{0xC2C,0x00000000},
{0xC30,0x69E9CC4A},{0xC34,0x31000040},{0xC38,0x21688080},{0xC3C,0x00001714},{0xC40,0x1F78403F},{0xC44,0x00010036},{0xC48,0xEC020107},
{0xC4C,0x007F037F},{0xC50,0x69553420},{0xC54,0x43BC0094},{0xC58,0x00013169},{0xC5C,0x00250492},{0xC60,0x00000000},{0xC64,0x7112848B},
{0xC68,0x47C07BFF},{0xC6C,0x00000036},{0xC70,0x2C7F000D},{0xC74,0x020600DB},{0xC78,0x0000001F},{0xC7C,0x00B91612},{0xC80,0x390000E4},
{0xC84,0x11F60000},{0xC88,0x40000100},{0xC8C,0x20200000},{0xC90,0x00091521},{0xC94,0x00000000},{0xC98,0x00121820},{0xC9C,0x00007F7F},
{0xCA0,0x00000000},{0xCA4,0x000300A0},{0xCA8,0x00000000},{0xCAC,0x00000000},{0xCB0,0x00000000},{0xCB4,0x00000000},{0xCB8,0x00000000},
{0xCBC,0x28000000},{0xCC0,0x00000000},{0xCC4,0x00000000},{0xCC8,0x00000000},{0xCCC,0x00000000},{0xCD0,0x00000000},{0xCD4,0x00000000},
{0xCD8,0x64B22427},{0xCDC,0x00766932},{0xCE0,0x00222222},{0xCE4,0x10000000},{0xCE8,0x37644302},{0xCEC,0x2F97D40C},{0xD00,0x04030740},
{0xD04,0x40020401},{0xD08,0x0000907F},{0xD0C,0x20010201},{0xD10,0xA0633333},{0xD14,0x3333BC53},{0xD18,0x7A8F5B6F},{0xD2C,0xCB979975},
{0xD30,0x00000000},{0xD34,0x80608000},{0xD38,0x98000000},{0xD3C,0x40127353},{0xD40,0x00000000},{0xD44,0x00000000},{0xD48,0x00000000},
{0xD4C,0x00000000},{0xD50,0x6437140A},{0xD54,0x00000000},{0xD58,0x00000282},{0xD5C,0x30032064},{0xD60,0x4653DE68},{0xD64,0x04518A3C},
{0xD68,0x00002101},{0xD6C,0x2A201C16},{0xD70,0x1812362E},{0xD74,0x322C2220},{0xD78,0x000E3C24},{0xE00,0x2D2D2D2D},{0xE04,0x2D2D2D2D},
{0xE08,0x0390272D},{0xE10,0x2D2D2D2D},{0xE14,0x2D2D2D2D},{0xE18,0x2D2D2D2D},{0xE1C,0x2D2D2D2D},{0xE28,0x00000000},{0xE30,0x1000DC1F},
{0xE34,0x10008C1F},{0xE38,0x02140102},{0xE3C,0x681604C2},{0xE40,0x01007C00},{0xE44,0x01004800},{0xE48,0xFB000000},{0xE4C,0x000028D1},
{0xE50,0x1000DC1F},{0xE54,0x10008C1F},{0xE58,0x02140102},{0xE5C,0x28160D05},{0xE60,0x00000008},{0xE60,0x021400A0},{0xE64,0x281600A0},
{0xE6C,0x01C00010},{0xE70,0x01C00010},{0xE74,0x02000010},{0xE78,0x02000010},{0xE7C,0x02000010},{0xE80,0x02000010},{0xE84,0x01C00010},
{0xE88,0x02000010},{0xE8C,0x01C00010},{0xED0,0x01C00010},{0xED4,0x01C00010},{0xED8,0x01C00010},{0xEDC,0x00000010},{0xEE0,0x00000010},
{0xEEC,0x03C00010},{0xF14,0x00000003},{0xF4C,0x00000000},{0xF00,0x00000300},{0xffff,0xffffffff},
};

static const RegValue32 RTL8188F_AGC_TABLE[] = {
{0xC78,0xFC000001},{0xC78,0xFB010001},{0xC78,0xFA020001},{0xC78,0xF9030001},{0xC78,0xF8040001},{0xC78,0xF7050001},{0xC78,0xF6060001},
{0xC78,0xF5070001},{0xC78,0xF4080001},{0xC78,0xF3090001},{0xC78,0xF20A0001},{0xC78,0xF10B0001},{0xC78,0xF00C0001},{0xC78,0xEF0D0001},
{0xC78,0xEE0E0001},{0xC78,0xED0F0001},{0xC78,0xEC100001},{0xC78,0xEB110001},{0xC78,0xEA120001},{0xC78,0xE9130001},{0xC78,0xE8140001},
{0xC78,0xE7150001},{0xC78,0xE6160001},{0xC78,0xE5170001},{0xC78,0xE4180001},{0xC78,0xE3190001},{0xC78,0xE21A0001},{0xC78,0xE11B0001},
{0xC78,0xE01C0001},{0xC78,0xC21D0001},{0xC78,0xC11E0001},{0xC78,0xC01F0001},{0xC78,0xA5200001},{0xC78,0xA4210001},{0xC78,0xA3220001},
{0xC78,0xA2230001},{0xC78,0xA1240001},{0xC78,0xA0250001},{0xC78,0x65260001},{0xC78,0x64270001},{0xC78,0x63280001},{0xC78,0x62290001},
{0xC78,0x612A0001},{0xC78,0x442B0001},{0xC78,0x432C0001},{0xC78,0x422D0001},{0xC78,0x412E0001},{0xC78,0x402F0001},{0xC78,0x21300001},
{0xC78,0x20310001},{0xC78,0x05320001},{0xC78,0x04330001},{0xC78,0x03340001},{0xC78,0x02350001},{0xC78,0x01360001},{0xC78,0x00370001},
{0xC78,0x00380001},{0xC78,0x00390001},{0xC78,0x003A0001},{0xC78,0x003B0001},{0xC78,0x003C0001},{0xC78,0x003D0001},{0xC78,0x003E0001},
{0xC78,0x003F0001},{0xC50,0x69553422},{0xC50,0x69553420},{0xffff,0xffffffff},
};

static const RfValue RTL8188FU_RADIOA_INIT_TABLE[] = {
{0x00,0x00030000},{0x08,0x00008400},{0x18,0x00000407},{0x19,0x00000012},{0x1B,0x00001C6C},{0x1E,0x00080009},{0x1F,0x00000880},
{0x2F,0x0001A060},{0x3F,0x00028000},{0x42,0x000060C0},{0x57,0x000D0000},{0x58,0x000C0160},{0x67,0x00001552},{0x83,0x00000000},
{0xB0,0x000FF9F0},{0xB1,0x00022218},{0xB2,0x00034C00},{0xB4,0x0004484B},{0xB5,0x0000112A},{0xB6,0x0000053E},{0xB7,0x00010408},
{0xB8,0x00010200},{0xB9,0x00080001},{0xBA,0x00040001},{0xBB,0x00000400},{0xBF,0x000C0000},{0xC2,0x00002400},{0xC3,0x00000009},
{0xC4,0x00040C91},{0xC5,0x00099999},{0xC6,0x000000A3},{0xC7,0x0008F820},{0xC8,0x00076C06},{0xC9,0x00000000},{0xCA,0x00080000},
{0xDF,0x00000180},{0xEF,0x000001A0},{0x51,0x000E8333},{0x52,0x000FAC2C},{0x53,0x00000103},{0x56,0x000517F0},{0x35,0x00000099},
{0x35,0x00000199},{0x35,0x00000299},{0x36,0x00000064},{0x36,0x00008064},{0x36,0x00010064},{0x36,0x00018064},{0x18,0x00000C07},
{0x5A,0x00048000},{0x19,0x000739D0},{0x34,0x0000ADD6},{0x34,0x00009DD3},{0x34,0x00008CF4},{0x34,0x00007CF1},{0x34,0x00006CEE},
{0x34,0x00005CEB},{0x34,0x00004CCE},{0x34,0x00003CCB},{0x34,0x00002CC8},{0x34,0x00001C4B},{0x34,0x00000C48},{0x00,0x00030159},
{0x84,0x00048000},{0x86,0x0000002A},{0x87,0x00000025},{0x8E,0x00065540},{0x8F,0x00088000},{0xEF,0x000020A0},{0x3B,0x000F0F00},
{0x3B,0x000E0B00},{0x3B,0x000D0900},{0x3B,0x000C0700},{0x3B,0x000B0600},{0x3B,0x000A0400},{0x3B,0x00090200},{0x3B,0x00080000},
{0x3B,0x0007BF00},{0x3B,0x00060B00},{0x3B,0x0005C900},{0x3B,0x00040700},{0x3B,0x00030600},{0x3B,0x0002D500},{0x3B,0x00010200},
{0x3B,0x0000E000},{0xEF,0x000000A0},{0xEF,0x00000010},{0x3B,0x0000C0A8},{0x3B,0x00010400},{0xEF,0x00000000},{0xEF,0x00080000},
{0x30,0x00010000},{0x31,0x0000000F},{0x32,0x00007EFE},{0xEF,0x00000000},{0x00,0x00010159},{0x18,0x0000FC07},{0xFE,0x00000000},
{0xFE,0x00000000},{0x1F,0x00080003},{0xFE,0x00000000},{0xFE,0x00000000},{0x1E,0x00000001},{0x1F,0x00080000},{0x00,0x00033D95},
{0xff,0xffffffff},
};

static const RfValue RTL8188FU_CUT_B_RADIOA_INIT_TABLE[] = {
{0x00,0x00030000},{0x08,0x00008400},{0x18,0x00000407},{0x19,0x00000012},{0x1B,0x00001C6C},{0x1E,0x00080009},{0x1F,0x00000880},
{0x2F,0x0001A060},{0x3F,0x00028000},{0x42,0x000060C0},{0x57,0x000D0000},{0x58,0x000C0160},{0x67,0x00001552},{0x83,0x00000000},
{0xB0,0x000FF9F0},{0xB1,0x00022218},{0xB2,0x00034C00},{0xB4,0x0004484B},{0xB5,0x0000112A},{0xB6,0x0000053E},{0xB7,0x00010408},
{0xB8,0x00010200},{0xB9,0x00080001},{0xBA,0x00040001},{0xBB,0x00000400},{0xBF,0x000C0000},{0xC2,0x00002400},{0xC3,0x00000009},
{0xC4,0x00040C91},{0xC5,0x00099999},{0xC6,0x000000A3},{0xC7,0x0008F820},{0xC8,0x00076C06},{0xC9,0x00000000},{0xCA,0x00080000},
{0xDF,0x00000180},{0xEF,0x000001A0},{0x51,0x000E8231},{0x52,0x000FAC2C},{0x53,0x00000141},{0x56,0x000517F0},{0x35,0x00000090},
{0x35,0x00000190},{0x35,0x00000290},{0x36,0x00001064},{0x36,0x00009064},{0x36,0x00011064},{0x36,0x00019064},{0x18,0x00000C07},
{0x5A,0x00048000},{0x19,0x000739D0},{0x34,0x0000ADD2},{0x34,0x00009DD0},{0x34,0x00008CF3},{0x34,0x00007CF0},{0x34,0x00006CED},
{0x34,0x00005CD2},{0x34,0x00004CCF},{0x34,0x00003CCC},{0x34,0x00002CC9},{0x34,0x00001C4C},{0x34,0x00000C49},{0x00,0x00030159},
{0x84,0x00048000},{0x86,0x0000002A},{0x87,0x00000025},{0x8E,0x00065540},{0x8F,0x00088000},{0xEF,0x000020A0},{0x3B,0x000F0F00},
{0x3B,0x000E0B00},{0x3B,0x000D0900},{0x3B,0x000C0700},{0x3B,0x000B0600},{0x3B,0x000A0400},{0x3B,0x00090200},{0x3B,0x00080000},
{0x3B,0x0007BF00},{0x3B,0x00060B00},{0x3B,0x0005C900},{0x3B,0x00040700},{0x3B,0x00030600},{0x3B,0x0002D500},{0x3B,0x00010200},
{0x3B,0x0000E000},{0xEF,0x000000A0},{0xEF,0x00000010},{0x3B,0x0000C0A8},{0x3B,0x00010400},{0xEF,0x00000000},{0xEF,0x00080000},
{0x30,0x00010000},{0x31,0x0000000F},{0x32,0x00007EFE},{0xEF,0x00000000},{0x00,0x00010159},{0x18,0x0000FC07},{0xFE,0x00000000},
{0xFE,0x00000000},{0x1F,0x00080003},{0xFE,0x00000000},{0xFE,0x00000000},{0x1E,0x00000001},{0x1F,0x00080000},{0x00,0x00033D95},
{0xff,0xffffffff},
};

static constexpr size_t TX_DESC_SIZE = 40;
static constexpr size_t RX_DESC_SIZE = 24;
static constexpr uint16_t EFUSE_ID = 0x8129;
static constexpr size_t EFUSE_TX_POWER_A = 0x10;
static constexpr size_t EFUSE_DIFF = 0x1b;
static constexpr size_t EFUSE_XTAL_K = 0xb9;
static constexpr size_t EFUSE_MAC = 0xd7;
static constexpr uint8_t TX_POWER_INDEX_MAX = 0x3f;
static constexpr uint8_t TX_POWER_INDEX_DEFAULT_CCK = 0x22;
static constexpr uint8_t TX_POWER_INDEX_DEFAULT_HT40 = 0x27;
static constexpr uint8_t MACID_ROLE_AP = 2;

static int8_t sign4(uint8_t value) {
  value &= 0x0f;
  return static_cast<int8_t>(value >= 8 ? static_cast<int>(value) - 16 : value);
}

class Rtl8188fu final : public RtlChip {
 public:
  Rtl8188fu(ChipBus *bus, uint8_t out_endpoints) : RtlChip(bus, out_endpoints) {
    this->mac_table_ = RTL8188F_MAC_INIT_TABLE;
    this->total_page_num_ = 0xf7;
    this->page_num_hi_ = 0x0c;
    this->page_num_lo_ = 0x02;
    this->page_num_norm_ = 0x02;
    this->trxff_boundary_ = 0x3f7f;
    this->write_block_size_ = 128;
    this->adda_1t_init_ = 0x03c00014;
    this->adda_1t_path_on_ = 0x03c00014;
    this->pbp_rx_ = B_PBP_PAGE_SIZE_256;
    this->pbp_tx_ = B_PBP_PAGE_SIZE_256;
    this->ampdu_max_time_ = 0x70;
    this->ustime_tsf_edca_ = 0x28;
    this->max_aggr_num_ = 0x0c14;
    this->has_s0s1_ = true;
    this->has_tx_report_ = true;
    this->gen2_thermal_meter_ = true;
    this->needs_full_init_ = true;
    this->init_reg_rxfltmap_ = true;
    this->init_reg_pkt_life_time_ = true;
    this->init_reg_hmtfr_ = true;
    this->hw_feature_report_ = true;
    this->has_init_burst_ = true;
  }

  const char *firmware_name() const override { return "rtl8188fufw.bin"; }
  const char *name() const override { return "RTL8188FU"; }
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
  bool init_phy_rf_chip_() override {
    return this->init_phy_rf_(this->chip_cut_ == 1 ? RTL8188FU_CUT_B_RADIOA_INIT_TABLE : RTL8188FU_RADIOA_INIT_TABLE,
                              RfPath::A);
  }
  void phy_iq_calibrate_() override;
  void enable_rf_() override;
  void set_tx_power_(uint8_t channel, bool ht40) override;
  void usb_quirks_() override;
  void config_channel_(uint8_t channel, bool ht) override;
  void lc_calibrate_() override;
  void phy_init_antenna_selection_() override { this->phy_init_antenna_selection_common_(); }
  void init_aggregation_() override;
  void init_statistics_() override;
  void set_crystal_cap_(uint8_t crystal_cap) override {
    this->set_crystal_cap_field_(R_AFE_XTAL_CTRL, 0x007e0000, 0x0001f800, crystal_cap);
  }
  void report_connect_(bool connect) override { this->gen2_report_connect_(0, MACID_ROLE_AP, connect); }
  int8_t cck_rssi_(uint8_t report) override;

 private:
  void spur_calibration_(uint8_t channel);
  int iqk_path_a_(uint32_t *lok_result);
  int rx_iqk_path_a_(uint32_t lok_result);
  void iqcalibrate_(int result[][8], int t);
  void leave_iqk_();
  void enter_iqk_();

  uint8_t cck_a_[6]{};
  uint8_t ht40_a_[5]{};
  int8_t ofdm_diff_a_{0};
  int8_t ht20_diff_a_{0};
};

bool Rtl8188fu::identify_chip_() {
  this->rtl_chip_ = RtlId::R8188F;
  this->rf_paths_ = 1;
  this->rx_paths_ = 1;
  this->tx_paths_ = 1;

  const uint32_t sys_cfg = this->read32(R_SYS_CFG);
  this->chip_cut_ = static_cast<uint8_t>((sys_cfg & B_SYS_CFG_CHIP_VERSION_MASK) >> 12);
  if (sys_cfg & B_SYS_CFG_TRP_VAUX_EN) {
    ESP_LOGE(TAG, "Unsupported test chip");
    return false;
  }
  return this->config_endpoints_no_sie_() && !this->failed_;
}

void Rtl8188fu::set_tx_power_(uint8_t channel, bool ht40) {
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
  const int cck_group = channel == 14 ? 5 : group;
  const uint32_t cck = this->cck_a_[cck_group];

  uint32_t val32 = this->read32(R_TX_AGC_A_CCK1_MCS32);
  val32 &= 0xffff00ff;
  val32 |= (cck << 8);
  this->write32(R_TX_AGC_A_CCK1_MCS32, val32);

  val32 = this->read32(R_TX_AGC_B_CCK11_A_CCK2_11);
  val32 &= 0xff;
  val32 |= ((cck << 8) | (cck << 16) | (cck << 24));
  this->write32(R_TX_AGC_B_CCK11_A_CCK2_11, val32);

  const uint32_t ofdmbase = static_cast<uint8_t>(this->ht40_a_[group] + this->ofdm_diff_a_);
  const uint32_t ofdm = ofdmbase | ofdmbase << 8 | ofdmbase << 16 | ofdmbase << 24;
  this->write32(R_TX_AGC_A_RATE18_06, ofdm);
  this->write32(R_TX_AGC_A_RATE54_24, ofdm);

  const uint32_t mcsbase = static_cast<uint8_t>(this->ht40_a_[group] + (ht40 ? 0 : this->ht20_diff_a_));
  const uint32_t mcs = mcsbase | mcsbase << 8 | mcsbase << 16 | mcsbase << 24;
  this->write32(R_TX_AGC_A_MCS03_MCS00, mcs);
  this->write32(R_TX_AGC_A_MCS07_MCS04, mcs);
  this->write32(R_TX_AGC_A_MCS11_MCS08, mcs);
  this->write32(R_TX_AGC_A_MCS15_MCS12, mcs);
}

void Rtl8188fu::spur_calibration_(uint8_t channel) {
  static const uint32_t FREQUENCIES[15] = {0, 0, 0, 0, 0, 0xFCCD, 0xFC4D, 0xFFCD, 0xFF4D, 0, 0, 0xFDCD, 0, 0xFCCD, 0xFF9A};
  static const uint32_t REG_D40[15] = {0, 0, 0, 0, 0, 0x06000000, 0x00000600, 0, 0, 0, 0, 0, 0, 0x06000000, 0};
  static const uint32_t REG_D44[15] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x04000000, 0, 0, 0};
  static const uint32_t REG_D4C[15] = {0, 0, 0, 0, 0, 0, 0, 0x06000000, 0x00000380, 0, 0, 0, 0, 0, 0x00180000};
  static constexpr uint32_t THRESHOLD = 0x16;
  bool hw_ctrl_s1 = false;
  bool sw_ctrl_s1 = false;

  uint32_t val32 = this->read32(R_OFDM0_RX_D_SYNC_PATH);
  val32 |= 0x1f000000;
  this->write32(R_OFDM0_RX_D_SYNC_PATH, val32);

  val32 = this->read32(R_OFDM0_RX_D_SYNC_PATH);
  val32 |= (1u << 9);
  this->write32(R_OFDM0_RX_D_SYNC_PATH, val32);

  if (channel <= 14 && FREQUENCIES[channel] > 0) {
    const uint32_t reg948 = this->read32(R_S0S1_PATH_SWITCH);
    const bool hw_ctrl = (reg948 & (1u << 6)) != 0;

    if (hw_ctrl) {
      val32 = this->read32(R_FPGA0_XB_RF_INT_OE);
      val32 &= 0x38;
      hw_ctrl_s1 = val32 == (1u << 3);
    } else {
      sw_ctrl_s1 = !(reg948 & (1u << 9));
    }

    if (hw_ctrl_s1 || sw_ctrl_s1) {
      const uint32_t initial_gain = this->read32(R_OFDM0_XA_AGC_CORE1);

      val32 = this->read32(R_FPGA0_RF_MODE);
      val32 &= ~B_FPGA_RF_MODE_CCK;
      this->write32(R_FPGA0_RF_MODE, val32);

      val32 = initial_gain & ~B_OFDM0_X_AGC_CORE1_IGI_MASK;
      val32 |= 0x30;
      this->write32(R_OFDM0_XA_AGC_CORE1, val32);

      this->write32(R_FPGA0_ANALOG4, 0xccf000c0);
      this->write32(R_FPGA0_PSD_FUNC, FREQUENCIES[channel]);
      this->write32(R_FPGA0_PSD_FUNC, 0x400000 | FREQUENCIES[channel]);

      this->delay_ms(30);

      const bool do_notch = this->read32(R_FPGA0_PSD_REPORT) >= THRESHOLD;

      this->write32(R_FPGA0_PSD_FUNC, FREQUENCIES[channel]);
      this->write32(R_FPGA0_ANALOG4, 0xccc000c0);

      val32 = this->read32(R_FPGA0_RF_MODE);
      val32 |= B_FPGA_RF_MODE_CCK;
      this->write32(R_FPGA0_RF_MODE, val32);

      this->write32(R_OFDM0_XA_AGC_CORE1, initial_gain);

      if (do_notch) {
        this->write32(R_OFDM1_CSI_FIX_MASK1, REG_D40[channel]);
        this->write32(R_OFDM1_CSI_FIX_MASK2, REG_D44[channel]);
        this->write32(0xd48, 0x0);
        this->write32(0xd4c, REG_D4C[channel]);

        val32 = this->read32(R_OFDM1_CFO_TRACKING);
        val32 |= (1u << 28);
        this->write32(R_OFDM1_CFO_TRACKING, val32);
        return;
      }
    }
  }

  val32 = this->read32(R_OFDM1_CFO_TRACKING);
  val32 &= ~(1u << 28);
  this->write32(R_OFDM1_CFO_TRACKING, val32);
}

void Rtl8188fu::config_channel_(uint8_t channel, bool ht) {
  uint32_t val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_MODE_AG);
  val32 &= ~B_MODE_AG_CHANNEL_MASK;
  val32 |= channel;
  this->write_rfreg(RfPath::A, B_RF6052_REG_MODE_AG, val32);

  this->spur_calibration_(channel);

  val32 = this->read32(R_FPGA0_RF_MODE);
  val32 &= ~B_FPGA_RF_MODE;
  this->write32(R_FPGA0_RF_MODE, val32);

  val32 = this->read32(R_FPGA1_RF_MODE);
  val32 &= ~B_FPGA_RF_MODE;
  this->write32(R_FPGA1_RF_MODE, val32);

  val32 = this->read32(R_FPGA0_RF_MODE);
  val32 |= 0x00000700;
  this->write32(R_FPGA0_RF_MODE, val32);

  val32 = this->read32(R_FPGA0_RF_MODE);
  val32 |= (1u << 14) | (1u << 12);
  val32 &= ~(1u << 13);
  this->write32(R_FPGA0_RF_MODE, val32);

  val32 = this->read32(R_OFDM0_TX_PSDO_NOISE_WEIGHT);
  val32 &= ~0xc0000000u;
  this->write32(R_OFDM0_TX_PSDO_NOISE_WEIGHT, val32);

  val32 = this->read32(R_OFDM0_TX_PSDO_NOISE_WEIGHT);
  val32 &= ~(1u << 29);
  val32 |= (1u << 28);
  this->write32(R_OFDM0_TX_PSDO_NOISE_WEIGHT, val32);

  val32 = this->read32(R_OFDM0_XA_RX_AFE);
  val32 &= ~(1u << 29);
  val32 |= (1u << 28);
  this->write32(R_OFDM0_XA_RX_AFE, val32);

  val32 = this->read32(R_OFDM_RX_DFIR);
  val32 &= ~(1u << 19);
  this->write32(R_OFDM_RX_DFIR, val32);

  val32 = this->read32(R_OFDM_RX_DFIR);
  val32 &= ~0x00f00000u;
  val32 |= (1u << 21) | (1u << 20);
  this->write32(R_OFDM_RX_DFIR, val32);

  val32 = static_cast<uint32_t>(channel) | B_MODE_AG_BW_20MHZ_8723B;
  this->write_rfreg(RfPath::A, B_RF6052_REG_MODE_AG, val32);

  this->write_rfreg(RfPath::A, B_RF6052_REG_RXG_MIX_SWBW, 0x00065);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RX_BB2, 0x0);
  this->write_rfreg(RfPath::A, B_RF6052_REG_GAIN_CCA, 0x00140);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RX_G2, 0x01c6c);
}

void Rtl8188fu::init_aggregation_() {
  static constexpr uint8_t USB_TX_AGG_DESC_NUM = 6;

  uint32_t val32 = this->read32(R_DWBCN0_CTRL_8188F);
  val32 &= ~(0xfu << 4);
  val32 |= static_cast<uint32_t>(USB_TX_AGG_DESC_NUM) << 4;
  this->write32(R_DWBCN0_CTRL_8188F, val32);
  this->write8(R_DWBCN1_CTRL_8723B, USB_TX_AGG_DESC_NUM << 1);

  uint8_t agg_ctrl = this->read8(R_TRXDMA_CTRL);
  agg_ctrl &= static_cast<uint8_t>(~B_TRXDMA_CTRL_RXDMA_AGG_EN);

  uint32_t agg_rx = this->read32(R_RXDMA_AGG_PG_TH);
  agg_rx &= ~B_RXDMA_USB_AGG_ENABLE;
  agg_rx &= ~0xFF0Fu;

  uint8_t rxdma_mode = this->read8(R_RXDMA_PRO_8723B);
  rxdma_mode &= static_cast<uint8_t>(~(1u << 1));

  this->write8(R_TRXDMA_CTRL, agg_ctrl);
  this->write32(R_RXDMA_AGG_PG_TH, agg_rx);
  this->write8(R_RXDMA_PRO_8723B, rxdma_mode);
}

void Rtl8188fu::init_statistics_() {
  this->write16(R_NHM_TIMER_8723B + 2, 0xc350);
  this->write16(R_NHM_TH9_TH10_8723B + 2, 0xffff);
  this->write32(R_NHM_TH3_TO_TH0_8723B, 0xffffff50);
  this->write32(R_NHM_TH7_TO_TH4_8723B, 0xffffffff);

  uint32_t val32 = this->read32(R_FPGA0_IQK);
  val32 |= 0xff;
  this->write32(R_FPGA0_IQK, val32);

  val32 = this->read32(R_NHM_TH9_TH10_8723B);
  val32 &= ~((1u << 8) | (1u << 9) | (1u << 10));
  val32 |= (1u << 8);
  this->write32(R_NHM_TH9_TH10_8723B, val32);

  val32 = this->read32(R_OFDM0_FA_RSTC);
  val32 |= (1u << 7);
  this->write32(R_OFDM0_FA_RSTC, val32);
}

bool Rtl8188fu::parse_efuse_(const uint8_t *map) {
  if (static_cast<uint16_t>(map[0] | (map[1] << 8)) != EFUSE_ID)
    return false;
  std::memcpy(this->mac_, map + EFUSE_MAC, sizeof(this->mac_));
  std::memcpy(this->cck_a_, map + EFUSE_TX_POWER_A, sizeof(this->cck_a_));
  std::memcpy(this->ht40_a_, map + EFUSE_TX_POWER_A + sizeof(this->cck_a_), sizeof(this->ht40_a_));
  for (auto &value : this->cck_a_) {
    if (value > TX_POWER_INDEX_MAX)
      value = TX_POWER_INDEX_DEFAULT_CCK;
  }
  for (auto &value : this->ht40_a_) {
    if (value > TX_POWER_INDEX_MAX)
      value = TX_POWER_INDEX_DEFAULT_HT40;
  }
  this->ofdm_diff_a_ = sign4(map[EFUSE_DIFF]);
  this->ht20_diff_a_ = sign4(map[EFUSE_DIFF] >> 4);
  this->default_crystal_cap_ = map[EFUSE_XTAL_K] & 0x3f;
  return true;
}

void Rtl8188fu::init_phy_bb_chip_() {
  uint16_t val16 = this->read16(R_SYS_FUNC);
  val16 |= B_SYS_FUNC_BB_GLB_RSTN | B_SYS_FUNC_BBRSTB | B_SYS_FUNC_DIO_RF;
  this->write16(R_SYS_FUNC, val16);

  this->write8(R_RF_CTRL, B_RF_ENABLE | B_RF_RSTB | B_RF_SDMRSTB);

  this->delay_us(20);

  this->write_rfreg(RfPath::A, B_RF6052_REG_IQADJ_G1, 0x780);

  this->write8(R_SYS_FUNC, B_SYS_FUNC_BB_GLB_RSTN | B_SYS_FUNC_BBRSTB | B_SYS_FUNC_USBA | B_SYS_FUNC_USBD);

  this->init_phy_regs_(RTL8188FU_PHY_INIT_TABLE);
  this->init_phy_regs_(RTL8188F_AGC_TABLE);
}

void Rtl8188fu::lc_calibrate_() {
  const uint32_t lstf = this->read32(R_OFDM1_LSTF);

  if (lstf & B_OFDM_LSTF_MASK) {
    this->write32(R_OFDM1_LSTF, lstf & ~B_OFDM_LSTF_MASK);
  } else {
    this->write8(R_TXPAUSE, 0xff);
  }

  const uint32_t rf_amode = this->read_rfreg(RfPath::A, B_RF6052_REG_MODE_AG);

  this->write_rfreg(RfPath::A, B_RF6052_REG_MODE_AG, rf_amode | 0x08000);

  int i;
  for (i = 0; i < 100 && !this->failed_; i++) {
    if ((this->read_rfreg(RfPath::A, B_RF6052_REG_MODE_AG) & 0x08000) == 0)
      break;
    this->delay_ms(10);
  }
  if (i == 100)
    ESP_LOGW(TAG, "LC calibration timed out");

  this->write_rfreg(RfPath::A, B_RF6052_REG_MODE_AG, rf_amode);

  if (lstf & B_OFDM_LSTF_MASK) {
    this->write32(R_OFDM1_LSTF, lstf);
  } else {
    this->write8(R_TXPAUSE, 0x00);
  }
}

void Rtl8188fu::leave_iqk_() {
  uint32_t val32 = this->read32(R_FPGA0_IQK);
  val32 &= 0x000000ff;
  this->write32(R_FPGA0_IQK, val32);
}

void Rtl8188fu::enter_iqk_() {
  uint32_t val32 = this->read32(R_FPGA0_IQK);
  val32 &= 0x000000ff;
  val32 |= 0x80800000;
  this->write32(R_FPGA0_IQK, val32);
}

int Rtl8188fu::iqk_path_a_(uint32_t *lok_result) {
  int result = 0;

  this->leave_iqk_();

  uint32_t val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_WE_LUT);
  val32 |= 0x80000;
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, val32);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x20000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0x07ff7);

  this->write_rfreg(RfPath::A, B_RF6052_REG_GAIN_CCA, 0x980);
  this->write_rfreg(RfPath::A, B_RF6052_REG_PAD_TXG, 0x5102a);

  this->enter_iqk_();

  this->write32(R_TX_IQK_TONE_A, 0x18008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x38008c1c);
  this->write32(R_TX_IQK_PI_A, 0x821403ff);
  this->write32(R_RX_IQK_PI_A, 0x28160000);
  this->write32(R_IQK_AGC_RSP, 0x00462911);
  this->write32(R_IQK_AGC_PTS, 0xf9000000);
  this->write32(R_IQK_AGC_PTS, 0xf8000000);

  this->delay_ms(25);

  this->leave_iqk_();

  this->write_rfreg(RfPath::A, B_RF6052_REG_GAIN_CCA, 0x180);

  *lok_result = this->read_rfreg(RfPath::A, B_RF6052_REG_TXM_IDAC);

  const uint32_t reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_e94 = this->read32(R_TX_POWER_BEFORE_IQK_A);
  const uint32_t reg_e9c = this->read32(R_TX_POWER_AFTER_IQK_A);

  if (!(reg_eac & (1u << 28)) && ((reg_e94 & 0x03ff0000) != 0x01420000) && ((reg_e9c & 0x03ff0000) != 0x00420000))
    result |= 0x01;

  return result;
}

int Rtl8188fu::rx_iqk_path_a_(uint32_t lok_result) {
  int result = 0;

  this->leave_iqk_();

  uint32_t val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_WE_LUT);
  val32 |= 0x80000;
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, val32);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0xf1173);

  this->write_rfreg(RfPath::A, B_RF6052_REG_GAIN_CCA, 0x980);
  this->write_rfreg(RfPath::A, B_RF6052_REG_PAD_TXG, 0x5102a);

  this->enter_iqk_();

  this->write32(R_TX_IQK, 0x01007c00);
  this->write32(R_RX_IQK, 0x01004800);

  this->write32(R_TX_IQK_TONE_A, 0x10008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x30008c1c);
  this->write32(R_TX_IQK_PI_A, 0x82160fff);
  this->write32(R_RX_IQK_PI_A, 0x28160000);
  this->write32(R_IQK_AGC_RSP, 0x00462911);
  this->write32(R_IQK_AGC_PTS, 0xf9000000);
  this->write32(R_IQK_AGC_PTS, 0xf8000000);

  this->delay_ms(25);

  this->leave_iqk_();

  this->write_rfreg(RfPath::A, B_RF6052_REG_GAIN_CCA, 0x180);

  uint32_t reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_e94 = this->read32(R_TX_POWER_BEFORE_IQK_A);
  const uint32_t reg_e9c = this->read32(R_TX_POWER_AFTER_IQK_A);

  if (!(reg_eac & (1u << 28)) && ((reg_e94 & 0x03ff0000) != 0x01420000) && ((reg_e9c & 0x03ff0000) != 0x00420000)) {
    result |= 0x01;
  } else {
    return result;
  }

  val32 = 0x80007c00 | (reg_e94 & 0x3ff0000) | ((reg_e9c & 0x3ff0000) >> 16);
  this->write32(R_TX_IQK, val32);

  this->leave_iqk_();

  val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_WE_LUT);
  val32 |= 0x80000;
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, val32);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0xf7ff2);

  this->write_rfreg(RfPath::A, B_RF6052_REG_GAIN_CCA, 0x980);
  this->write_rfreg(RfPath::A, B_RF6052_REG_PAD_TXG, 0x51000);

  this->enter_iqk_();

  this->write32(R_RX_IQK, 0x01004800);

  this->write32(R_TX_IQK_TONE_A, 0x30008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x10008c1c);
  this->write32(R_TX_IQK_PI_A, 0x82160000);
  this->write32(R_RX_IQK_PI_A, 0x281613ff);
  this->write32(R_IQK_AGC_RSP, 0x0046a911);
  this->write32(R_IQK_AGC_PTS, 0xf9000000);
  this->write32(R_IQK_AGC_PTS, 0xf8000000);

  this->delay_ms(25);

  this->leave_iqk_();

  this->write_rfreg(RfPath::A, B_RF6052_REG_GAIN_CCA, 0x180);

  this->write_rfreg(RfPath::A, B_RF6052_REG_TXM_IDAC, lok_result);

  reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_ea4 = this->read32(R_RX_POWER_BEFORE_IQK_A_2);

  if (!(reg_eac & (1u << 27)) && ((reg_ea4 & 0x03ff0000) != 0x01320000) && ((reg_eac & 0x03ff0000) != 0x00360000))
    result |= 0x02;

  return result;
}

void Rtl8188fu::iqcalibrate_(int result[][8], int t) {
  static const uint16_t ADDA[16] = {R_FPGA0_XCD_SWITCH_CTRL, R_BLUETOOTH, R_RX_WAIT_CCA, R_TX_CCK_RFON,
                                    R_TX_CCK_BBON, R_TX_OFDM_RFON, R_TX_OFDM_BBON, R_TX_TO_RX,
                                    R_TX_TO_TX, R_RX_CCK, R_RX_OFDM, R_RX_WAIT_RIFS,
                                    R_RX_TO_RX, R_STANDBY, R_SLEEP, R_PMPD_ANAEN};
  static const uint16_t MAC[4] = {R_TXPAUSE, R_BEACON_CTRL, R_BEACON_CTRL_1, R_GPIO_MUXCFG};
  static const uint16_t BB[9] = {R_OFDM0_TRX_PATH_ENABLE, R_OFDM0_TR_MUX_PAR, R_FPGA0_XCD_RF_SW_CTRL,
                                 R_CONFIG_ANT_A, R_CONFIG_ANT_B, R_FPGA0_XAB_RF_SW_CTRL,
                                 R_FPGA0_XA_RF_INT_OE, R_FPGA0_XB_RF_INT_OE, R_FPGA0_RF_MODE};
  const int retry = 2;
  uint32_t lok_result = 0;

  const uint32_t rx_initial_gain = this->read32(R_OFDM0_XA_AGC_CORE1);

  if (t == 0) {
    this->save_regs_(ADDA, this->adda_backup_, 16);
    this->save_mac_regs_(MAC, this->mac_backup_);
    this->save_regs_(BB, this->bb_backup_, 9);
  }

  this->path_adda_on_(ADDA, true);

  uint32_t val32;
  if (t == 0) {
    val32 = this->read32(R_FPGA0_XA_HSSI_PARM1);
    this->pi_enabled_ = (val32 & B_FPGA0_HSSI_PARM1_PI) != 0;
  }

  const uint32_t path_sel_bb = this->read32(R_S0S1_PATH_SWITCH);
  const uint32_t path_sel_rf = this->read_rfreg(RfPath::A, B_RF6052_REG_S0S1);

  this->write32(R_OFDM0_TRX_PATH_ENABLE, 0x03a05600);
  this->write32(R_OFDM0_TR_MUX_PAR, 0x000800e4);
  this->write32(R_FPGA0_XCD_RF_SW_CTRL, 0x25204000);

  val32 = this->read32(R_TX_PTCL_CTRL);
  val32 |= 0x00ff0000;
  this->write32(R_TX_PTCL_CTRL, val32);

  this->enter_iqk_();
  this->write32(R_TX_IQK, 0x01007c00);
  this->write32(R_RX_IQK, 0x01004800);

  for (int i = 0; i < retry; i++) {
    if (this->iqk_path_a_(&lok_result) == 0x01) {
      this->leave_iqk_();
      val32 = this->read32(R_TX_POWER_BEFORE_IQK_A);
      result[t][0] = (val32 >> 16) & 0x3ff;
      val32 = this->read32(R_TX_POWER_AFTER_IQK_A);
      result[t][1] = (val32 >> 16) & 0x3ff;
      break;
    }
  }

  for (int i = 0; i < retry; i++) {
    if (this->rx_iqk_path_a_(lok_result) == 0x03) {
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

  if (!this->pi_enabled_) {
    this->write32(R_FPGA0_XA_HSSI_PARM1, 0x01000000);
    this->write32(R_FPGA0_XB_HSSI_PARM1, 0x01000000);
  }

  this->restore_regs_(ADDA, this->adda_backup_, 16);
  this->restore_mac_regs_(MAC, this->mac_backup_);
  this->restore_regs_(BB, this->bb_backup_, 9);

  this->write32(R_S0S1_PATH_SWITCH, path_sel_bb);
  this->write_rfreg(RfPath::A, B_RF6052_REG_S0S1, path_sel_rf);

  val32 = this->read32(R_OFDM0_XA_AGC_CORE1);
  val32 &= 0xffffff00;
  val32 |= 0x50;
  this->write32(R_OFDM0_XA_AGC_CORE1, val32);
  val32 = this->read32(R_OFDM0_XA_AGC_CORE1);
  val32 &= 0xffffff00;
  val32 |= rx_initial_gain & 0xff;
  this->write32(R_OFDM0_XA_AGC_CORE1, val32);

  this->write32(R_TX_IQK_TONE_A, 0x01008c00);
  this->write32(R_RX_IQK_TONE_A, 0x01008c00);
}

void Rtl8188fu::phy_iq_calibrate_() {
  int result[4][8];
  std::memset(result, 0, sizeof(result));
  int candidate = -1;

  const uint32_t path_sel_bb = this->read32(R_S0S1_PATH_SWITCH);
  const uint32_t path_sel_rf = this->read_rfreg(RfPath::A, B_RF6052_REG_S0S1);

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

  this->write32(R_S0S1_PATH_SWITCH, path_sel_bb);
  this->write_rfreg(RfPath::A, B_RF6052_REG_S0S1, path_sel_rf);
}

bool Rtl8188fu::power_on_() {
  uint8_t val8 = this->read8(R_APS_FSMCO + 1);
  val8 &= static_cast<uint8_t>(~((B_APS_FSMCO_PCIE | B_APS_FSMCO_HW_SUSPEND) >> 8));
  this->write8(R_APS_FSMCO + 1, val8);

  val8 = this->read8(0xc4);
  val8 &= static_cast<uint8_t>(~(1u << 4));
  this->write8(0xc4, val8);

  val8 = this->read8(R_APS_FSMCO + 1);
  val8 &= static_cast<uint8_t>(~(B_APS_FSMCO_SW_LPS >> 8));
  this->write8(R_APS_FSMCO + 1, val8);

  int count;
  for (count = 500; count > 0 && !this->failed_; count--) {
    if (this->read32(R_APS_FSMCO) & (1u << 17))
      break;
    this->delay_us(10);
  }
  if (count == 0 || this->failed_)
    return false;

  val8 = this->read8(R_APS_FSMCO + 1);
  val8 &= static_cast<uint8_t>(~(B_APS_FSMCO_HW_POWERDOWN >> 8));
  this->write8(R_APS_FSMCO + 1, val8);

  val8 = this->read8(R_APS_FSMCO + 1);
  val8 &= static_cast<uint8_t>(~(B_APS_FSMCO_HW_SUSPEND >> 8));
  this->write8(R_APS_FSMCO + 1, val8);

  val8 = this->read8(R_APS_FSMCO + 1);
  val8 |= static_cast<uint8_t>(B_APS_FSMCO_MAC_ENABLE >> 8);
  this->write8(R_APS_FSMCO + 1, val8);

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

  this->write8(0x27, 0x35);

  this->write8(R_CR, 0);

  uint16_t val16 = this->read16(R_CR);
  val16 |= (B_CR_HCI_TXDMA_ENABLE | B_CR_HCI_RXDMA_ENABLE | B_CR_TXDMA_ENABLE | B_CR_RXDMA_ENABLE |
            B_CR_PROTOCOL_ENABLE | B_CR_SCHEDULE_ENABLE | B_CR_SECURITY_ENABLE | B_CR_CALTIMER_ENABLE);
  this->write16(R_CR, val16);
  return !this->failed_;
}

void Rtl8188fu::enable_rf_() {
  uint8_t pg_pwrtrim = 0xff;
  this->read_efuse8_(B_PPG_BB_GAIN_2G_TXA_OFFSET_8188F, &pg_pwrtrim);

  uint32_t val32;
  if (pg_pwrtrim != 0xff) {
    int bb_gain = pg_pwrtrim & B_PPG_BB_GAIN_2G_TX_OFFSET_MASK;

    if (bb_gain == static_cast<int>(B_PPG_BB_GAIN_2G_TX_OFFSET_MASK)) {
      bb_gain = 0;
    } else if (bb_gain & 1) {
      bb_gain = bb_gain >> 1;
    } else {
      bb_gain = -(bb_gain >> 1);
    }

    uint32_t val8 = static_cast<uint32_t>(std::abs(bb_gain));
    if (bb_gain > 0)
      val8 |= (1u << 5);

    val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_UNKNOWN_55);
    val32 &= ~0xfc000u;
    val32 |= val8 << 14;
    this->write_rfreg(RfPath::A, B_RF6052_REG_UNKNOWN_55, val32);
  }

  this->write8(R_RF_CTRL, B_RF_ENABLE | B_RF_RSTB | B_RF_SDMRSTB);

  val32 = this->read32(R_OFDM0_TRX_PATH_ENABLE);
  val32 &= ~(B_OFDM_RF_PATH_RX_MASK | B_OFDM_RF_PATH_TX_MASK);
  val32 |= B_OFDM_RF_PATH_RX_A | B_OFDM_RF_PATH_TX_A;
  this->write32(R_OFDM0_TRX_PATH_ENABLE, val32);

  this->write8(R_TXPAUSE, 0x00);
}

void Rtl8188fu::usb_quirks_() {
  uint16_t val16 = this->read16(R_CR);
  val16 |= (B_CR_MAC_TX_ENABLE | B_CR_MAC_RX_ENABLE);
  this->write16(R_CR, val16);

  uint32_t val32 = this->read32(R_TXDMA_OFFSET_CHK);
  val32 |= B_TXDMA_OFFSET_DROP_DATA_EN;
  this->write32(R_TXDMA_OFFSET_CHK, val32);
}

int8_t Rtl8188fu::cck_rssi_(uint8_t report) {
  const uint8_t lna_idx = static_cast<uint8_t>((report & 0xe0) >> 5);
  const uint8_t vga_idx = report & 0x1f;
  int rx_pwr_all = 0;

  switch (lna_idx) {
    case 7:
      rx_pwr_all = vga_idx <= 27 ? -100 + 2 * (27 - vga_idx) : -100;
      break;
    case 5:
      rx_pwr_all = -74 + 2 * (21 - vga_idx);
      break;
    case 3:
      rx_pwr_all = -60 + 2 * (20 - vga_idx);
      break;
    case 1:
      rx_pwr_all = -44 + 2 * (19 - vga_idx);
      break;
    default:
      break;
  }
  return static_cast<int8_t>(rx_pwr_all);
}

RtlChip *create_rtl8188fu(void *memory, ChipBus *bus, uint8_t out_endpoints) {
  static_assert(sizeof(Rtl8188fu) <= RTL_CHIP_OBJECT_MAX, "chip object too large");
  return new (memory) Rtl8188fu(bus, out_endpoints);
}

}

#endif
