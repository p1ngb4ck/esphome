// Tables after Linux rtl8xxxu, GPL-2.0-only: see NOTICE.md
#include "rtl_chip.h"

#ifdef USE_USB_WIFI

#include "rtl_regs.h"

#include "esphome/core/log.h"

#include <cstring>
#include <new>

namespace esphome::usb_wifi {

static const char *const TAG = "usb_wifi.8188e";

static const RegValue8 RTL8188E_MAC_INIT_TABLE[] = {
{0x026,0x41},{0x027,0x35},{0x040,0x00},{0x421,0x0f},{0x428,0x0a},{0x429,0x10},{0x430,0x00},
{0x431,0x01},{0x432,0x02},{0x433,0x04},{0x434,0x05},{0x435,0x06},{0x436,0x07},{0x437,0x08},
{0x438,0x00},{0x439,0x00},{0x43a,0x01},{0x43b,0x02},{0x43c,0x04},{0x43d,0x05},{0x43e,0x06},
{0x43f,0x07},{0x440,0x5d},{0x441,0x01},{0x442,0x00},{0x444,0x15},{0x445,0xf0},{0x446,0x0f},
{0x447,0x00},{0x458,0x41},{0x459,0xa8},{0x45a,0x72},{0x45b,0xb9},{0x460,0x66},{0x461,0x66},
{0x480,0x08},{0x4c8,0xff},{0x4c9,0x08},{0x4cc,0xff},{0x4cd,0xff},{0x4ce,0x01},{0x4d3,0x01},
{0x500,0x26},{0x501,0xa2},{0x502,0x2f},{0x503,0x00},{0x504,0x28},{0x505,0xa3},{0x506,0x5e},
{0x507,0x00},{0x508,0x2b},{0x509,0xa4},{0x50a,0x5e},{0x50b,0x00},{0x50c,0x4f},{0x50d,0xa4},
{0x50e,0x00},{0x50f,0x00},{0x512,0x1c},{0x514,0x0a},{0x516,0x0a},{0x525,0x4f},{0x550,0x10},
{0x551,0x10},{0x559,0x02},{0x55d,0xff},{0x605,0x30},{0x608,0x0e},{0x609,0x2a},{0x620,0xff},
{0x621,0xff},{0x622,0xff},{0x623,0xff},{0x624,0xff},{0x625,0xff},{0x626,0xff},{0x627,0xff},
{0x63c,0x08},{0x63d,0x08},{0x63e,0x0c},{0x63f,0x0c},{0x640,0x40},{0x652,0x20},{0x66e,0x05},
{0x700,0x21},{0x701,0x43},{0x702,0x65},{0x703,0x87},{0x708,0x21},{0x709,0x43},{0x70a,0x65},
{0x70b,0x87},{0xffff,0xff},
};

static const RegValue32 RTL8188EU_PHY_INIT_TABLE[] = {
{0x800,0x80040000},{0x804,0x00000003},{0x808,0x0000fc00},{0x80c,0x0000000a},{0x810,0x10001331},{0x814,0x020c3d10},{0x818,0x02200385},
{0x81c,0x00000000},{0x820,0x01000100},{0x824,0x00390204},{0x828,0x00000000},{0x82c,0x00000000},{0x830,0x00000000},{0x834,0x00000000},
{0x838,0x00000000},{0x83c,0x00000000},{0x840,0x00010000},{0x844,0x00000000},{0x848,0x00000000},{0x84c,0x00000000},{0x850,0x00000000},
{0x854,0x00000000},{0x858,0x569a11a9},{0x85c,0x01000014},{0x860,0x66f60110},{0x864,0x061f0649},{0x868,0x00000000},{0x86c,0x27272700},
{0x870,0x07000760},{0x874,0x25004000},{0x878,0x00000808},{0x87c,0x00000000},{0x880,0xb0000c1c},{0x884,0x00000001},{0x888,0x00000000},
{0x88c,0xccc000c0},{0x890,0x00000800},{0x894,0xfffffffe},{0x898,0x40302010},{0x89c,0x00706050},{0x900,0x00000000},{0x904,0x00000023},
{0x908,0x00000000},{0x90c,0x81121111},{0x910,0x00000002},{0x914,0x00000201},{0xa00,0x00d047c8},{0xa04,0x80ff800c},{0xa08,0x8c838300},
{0xa0c,0x2e7f120f},{0xa10,0x9500bb7e},{0xa14,0x1114d028},{0xa18,0x00881117},{0xa1c,0x89140f00},{0xa20,0x1a1b0000},{0xa24,0x090e1317},
{0xa28,0x00000204},{0xa2c,0x00d30000},{0xa70,0x101fbf00},{0xa74,0x00000007},{0xa78,0x00000900},{0xa7c,0x225b0606},{0xa80,0x218075b1},
{0xb2c,0x80000000},{0xc00,0x48071d40},{0xc04,0x03a05611},{0xc08,0x000000e4},{0xc0c,0x6c6c6c6c},{0xc10,0x08800000},{0xc14,0x40000100},
{0xc18,0x08800000},{0xc1c,0x40000100},{0xc20,0x00000000},{0xc24,0x00000000},{0xc28,0x00000000},{0xc2c,0x00000000},{0xc30,0x69e9ac47},
{0xc34,0x469652af},{0xc38,0x49795994},{0xc3c,0x0a97971c},{0xc40,0x1f7c403f},{0xc44,0x000100b7},{0xc48,0xec020107},{0xc4c,0x007f037f},
{0xc50,0x69553420},{0xc54,0x43bc0094},{0xc58,0x00013169},{0xc5c,0x00250492},{0xc60,0x00000000},{0xc64,0x7112848b},{0xc68,0x47c00bff},
{0xc6c,0x00000036},{0xc70,0x2c7f000d},{0xc74,0x020610db},{0xc78,0x0000001f},{0xc7c,0x00b91612},{0xc80,0x390000e4},{0xc84,0x21f60000},
{0xc88,0x40000100},{0xc8c,0x20200000},{0xc90,0x00091521},{0xc94,0x00000000},{0xc98,0x00121820},{0xc9c,0x00007f7f},{0xca0,0x00000000},
{0xca4,0x000300a0},{0xca8,0x00000000},{0xcac,0x00000000},{0xcb0,0x00000000},{0xcb4,0x00000000},{0xcb8,0x00000000},{0xcbc,0x28000000},
{0xcc0,0x00000000},{0xcc4,0x00000000},{0xcc8,0x00000000},{0xccc,0x00000000},{0xcd0,0x00000000},{0xcd4,0x00000000},{0xcd8,0x64b22427},
{0xcdc,0x00766932},{0xce0,0x00222222},{0xce4,0x00000000},{0xce8,0x37644302},{0xcec,0x2f97d40c},{0xd00,0x00000740},{0xd04,0x00020401},
{0xd08,0x0000907f},{0xd0c,0x20010201},{0xd10,0xa0633333},{0xd14,0x3333bc43},{0xd18,0x7a8f5b6f},{0xd2c,0xcc979975},{0xd30,0x00000000},
{0xd34,0x80608000},{0xd38,0x00000000},{0xd3c,0x00127353},{0xd40,0x00000000},{0xd44,0x00000000},{0xd48,0x00000000},{0xd4c,0x00000000},
{0xd50,0x6437140a},{0xd54,0x00000000},{0xd58,0x00000282},{0xd5c,0x30032064},{0xd60,0x4653de68},{0xd64,0x04518a3c},{0xd68,0x00002101},
{0xd6c,0x2a201c16},{0xd70,0x1812362e},{0xd74,0x322c2220},{0xd78,0x000e3c24},{0xe00,0x2d2d2d2d},{0xe04,0x2d2d2d2d},{0xe08,0x0390272d},
{0xe10,0x2d2d2d2d},{0xe14,0x2d2d2d2d},{0xe18,0x2d2d2d2d},{0xe1c,0x2d2d2d2d},{0xe28,0x00000000},{0xe30,0x1000dc1f},{0xe34,0x10008c1f},
{0xe38,0x02140102},{0xe3c,0x681604c2},{0xe40,0x01007c00},{0xe44,0x01004800},{0xe48,0xfb000000},{0xe4c,0x000028d1},{0xe50,0x1000dc1f},
{0xe54,0x10008c1f},{0xe58,0x02140102},{0xe5c,0x28160d05},{0xe60,0x00000048},{0xe68,0x001b25a4},{0xe6c,0x00c00014},{0xe70,0x00c00014},
{0xe74,0x01000014},{0xe78,0x01000014},{0xe7c,0x01000014},{0xe80,0x01000014},{0xe84,0x00c00014},{0xe88,0x01000014},{0xe8c,0x00c00014},
{0xed0,0x00c00014},{0xed4,0x00c00014},{0xed8,0x00c00014},{0xedc,0x00000014},{0xee0,0x00000014},{0xee8,0x21555448},{0xeec,0x01c00014},
{0xf14,0x00000003},{0xf4c,0x00000000},{0xf00,0x00000300},{0xffff,0xffffffff},
};

static const RegValue32 RTL8188E_AGC_TABLE[] = {
{0xc78,0xfb000001},{0xc78,0xfb010001},{0xc78,0xfb020001},{0xc78,0xfb030001},{0xc78,0xfb040001},{0xc78,0xfb050001},{0xc78,0xfa060001},
{0xc78,0xf9070001},{0xc78,0xf8080001},{0xc78,0xf7090001},{0xc78,0xf60a0001},{0xc78,0xf50b0001},{0xc78,0xf40c0001},{0xc78,0xf30d0001},
{0xc78,0xf20e0001},{0xc78,0xf10f0001},{0xc78,0xf0100001},{0xc78,0xef110001},{0xc78,0xee120001},{0xc78,0xed130001},{0xc78,0xec140001},
{0xc78,0xeb150001},{0xc78,0xea160001},{0xc78,0xe9170001},{0xc78,0xe8180001},{0xc78,0xe7190001},{0xc78,0xe61a0001},{0xc78,0xe51b0001},
{0xc78,0xe41c0001},{0xc78,0xe31d0001},{0xc78,0xe21e0001},{0xc78,0xe11f0001},{0xc78,0x8a200001},{0xc78,0x89210001},{0xc78,0x88220001},
{0xc78,0x87230001},{0xc78,0x86240001},{0xc78,0x85250001},{0xc78,0x84260001},{0xc78,0x83270001},{0xc78,0x82280001},{0xc78,0x6b290001},
{0xc78,0x6a2a0001},{0xc78,0x692b0001},{0xc78,0x682c0001},{0xc78,0x672d0001},{0xc78,0x662e0001},{0xc78,0x652f0001},{0xc78,0x64300001},
{0xc78,0x63310001},{0xc78,0x62320001},{0xc78,0x61330001},{0xc78,0x46340001},{0xc78,0x45350001},{0xc78,0x44360001},{0xc78,0x43370001},
{0xc78,0x42380001},{0xc78,0x41390001},{0xc78,0x403a0001},{0xc78,0x403b0001},{0xc78,0x403c0001},{0xc78,0x403d0001},{0xc78,0x403e0001},
{0xc78,0x403f0001},{0xc78,0xfb400001},{0xc78,0xfb410001},{0xc78,0xfb420001},{0xc78,0xfb430001},{0xc78,0xfb440001},{0xc78,0xfb450001},
{0xc78,0xfb460001},{0xc78,0xfb470001},{0xc78,0xfb480001},{0xc78,0xfa490001},{0xc78,0xf94a0001},{0xc78,0xf84b0001},{0xc78,0xf74c0001},
{0xc78,0xf64d0001},{0xc78,0xf54e0001},{0xc78,0xf44f0001},{0xc78,0xf3500001},{0xc78,0xf2510001},{0xc78,0xf1520001},{0xc78,0xf0530001},
{0xc78,0xef540001},{0xc78,0xee550001},{0xc78,0xed560001},{0xc78,0xec570001},{0xc78,0xeb580001},{0xc78,0xea590001},{0xc78,0xe95a0001},
{0xc78,0xe85b0001},{0xc78,0xe75c0001},{0xc78,0xe65d0001},{0xc78,0xe55e0001},{0xc78,0xe45f0001},{0xc78,0xe3600001},{0xc78,0xe2610001},
{0xc78,0xc3620001},{0xc78,0xc2630001},{0xc78,0xc1640001},{0xc78,0x8b650001},{0xc78,0x8a660001},{0xc78,0x89670001},{0xc78,0x88680001},
{0xc78,0x87690001},{0xc78,0x866a0001},{0xc78,0x856b0001},{0xc78,0x846c0001},{0xc78,0x676d0001},{0xc78,0x666e0001},{0xc78,0x656f0001},
{0xc78,0x64700001},{0xc78,0x63710001},{0xc78,0x62720001},{0xc78,0x61730001},{0xc78,0x60740001},{0xc78,0x46750001},{0xc78,0x45760001},
{0xc78,0x44770001},{0xc78,0x43780001},{0xc78,0x42790001},{0xc78,0x417a0001},{0xc78,0x407b0001},{0xc78,0x407c0001},{0xc78,0x407d0001},
{0xc78,0x407e0001},{0xc78,0x407f0001},{0xc50,0x69553422},{0xc50,0x69553420},{0xffff,0xffffffff},
};

static const RfValue RTL8188EU_RADIOA_INIT_TABLE[] = {
{0x00,0x00030000},{0x08,0x00084000},{0x18,0x00000407},{0x19,0x00000012},{0x1e,0x00080009},{0x1f,0x00000880},{0x2f,0x0001a060},
{0x3f,0x00000000},{0x42,0x000060c0},{0x57,0x000d0000},{0x58,0x000be180},{0x67,0x00001552},{0x83,0x00000000},{0xb0,0x000ff8fc},
{0xb1,0x00054400},{0xb2,0x000ccc19},{0xb4,0x00043003},{0xb6,0x0004953e},{0xb7,0x0001c718},{0xb8,0x000060ff},{0xb9,0x00080001},
{0xba,0x00040000},{0xbb,0x00000400},{0xbf,0x000c0000},{0xc2,0x00002400},{0xc3,0x00000009},{0xc4,0x00040c91},{0xc5,0x00099999},
{0xc6,0x000000a3},{0xc7,0x00088820},{0xc8,0x00076c06},{0xc9,0x00000000},{0xca,0x00080000},{0xdf,0x00000180},{0xef,0x000001a0},
{0x51,0x0006b27d},{0x52,0x0007e49d},{0x53,0x00000073},{0x56,0x00051ff3},{0x35,0x00000086},{0x35,0x00000186},{0x35,0x00000286},
{0x36,0x00001c25},{0x36,0x00009c25},{0x36,0x00011c25},{0x36,0x00019c25},{0xb6,0x00048538},{0x18,0x00000c07},{0x5a,0x0004bd00},
{0x19,0x000739d0},{0x34,0x0000adf3},{0x34,0x00009df0},{0x34,0x00008ded},{0x34,0x00007dea},{0x34,0x00006de7},{0x34,0x000054ee},
{0x34,0x000044eb},{0x34,0x000034e8},{0x34,0x0000246b},{0x34,0x00001468},{0x34,0x0000006d},{0x00,0x00030159},{0x84,0x00068200},
{0x86,0x000000ce},{0x87,0x00048a00},{0x8e,0x00065540},{0x8f,0x00088000},{0xef,0x000020a0},{0x3b,0x000f02b0},{0x3b,0x000ef7b0},
{0x3b,0x000d4fb0},{0x3b,0x000cf060},{0x3b,0x000b0090},{0x3b,0x000a0080},{0x3b,0x00090080},{0x3b,0x0008f780},{0x3b,0x000722b0},
{0x3b,0x0006f7b0},{0x3b,0x00054fb0},{0x3b,0x0004f060},{0x3b,0x00030090},{0x3b,0x00020080},{0x3b,0x00010080},{0x3b,0x0000f780},
{0xef,0x000000a0},{0x00,0x00010159},{0x18,0x0000f407},{0xFE,0x00000000},{0xFE,0x00000000},{0x1F,0x00080003},{0xFE,0x00000000},
{0xFE,0x00000000},{0x1E,0x00000001},{0x1F,0x00080000},{0x00,0x00033e60},{0xff,0xffffffff},
};

static constexpr size_t TX_DESC_SIZE = 32;
static constexpr size_t RX_DESC_SIZE = 24;
static constexpr uint16_t EFUSE_ID = 0x8129;
static constexpr size_t EFUSE_TX_POWER_A = 0x10;
static constexpr size_t EFUSE_XTAL_K = 0xb9;
static constexpr size_t EFUSE_MAC = 0xd7;
static constexpr uint8_t CUT_I = 8;
static constexpr uint8_t MACID_ROLE_AP = 2;
static constexpr uint8_t RATESIZE = 28;
static constexpr uint8_t PERENTRY = 23;
static constexpr uint8_t RETRYSIZE = 5;
static constexpr size_t TX_RPT2_ITEM_SIZE = 8;
static constexpr uint8_t DESC_RATE_11M = 0x03;
static constexpr uint8_t DESC_RATE_48M = 0x0a;
static constexpr uint8_t DESC_RATE_54M = 0x0b;
static constexpr uint8_t DESC_RATE_MCS5 = 0x11;
static constexpr uint8_t DESC_RATE_MCS7 = 0x13;
static constexpr uint8_t DESC_RATE_MCS13 = 0x19;

static const uint8_t RETRY_PENALTY[PERENTRY][RETRYSIZE + 1] = {
    {5, 4, 3, 2, 0, 3},      {6, 5, 4, 3, 0, 4},      {6, 5, 4, 2, 0, 4},      {8, 7, 6, 4, 0, 6},
    {10, 9, 8, 6, 0, 8},     {10, 9, 8, 4, 0, 8},     {10, 9, 8, 2, 0, 8},     {10, 9, 8, 0, 0, 8},
    {18, 17, 16, 8, 0, 16},  {26, 25, 24, 16, 0, 24}, {34, 33, 32, 24, 0, 32}, {34, 31, 28, 20, 0, 32},
    {34, 31, 27, 18, 0, 32}, {34, 31, 26, 16, 0, 32}, {34, 30, 22, 16, 0, 32}, {34, 30, 24, 16, 0, 32},
    {49, 46, 40, 16, 0, 48}, {49, 45, 32, 0, 0, 48},  {49, 45, 22, 18, 0, 48}, {49, 40, 24, 16, 0, 48},
    {49, 32, 18, 12, 0, 48}, {49, 22, 18, 14, 0, 48}, {49, 16, 16, 0, 0, 48},
};
static const uint8_t PT_PENALTY[RETRYSIZE + 1] = {34, 31, 30, 24, 0, 32};
static const uint8_t RETRY_PENALTY_IDX[2][RATESIZE] = {
    {4, 4, 4, 5, 4, 4, 5, 7, 7, 7, 8, 0x0a, 4, 4, 4, 4, 6, 0x0a, 0x0b, 0x0d, 5, 5, 7, 7, 8, 0x0b, 0x0d, 0x0f},
    {0x0a, 0x0a, 0x0b, 0x0c, 0x0a, 0x0a, 0x0b, 0x0c, 0x0d, 0x10, 0x13, 0x13, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x11, 0x13, 0x13,
     9, 9, 9, 9, 0x0c, 0x0e, 0x11, 0x13},
};
static const uint8_t RETRY_PENALTY_UP_IDX[RATESIZE] = {0x0c, 0x0d, 0x0d, 0x0f, 0x0d, 0x0e, 0x0f, 0x0f, 0x10, 0x12,
                                                       0x13, 0x14, 0x0f, 0x10, 0x10, 0x12, 0x12, 0x13, 0x14, 0x15,
                                                       0x11, 0x11, 0x12, 0x13, 0x13, 0x13, 0x14, 0x15};
static const uint8_t RSSI_THRESHOLD[RATESIZE] = {0,    0,    0,    0,    0,    0,    0,    0,    0, 0x24,
                                                 0x26, 0x2a, 0x18, 0x1a, 0x1d, 0x1f, 0x21, 0x27, 0x29, 0x2a,
                                                 0,    0,    0,    0x1f, 0x23, 0x28, 0x2a, 0x2c};
static const uint16_t N_THRESHOLD_HIGH[RATESIZE] = {4,  4,   8,   16,  24,  36,  48,  72,  96,  144, 192,  216,  60,   80,
                                                    100, 160, 240, 400, 600, 800, 300, 320, 480, 720, 1000, 1200, 1600, 2000};
static const uint16_t N_THRESHOLD_LOW[RATESIZE] = {2,  2,  4,  8,   12,  18,  24,  36,  48,  72,  96,  108, 30,  40,
                                                   50, 80, 120, 200, 300, 400, 150, 160, 240, 360, 500, 600, 800, 1000};
static const uint8_t DROPPING_NECESSARY[RATESIZE] = {1, 1, 1, 1, 1, 2, 3, 4, 5, 6, 7, 8, 1, 2,
                                                     3, 4, 5, 6, 7, 8, 5, 6, 7, 8, 9, 10, 11, 12};
static const uint8_t PENDING_FOR_RATE_UP_FAIL[5] = {2, 10, 24, 40, 60};
static const uint16_t DYNAMIC_TX_RPT_TIMING[6] = {0x186a, 0x30d4, 0x493e, 0x61a8, 0x7a12, 0x927c};

enum : uint8_t { DEFAULT_TIMING = 0, INCREASE_TIMING, DECREASE_TIMING };

struct RaInfo {
  uint8_t rate_id;
  uint32_t rate_mask;
  uint32_t ra_use_rate;
  uint8_t rate_sgi;
  uint8_t rssi_sta_ra;
  uint8_t pre_rssi_sta_ra;
  uint8_t sgi_enable;
  uint8_t decision_rate;
  uint8_t pre_rate;
  uint8_t highest_rate;
  uint8_t lowest_rate;
  uint32_t nsc_up;
  uint32_t nsc_down;
  uint32_t total;
  uint16_t retry[5];
  uint16_t drop;
  uint16_t rpt_time;
  uint16_t pre_min_rpt_time;
  uint8_t dynamic_tx_rpt_timing_counter;
  uint8_t ra_waiting_counter;
  uint8_t ra_pending_counter;
  uint8_t ra_drop_after_down;
  uint8_t pt_try_state;
  uint8_t pt_stage;
  uint8_t pt_stop_count;
  uint8_t pt_pre_rate;
  uint8_t pt_pre_rssi;
  uint8_t pt_mode_ss;
  uint8_t ra_stage;
  uint8_t pt_smooth_factor;
};

static void set_tx_rpt_timing(RaInfo &ra, uint8_t timing) {
  uint8_t idx;
  for (idx = 0; idx < 5; idx++) {
    if (DYNAMIC_TX_RPT_TIMING[idx] == ra.rpt_time)
      break;
  }
  if (timing == DEFAULT_TIMING) {
    idx = 0;
  } else if (timing == INCREASE_TIMING) {
    if (idx < 5)
      idx++;
  } else if (timing == DECREASE_TIMING) {
    if (idx > 0)
      idx--;
  }
  ra.rpt_time = DYNAMIC_TX_RPT_TIMING[idx];
}

static void rate_down(RaInfo &ra) {
  uint8_t rate_id = ra.pre_rate;
  const uint8_t lowest_rate = ra.lowest_rate;
  const uint8_t highest_rate = ra.highest_rate;

  if (rate_id > highest_rate) {
    rate_id = highest_rate;
  } else if (ra.rate_sgi) {
    ra.rate_sgi = 0;
  } else if (rate_id > lowest_rate) {
    if (rate_id > 0) {
      for (int8_t i = static_cast<int8_t>(rate_id - 1); i >= static_cast<int8_t>(lowest_rate); i--) {
        if (ra.ra_use_rate & (1u << i)) {
          rate_id = static_cast<uint8_t>(i);
          break;
        }
      }
    }
  } else if (rate_id <= lowest_rate) {
    rate_id = lowest_rate;
  }

  if (ra.ra_waiting_counter == 1) {
    ra.ra_waiting_counter++;
    ra.ra_pending_counter++;
  } else if (ra.ra_waiting_counter > 1) {
    ra.ra_waiting_counter = 0;
    ra.ra_pending_counter = 0;
  }
  if (ra.ra_pending_counter >= 4)
    ra.ra_pending_counter = 4;
  ra.ra_drop_after_down = 1;
  ra.decision_rate = rate_id;
  set_tx_rpt_timing(ra, DECREASE_TIMING);
}

static void rate_up(RaInfo &ra) {
  uint8_t rate_id = ra.pre_rate;
  const uint8_t highest_rate = ra.highest_rate;
  bool finished = false;

  if (ra.ra_waiting_counter == 1) {
    ra.ra_waiting_counter = 0;
    ra.ra_pending_counter = 0;
  } else if (ra.ra_waiting_counter > 1) {
    ra.pre_rssi_sta_ra = ra.rssi_sta_ra;
    finished = true;
  }

  if (!finished) {
    set_tx_rpt_timing(ra, DEFAULT_TIMING);
    if (rate_id < highest_rate) {
      for (uint8_t i = rate_id + 1; i <= highest_rate; i++) {
        if (ra.ra_use_rate & (1u << i)) {
          rate_id = i;
          break;
        }
      }
    } else if (rate_id == highest_rate) {
      if (ra.sgi_enable && !ra.rate_sgi) {
        ra.rate_sgi = 1;
      } else if (!ra.sgi_enable) {
        ra.rate_sgi = 0;
      }
    } else {
      rate_id = highest_rate;
    }
  }

  if (ra.ra_waiting_counter == (4 + PENDING_FOR_RATE_UP_FAIL[ra.ra_pending_counter])) {
    ra.ra_waiting_counter = 0;
  } else {
    ra.ra_waiting_counter++;
  }
  ra.decision_rate = rate_id;
}

static void reset_ra_counter(RaInfo &ra) {
  const uint8_t rate_id = ra.decision_rate;
  ra.nsc_up = (N_THRESHOLD_HIGH[rate_id] + N_THRESHOLD_LOW[rate_id]) >> 1;
  ra.nsc_down = (N_THRESHOLD_HIGH[rate_id] + N_THRESHOLD_LOW[rate_id]) >> 1;
}

static void rate_decision(RaInfo &ra) {
  if (ra.total == 0)
    return;
  if (ra.ra_drop_after_down) {
    ra.ra_drop_after_down--;
    reset_ra_counter(ra);
    return;
  }

  if (ra.rssi_sta_ra < (ra.pre_rssi_sta_ra - 3) || ra.rssi_sta_ra > (ra.pre_rssi_sta_ra + 3)) {
    ra.pre_rssi_sta_ra = ra.rssi_sta_ra;
    ra.ra_waiting_counter = 0;
    ra.ra_pending_counter = 0;
  }

  const uint8_t rate_id = ra.pre_rate > ra.highest_rate ? ra.highest_rate : ra.pre_rate;

  const uint8_t penalty_id1 =
      ra.rssi_sta_ra > RSSI_THRESHOLD[rate_id] ? RETRY_PENALTY_IDX[0][rate_id] : RETRY_PENALTY_IDX[1][rate_id];

  for (int i = 0; i < 5; i++)
    ra.nsc_down += ra.retry[i] * RETRY_PENALTY[penalty_id1][i];

  if (ra.nsc_down > (ra.total * RETRY_PENALTY[penalty_id1][5])) {
    ra.nsc_down -= ra.total * RETRY_PENALTY[penalty_id1][5];
  } else {
    ra.nsc_down = 0;
  }

  const uint8_t penalty_id2 = RETRY_PENALTY_UP_IDX[rate_id];

  for (int i = 0; i < 5; i++)
    ra.nsc_up += ra.retry[i] * RETRY_PENALTY[penalty_id2][i];

  if (ra.nsc_up > (ra.total * RETRY_PENALTY[penalty_id2][5])) {
    ra.nsc_up -= ra.total * RETRY_PENALTY[penalty_id2][5];
  } else {
    ra.nsc_up = 0;
  }

  if (ra.nsc_down < N_THRESHOLD_LOW[rate_id] || ra.drop > DROPPING_NECESSARY[rate_id]) {
    rate_down(ra);
  } else if (ra.nsc_up > N_THRESHOLD_HIGH[rate_id]) {
    rate_up(ra);
  }

  if (ra.decision_rate == ra.pre_rate) {
    ra.dynamic_tx_rpt_timing_counter++;
  } else {
    ra.dynamic_tx_rpt_timing_counter = 0;
  }

  if (ra.dynamic_tx_rpt_timing_counter >= 4) {
    set_tx_rpt_timing(ra, INCREASE_TIMING);
    ra.dynamic_tx_rpt_timing_counter = 0;
  }

  ra.pre_rate = ra.decision_rate;
  reset_ra_counter(ra);
}

static void power_training_try_state(RaInfo &ra) {
  ra.pt_try_state = 0;
  switch (ra.pt_mode_ss) {
    case 3:
      if (ra.decision_rate >= DESC_RATE_MCS13)
        ra.pt_try_state = 1;
      break;
    case 2:
      if (ra.decision_rate >= DESC_RATE_MCS5)
        ra.pt_try_state = 1;
      break;
    case 1:
      if (ra.decision_rate >= DESC_RATE_48M)
        ra.pt_try_state = 1;
      break;
    case 0:
      if (ra.decision_rate >= DESC_RATE_11M)
        ra.pt_try_state = 1;
      break;
    default:
      break;
  }

  if (ra.rssi_sta_ra < 48) {
    ra.pt_stage = 0;
  } else if (ra.pt_try_state == 1) {
    if ((ra.pt_stop_count >= 10) || (ra.pt_pre_rssi > ra.rssi_sta_ra + 5) || (ra.pt_pre_rssi < ra.rssi_sta_ra - 5) ||
        (ra.decision_rate != ra.pt_pre_rate)) {
      if (ra.pt_stage == 0) {
        ra.pt_stage = 1;
      } else if (ra.pt_stage == 1) {
        ra.pt_stage = 3;
      } else {
        ra.pt_stage = 5;
      }
      ra.pt_pre_rssi = ra.rssi_sta_ra;
      ra.pt_stop_count = 0;
    } else {
      ra.ra_stage = 0;
      ra.pt_stop_count++;
    }
  } else {
    ra.pt_stage = 0;
    ra.ra_stage = 0;
  }

  ra.pt_pre_rate = ra.decision_rate;
  ra.pt_stage = 0;
  ra.ra_stage = 0;
  ra.pt_stop_count = 0;
}

static void power_training_decision(RaInfo &ra) {
  uint32_t numsc = 0;
  const uint32_t num_total = ra.total * PT_PENALTY[5];
  uint8_t j;
  for (j = 0; j <= 4; j++) {
    numsc += ra.retry[j] * PT_PENALTY[j];
    if (numsc > num_total)
      break;
  }

  j >>= 1;
  uint8_t temp_stage = (ra.pt_stage + 1) >> 1;
  uint8_t stage_id = temp_stage > j ? temp_stage - j : 0;

  ra.pt_smooth_factor = (ra.pt_smooth_factor >> 1) + (ra.pt_smooth_factor >> 2) + stage_id * 16 + 2;
  if (ra.pt_smooth_factor > 192)
    ra.pt_smooth_factor = 192;
  stage_id = ra.pt_smooth_factor >> 6;
  temp_stage = stage_id * 2;
  if (temp_stage != 0)
    temp_stage--;
  if (ra.drop > 3)
    temp_stage = 0;
  ra.pt_stage = temp_stage;
}

static void arfb_refresh(RaInfo &ra) {
  ra.ra_use_rate = ra.rate_mask;
  ra.highest_rate = 0;
  ra.lowest_rate = 0;
  if (ra.ra_use_rate) {
    for (int8_t i = RATESIZE; i >= 0; i--) {
      if (ra.ra_use_rate & (1u << i)) {
        ra.highest_rate = static_cast<uint8_t>(i);
        break;
      }
    }
    for (int8_t i = 0; i < RATESIZE; i++) {
      if (ra.ra_use_rate & (1u << i)) {
        ra.lowest_rate = static_cast<uint8_t>(i);
        break;
      }
    }
  }
  if (ra.highest_rate > DESC_RATE_MCS7) {
    ra.pt_mode_ss = 3;
  } else if (ra.highest_rate > DESC_RATE_54M) {
    ra.pt_mode_ss = 2;
  } else if (ra.highest_rate > DESC_RATE_11M) {
    ra.pt_mode_ss = 1;
  } else {
    ra.pt_mode_ss = 0;
  }
}

class Rtl8188eu final : public RtlChip {
 public:
  Rtl8188eu(ChipBus *bus, uint8_t out_endpoints) : RtlChip(bus, out_endpoints) {
    this->mac_table_ = RTL8188E_MAC_INIT_TABLE;
    this->total_page_num_ = 0xa9;
    this->page_num_hi_ = 0x29;
    this->page_num_lo_ = 0x1c;
    this->page_num_norm_ = 0x1c;
    this->last_llt_entry_ = 175;
    this->trxff_boundary_ = 0x25ff;
    this->write_block_size_ = 196;
    this->adda_1t_init_ = 0x0b1b25a0;
    this->adda_1t_path_on_ = 0x0bdb25a0;
    this->pbp_rx_ = B_PBP_PAGE_SIZE_128;
    this->pbp_tx_ = B_PBP_PAGE_SIZE_128;
    this->has_tx_report_ = true;
    this->init_reg_pkt_life_time_ = true;
    this->gen2_thermal_meter_ = true;
  }

  const char *firmware_name() const override { return "rtl8188eufw.bin"; }
  const char *name() const override { return "RTL8188EU"; }
  size_t tx_desc_size() const override { return TX_DESC_SIZE; }
  size_t rx_desc_size() const override { return RX_DESC_SIZE; }
  void fill_tx_desc(uint8_t *desc, const TxFrameInfo &info) override {
    this->fill_tx_desc_v3_(desc, info, this->ra_.decision_rate, this->ra_.pt_stage, this->ra_.rate_sgi != 0);
  }
  size_t parse_rx_desc(const uint8_t *buffer, size_t length, RxFrame &frame) override {
    return this->parse_rx_desc16_(buffer, length, frame);
  }
  void handle_tx_report(const uint8_t *report, size_t length, bool valid) override;

 protected:
  bool identify_chip_() override;
  bool parse_efuse_(const uint8_t *map) override;
  bool power_on_() override;
  void init_phy_bb_chip_() override;
  bool init_phy_rf_chip_() override { return this->init_phy_rf_(RTL8188EU_RADIOA_INIT_TABLE, RfPath::A); }
  void phy_iq_calibrate_() override;
  void enable_rf_() override;
  void set_tx_power_(uint8_t channel, bool ht40) override;
  void usb_quirks_() override;
  void config_channel_(uint8_t channel, bool ht) override;
  void reset_8051_() override;
  bool llt_init_() override { return this->init_llt_table_(); }
  void init_aggregation_() override;
  void set_crystal_cap_(uint8_t crystal_cap) override {
    this->set_crystal_cap_field_(R_AFE_XTAL_CTRL, 0x007e0000, 0x0001f800, crystal_cap);
  }
  void update_rate_mask_(uint32_t mask, uint8_t rate_id, bool sgi, bool ht40) override;
  void report_connect_(bool connect) override { this->gen2_report_connect_(0, MACID_ROLE_AP, connect); }
  void report_rssi_(uint8_t rssi) override { this->ra_.rssi_sta_ra = rssi; }
  int8_t cck_rssi_(uint8_t report) override;
  void init_done_() override;

 private:
  int iqk_path_a_();
  int rx_iqk_path_a_();
  void iqcalibrate_(int result[][8], int t);
  void fsm_iqk_set_(uint32_t value);

  uint8_t cck_a_[6]{};
  uint8_t ht40_a_[5]{};
  RaInfo ra_{};
};

bool Rtl8188eu::identify_chip_() {
  this->rtl_chip_ = RtlId::R8188E;
  this->rf_paths_ = 1;
  this->rx_paths_ = 1;
  this->tx_paths_ = 1;

  const uint32_t sys_cfg = this->read32(R_SYS_CFG);
  this->chip_cut_ = static_cast<uint8_t>((sys_cfg & B_SYS_CFG_CHIP_VERSION_MASK) >> 12);
  if (sys_cfg & B_SYS_CFG_TRP_VAUX_EN) {
    ESP_LOGE(TAG, "Unsupported test chip");
    return false;
  }
  if (this->chip_cut_ == CUT_I) {
    ESP_LOGE(TAG, "RTL8188EU cut I is not supported");
    return false;
  }
  this->vendor_umc_ = (sys_cfg & B_SYS_CFG_VENDOR_ID) != 0;
  return this->config_endpoints_no_sie_() && !this->failed_;
}

void Rtl8188eu::config_channel_(uint8_t channel, bool ht) {
  uint8_t opmode = this->read8(R_BW_OPMODE);
  opmode |= B_BW_OPMODE_20MHZ;
  this->write8(R_BW_OPMODE, opmode);

  uint32_t val32 = this->read32(R_FPGA0_RF_MODE);
  val32 &= ~B_FPGA_RF_MODE;
  this->write32(R_FPGA0_RF_MODE, val32);

  val32 = this->read32(R_FPGA1_RF_MODE);
  val32 &= ~B_FPGA_RF_MODE;
  this->write32(R_FPGA1_RF_MODE, val32);

  val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_MODE_AG);
  val32 &= ~B_MODE_AG_CHANNEL_MASK;
  val32 |= channel;
  this->write_rfreg(RfPath::A, B_RF6052_REG_MODE_AG, val32);

  val32 = this->read_rfreg(RfPath::A, B_RF6052_REG_MODE_AG);
  val32 &= ~B_MODE_AG_BW_MASK;
  val32 |= B_MODE_AG_BW_20MHZ_8723B;
  this->write_rfreg(RfPath::A, B_RF6052_REG_MODE_AG, val32);
}

void Rtl8188eu::init_aggregation_() {
  uint8_t usb_spec = this->read8(R_USB_SPECIAL_OPTION);
  usb_spec &= static_cast<uint8_t>(~B_USB_SPEC_USB_AGG_ENABLE);
  this->write8(R_USB_SPECIAL_OPTION, usb_spec);

  uint8_t agg_ctrl = this->read8(R_TRXDMA_CTRL);
  agg_ctrl &= static_cast<uint8_t>(~B_TRXDMA_CTRL_RXDMA_AGG_EN);
  this->write8(R_TRXDMA_CTRL, agg_ctrl);
}

bool Rtl8188eu::parse_efuse_(const uint8_t *map) {
  if (static_cast<uint16_t>(map[0] | (map[1] << 8)) != EFUSE_ID)
    return false;
  std::memcpy(this->mac_, map + EFUSE_MAC, sizeof(this->mac_));
  std::memcpy(this->cck_a_, map + EFUSE_TX_POWER_A, sizeof(this->cck_a_));
  std::memcpy(this->ht40_a_, map + EFUSE_TX_POWER_A + sizeof(this->cck_a_), sizeof(this->ht40_a_));
  this->default_crystal_cap_ = map[EFUSE_XTAL_K] & 0x3f;
  return true;
}

void Rtl8188eu::reset_8051_() {
  uint16_t sys_func = this->read16(R_SYS_FUNC);
  sys_func &= ~B_SYS_FUNC_CPU_ENABLE;
  this->write16(R_SYS_FUNC, sys_func);
  sys_func |= B_SYS_FUNC_CPU_ENABLE;
  this->write16(R_SYS_FUNC, sys_func);
}

void Rtl8188eu::init_phy_bb_chip_() {
  uint16_t val16 = this->read16(R_SYS_FUNC);
  val16 |= B_SYS_FUNC_BB_GLB_RSTN | B_SYS_FUNC_BBRSTB | B_SYS_FUNC_DIO_RF;
  this->write16(R_SYS_FUNC, val16);

  this->write8(R_RF_CTRL, B_RF_ENABLE | B_RF_RSTB | B_RF_SDMRSTB);

  this->write8(R_SYS_FUNC, B_SYS_FUNC_USBA | B_SYS_FUNC_USBD | B_SYS_FUNC_BB_GLB_RSTN | B_SYS_FUNC_BBRSTB);

  this->init_phy_regs_(RTL8188EU_PHY_INIT_TABLE);
  this->init_phy_regs_(RTL8188E_AGC_TABLE);
}

void Rtl8188eu::fsm_iqk_set_(uint32_t value) {
  uint32_t val32 = this->read32(R_FPGA0_IQK);
  val32 = (val32 & 0x000000ff) | (value << 8);
  this->write32(R_FPGA0_IQK, val32);
}

int Rtl8188eu::iqk_path_a_() {
  int result = 0;
  this->write32(R_TX_IQK_TONE_A, 0x10008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x30008c1c);
  this->write32(R_TX_IQK_PI_A, 0x8214032a);
  this->write32(R_RX_IQK_PI_A, 0x28160000);
  this->write32(R_IQK_AGC_RSP, 0x00462911);
  this->write32(R_IQK_AGC_PTS, 0xf9000000);
  this->write32(R_IQK_AGC_PTS, 0xf8000000);
  this->delay_ms(10);
  const uint32_t reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_e94 = this->read32(R_TX_POWER_BEFORE_IQK_A);
  const uint32_t reg_e9c = this->read32(R_TX_POWER_AFTER_IQK_A);
  if (!(reg_eac & (1u << 28)) && ((reg_e94 & 0x03ff0000) != 0x01420000) && ((reg_e9c & 0x03ff0000) != 0x00420000))
    result |= 0x01;
  return result;
}

int Rtl8188eu::rx_iqk_path_a_() {
  int result = 0;
  this->fsm_iqk_set_(0);
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, 0x800a0);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0xf117b);
  this->fsm_iqk_set_(0x808000);
  this->write32(R_TX_IQK, 0x01007c00);
  this->write32(R_RX_IQK, 0x81004800);
  this->write32(R_TX_IQK_TONE_A, 0x10008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x30008c1c);
  this->write32(R_TX_IQK_PI_A, 0x82160804);
  this->write32(R_RX_IQK_PI_A, 0x28160000);
  this->write32(R_IQK_AGC_RSP, 0x0046a911);
  this->write32(R_IQK_AGC_PTS, 0xf9000000);
  this->write32(R_IQK_AGC_PTS, 0xf8000000);
  this->delay_ms(10);
  uint32_t reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_e94 = this->read32(R_TX_POWER_BEFORE_IQK_A);
  const uint32_t reg_e9c = this->read32(R_TX_POWER_AFTER_IQK_A);
  if (!(reg_eac & (1u << 28)) && ((reg_e94 & 0x03ff0000) != 0x01420000) && ((reg_e9c & 0x03ff0000) != 0x00420000)) {
    result |= 0x01;
  } else {
    return result;
  }
  const uint32_t val32 = 0x80007c00 | (reg_e94 & 0x03ff0000) | ((reg_e9c >> 16) & 0x03ff);
  this->write32(R_TX_IQK, val32);
  this->fsm_iqk_set_(0);
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, 0x800a0);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0xf7ffa);
  this->fsm_iqk_set_(0x808000);
  this->write32(R_RX_IQK, 0x01004800);
  this->write32(R_TX_IQK_TONE_A, 0x30008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x10008c1c);
  this->write32(R_TX_IQK_PI_A, 0x82160c05);
  this->write32(R_RX_IQK_PI_A, 0x28160c05);
  this->write32(R_IQK_AGC_RSP, 0x0046a911);
  this->write32(R_IQK_AGC_PTS, 0xf9000000);
  this->write32(R_IQK_AGC_PTS, 0xf8000000);
  this->delay_ms(10);
  reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_ea4 = this->read32(R_RX_POWER_BEFORE_IQK_A_2);
  if (!(reg_eac & (1u << 27)) && ((reg_ea4 & 0x03ff0000) != 0x01320000) && ((reg_eac & 0x03ff0000) != 0x00360000))
    result |= 0x02;
  return result;
}

void Rtl8188eu::iqcalibrate_(int result[][8], int t) {
  static const uint16_t ADDA[16] = {R_FPGA0_XCD_SWITCH_CTRL, R_BLUETOOTH, R_RX_WAIT_CCA, R_TX_CCK_RFON,
                                    R_TX_CCK_BBON, R_TX_OFDM_RFON, R_TX_OFDM_BBON, R_TX_TO_RX,
                                    R_TX_TO_TX, R_RX_CCK, R_RX_OFDM, R_RX_WAIT_RIFS,
                                    R_RX_TO_RX, R_STANDBY, R_SLEEP, R_PMPD_ANAEN};
  static const uint16_t MAC[4] = {R_TXPAUSE, R_BEACON_CTRL, R_BEACON_CTRL_1, R_GPIO_MUXCFG};
  static const uint16_t BB[9] = {R_OFDM0_TRX_PATH_ENABLE, R_OFDM0_TR_MUX_PAR, R_FPGA0_XCD_RF_SW_CTRL,
                                 R_CONFIG_ANT_A, R_CONFIG_ANT_B, R_FPGA0_XAB_RF_SW_CTRL,
                                 R_FPGA0_XA_RF_INT_OE, R_FPGA0_XB_RF_INT_OE, R_CCK0_AFE_SETTING};
  const int retry = 2;
  uint32_t val32;

  if (t == 0) {
    this->save_regs_(ADDA, this->adda_backup_, 16);
    this->save_mac_regs_(MAC, this->mac_backup_);
    this->save_regs_(BB, this->bb_backup_, 9);
  }

  this->path_adda_on_(ADDA, true);

  if (t == 0) {
    val32 = this->read32(R_FPGA0_XA_HSSI_PARM1);
    this->pi_enabled_ = (val32 & B_FPGA0_HSSI_PARM1_PI) != 0;
  }

  if (!this->pi_enabled_) {
    this->write32(R_FPGA0_XA_HSSI_PARM1, 0x01000100);
    this->write32(R_FPGA0_XB_HSSI_PARM1, 0x01000100);
  }

  this->mac_calibration_(MAC, this->mac_backup_);

  val32 = this->read32(R_CCK0_AFE_SETTING);
  val32 = (val32 & ~0x0f000000u) | 0x0f000000u;
  this->write32(R_CCK0_AFE_SETTING, val32);

  this->write32(R_OFDM0_TRX_PATH_ENABLE, 0x03a05600);
  this->write32(R_OFDM0_TR_MUX_PAR, 0x000800e4);
  this->write32(R_FPGA0_XCD_RF_SW_CTRL, 0x22204000);

  val32 = this->read32(R_FPGA0_XAB_RF_SW_CTRL);
  val32 |= (B_FPGA0_RF_PAPE | (B_FPGA0_RF_PAPE << B_FPGA0_RF_BD_CTRL_SHIFT));
  this->write32(R_FPGA0_XAB_RF_SW_CTRL, val32);

  val32 = this->read32(R_FPGA0_XA_RF_INT_OE);
  val32 &= ~(1u << 10);
  this->write32(R_FPGA0_XA_RF_INT_OE, val32);
  val32 = this->read32(R_FPGA0_XB_RF_INT_OE);
  val32 &= ~(1u << 10);
  this->write32(R_FPGA0_XB_RF_INT_OE, val32);

  this->write32(R_CONFIG_ANT_A, 0x0f600000);

  this->fsm_iqk_set_(0x808000);
  this->write32(R_TX_IQK, 0x01007c00);
  this->write32(R_RX_IQK, 0x81004800);

  for (int i = 0; i < retry; i++) {
    if (this->iqk_path_a_() == 0x01) {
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

  this->fsm_iqk_set_(0);

  if (t == 0)
    return;

  if (!this->pi_enabled_) {
    this->write32(R_FPGA0_XA_HSSI_PARM1, 0x01000000);
    this->write32(R_FPGA0_XB_HSSI_PARM1, 0x01000000);
  }

  this->restore_regs_(ADDA, this->adda_backup_, 16);
  this->restore_mac_regs_(MAC, this->mac_backup_);
  this->restore_regs_(BB, this->bb_backup_, 9);

  this->write32(R_FPGA0_XA_LSSI_PARM, 0x00032ed3);
  this->write32(R_TX_IQK_TONE_A, 0x01008c00);
  this->write32(R_RX_IQK_TONE_A, 0x01008c00);
}

void Rtl8188eu::phy_iq_calibrate_() {
  int result[4][8];
  std::memset(result, 0, sizeof(result));
  result[3][0] = 0x100;
  result[3][2] = 0x100;
  result[3][4] = 0x100;
  result[3][6] = 0x100;
  int candidate = -1;

  for (int i = 0; i < 3; i++) {
    this->iqcalibrate_(result, i);
    if (i == 1) {
      if (this->simularity_compare_(result, 0, 1)) {
        candidate = 0;
        break;
      }
    }
    if (i == 2) {
      if (this->simularity_compare_(result, 0, 2)) {
        candidate = 0;
        break;
      }
      candidate = this->simularity_compare_(result, 1, 2) ? 1 : 3;
    }
  }

  if (candidate >= 0 && result[candidate][0] != 0)
    this->fill_iqk_matrix_a_(true, result, candidate, result[candidate][2] == 0);
}

bool Rtl8188eu::power_on_() {
  uint16_t val16 = this->read16(R_APS_FSMCO);
  val16 &= static_cast<uint16_t>(~(B_APS_FSMCO_HW_SUSPEND | B_APS_FSMCO_PCIE));
  this->write16(R_APS_FSMCO, val16);

  int count;
  for (count = 500; count > 0 && !this->failed_; count--) {
    if (this->read32(R_APS_FSMCO) & (1u << 17))
      break;
    this->delay_us(10);
  }
  if (count == 0 || this->failed_)
    return false;

  uint8_t val8 = this->read8(R_SYS_FUNC);
  val8 &= static_cast<uint8_t>(~(B_SYS_FUNC_BBRSTB | B_SYS_FUNC_BB_GLB_RSTN));
  this->write8(R_SYS_FUNC, val8);

  uint32_t val32 = this->read32(R_AFE_XTAL_CTRL);
  val32 |= (1u << 23);
  this->write32(R_AFE_XTAL_CTRL, val32);

  val16 = this->read16(R_APS_FSMCO);
  val16 &= static_cast<uint16_t>(~B_APS_FSMCO_HW_POWERDOWN);
  this->write16(R_APS_FSMCO, val16);

  val16 = this->read16(R_APS_FSMCO);
  val16 &= static_cast<uint16_t>(~(B_APS_FSMCO_HW_SUSPEND | B_APS_FSMCO_PCIE));
  this->write16(R_APS_FSMCO, val16);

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

  val8 = this->read8(R_LPLDO_CTRL);
  val8 &= static_cast<uint8_t>(~(1u << 4));
  this->write8(R_LPLDO_CTRL, val8);

  this->write16(R_CR, B_CR_HCI_TXDMA_ENABLE | B_CR_HCI_RXDMA_ENABLE | B_CR_TXDMA_ENABLE | B_CR_RXDMA_ENABLE |
                          B_CR_PROTOCOL_ENABLE | B_CR_SCHEDULE_ENABLE | B_CR_SECURITY_ENABLE | B_CR_CALTIMER_ENABLE);
  return !this->failed_;
}

void Rtl8188eu::enable_rf_() {
  this->write8(R_RF_CTRL, B_RF_ENABLE | B_RF_RSTB | B_RF_SDMRSTB);

  uint32_t val32 = this->read32(R_OFDM0_TRX_PATH_ENABLE);
  val32 &= ~(B_OFDM_RF_PATH_RX_MASK | B_OFDM_RF_PATH_TX_MASK);
  val32 |= B_OFDM_RF_PATH_RX_A | B_OFDM_RF_PATH_TX_A;
  this->write32(R_OFDM0_TRX_PATH_ENABLE, val32);

  this->write8(R_TXPAUSE, 0x00);
}

void Rtl8188eu::usb_quirks_() {
  uint16_t val16 = this->read16(R_CR);
  val16 |= (B_CR_MAC_TX_ENABLE | B_CR_MAC_RX_ENABLE);
  this->write16(R_CR, val16);

  uint32_t val32 = this->read32(R_TXDMA_OFFSET_CHK);
  val32 |= B_TXDMA_OFFSET_DROP_DATA_EN;
  this->write32(R_TXDMA_OFFSET_CHK, val32);

  this->write8(R_EARLY_MODE_CONTROL_8188E + 3, 0x01);
}

void Rtl8188eu::set_tx_power_(uint8_t channel, bool ht40) {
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

  const uint32_t base = this->ht40_a_[group];
  const uint32_t ofdm = base | base << 8 | base << 16 | base << 24;
  this->write32(R_TX_AGC_A_RATE18_06, ofdm);
  this->write32(R_TX_AGC_A_RATE54_24, ofdm);

  const uint32_t mcs = base | base << 8 | base << 16 | base << 24;
  this->write32(R_TX_AGC_A_MCS03_MCS00, mcs);
  this->write32(R_TX_AGC_A_MCS07_MCS04, mcs);
  this->write32(R_TX_AGC_A_MCS11_MCS08, mcs);
  this->write32(R_TX_AGC_A_MCS15_MCS12, mcs);
}

int8_t Rtl8188eu::cck_rssi_(uint8_t report) {
  static const int8_t TABLE_0[8] = {17, -1, -13, -29, -32, -35, -38, -41};
  static const int8_t TABLE_1[8] = {29, 20, 12, 3, -6, -15, -24, -33};
  const uint8_t lna_idx = static_cast<uint8_t>((report & 0xe0) >> 5);
  const uint8_t vga_idx = report & 0x1f;
  const int8_t lna_gain = this->chip_cut_ >= CUT_I ? TABLE_0[lna_idx] : TABLE_1[lna_idx];
  return static_cast<int8_t>(lna_gain - 2 * vga_idx);
}

void Rtl8188eu::update_rate_mask_(uint32_t mask, uint8_t rate_id, bool sgi, bool ht40) {
  this->ra_.rate_id = rate_id;
  this->ra_.rate_mask = mask;
  this->ra_.sgi_enable = sgi ? 1 : 0;
  arfb_refresh(this->ra_);
}

void Rtl8188eu::init_done_() {
  RaInfo &ra = this->ra_;
  std::memset(&ra, 0, sizeof(ra));
  ra.decision_rate = DESC_RATE_MCS7;
  ra.pre_rate = DESC_RATE_MCS7;
  ra.highest_rate = DESC_RATE_MCS7;
  ra.rate_mask = 0xfffff;
  ra.ra_use_rate = 0xfffff;
  ra.nsc_down = (N_THRESHOLD_HIGH[DESC_RATE_MCS7] + N_THRESHOLD_LOW[DESC_RATE_MCS7]) / 2;
  ra.nsc_up = (N_THRESHOLD_HIGH[DESC_RATE_MCS7] + N_THRESHOLD_LOW[DESC_RATE_MCS7]) / 2;
  ra.rpt_time = 0x927c;
  ra.pt_stage = 5;
  ra.pt_smooth_factor = 192;
}

void Rtl8188eu::handle_tx_report(const uint8_t *rpt, size_t length, bool valid) {
  RaInfo &ra = this->ra_;
  uint16_t min_rpt_time = 0x927c;
  if (length < TX_RPT2_ITEM_SIZE)
    return;
  if (valid) {
    ra.retry[0] = static_cast<uint16_t>(rpt[0] | (rpt[1] << 8));
    ra.retry[1] = rpt[2];
    ra.retry[2] = rpt[3];
    ra.retry[3] = rpt[4];
    ra.retry[4] = rpt[5];
    ra.drop = rpt[6];
    ra.total = ra.retry[0] + ra.retry[1] + ra.retry[2] + ra.retry[3] + ra.retry[4] + ra.drop;
    if (ra.total > 0) {
      if (ra.ra_stage < 5) {
        rate_decision(ra);
      } else if (ra.ra_stage == 5) {
        power_training_try_state(ra);
      } else {
        power_training_decision(ra);
      }
      if (ra.ra_stage <= 5) {
        ra.ra_stage++;
      } else {
        ra.ra_stage = 0;
      }
    }
  }
  if (min_rpt_time > ra.rpt_time)
    min_rpt_time = ra.rpt_time;
  if (min_rpt_time != ra.pre_min_rpt_time) {
    this->write16(R_TX_REPORT_TIME, min_rpt_time);
    ra.pre_min_rpt_time = min_rpt_time;
  }
}

RtlChip *create_rtl8188eu(void *memory, ChipBus *bus, uint8_t out_endpoints) {
  static_assert(sizeof(Rtl8188eu) <= RTL_CHIP_OBJECT_MAX, "chip object too large");
  return new (memory) Rtl8188eu(bus, out_endpoints);
}

}

#endif
