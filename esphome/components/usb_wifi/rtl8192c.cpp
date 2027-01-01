// Tables after Linux rtl8xxxu, GPL-2.0-only: see NOTICE.md
#include "rtl_chip.h"

#ifdef USE_USB_WIFI

#include "rtl_regs.h"

#include "esphome/core/log.h"

#include <cstring>
#include <new>

namespace esphome::usb_wifi {

static const char *const TAG = "usb_wifi.8192c";

static const RegValue8 RTL8192CU_MAC_INIT_TABLE[] = {
{0x420,0x80},{0x423,0x00},{0x430,0x00},{0x431,0x00},{0x432,0x00},{0x433,0x01},{0x434,0x04},
{0x435,0x05},{0x436,0x06},{0x437,0x07},{0x438,0x00},{0x439,0x00},{0x43a,0x00},{0x43b,0x01},
{0x43c,0x04},{0x43d,0x05},{0x43e,0x06},{0x43f,0x07},{0x440,0x5d},{0x441,0x01},{0x442,0x00},
{0x444,0x15},{0x445,0xf0},{0x446,0x0f},{0x447,0x00},{0x458,0x41},{0x459,0xa8},{0x45a,0x72},
{0x45b,0xb9},{0x460,0x66},{0x461,0x66},{0x462,0x08},{0x463,0x03},{0x4c8,0xff},{0x4c9,0x08},
{0x4cc,0xff},{0x4cd,0xff},{0x4ce,0x01},{0x500,0x26},{0x501,0xa2},{0x502,0x2f},{0x503,0x00},
{0x504,0x28},{0x505,0xa3},{0x506,0x5e},{0x507,0x00},{0x508,0x2b},{0x509,0xa4},{0x50a,0x5e},
{0x50b,0x00},{0x50c,0x4f},{0x50d,0xa4},{0x50e,0x00},{0x50f,0x00},{0x512,0x1c},{0x514,0x0a},
{0x515,0x10},{0x516,0x0a},{0x517,0x10},{0x51a,0x16},{0x524,0x0f},{0x525,0x4f},{0x546,0x40},
{0x547,0x00},{0x550,0x10},{0x551,0x10},{0x559,0x02},{0x55a,0x02},{0x55d,0xff},{0x605,0x30},
{0x608,0x0e},{0x609,0x2a},{0x652,0x20},{0x652,0x20},{0x63c,0x08},{0x63d,0x08},{0x63e,0x0c},
{0x63f,0x0c},{0x66e,0x05},{0x700,0x21},{0x701,0x43},{0x702,0x65},{0x703,0x87},{0x708,0x21},
{0x709,0x43},{0x70a,0x65},{0x70b,0x87},{0xffff,0xff},
};

static const RfValue RTL8192CU_RADIOA_2T_INIT_TABLE[] = {
{0x00,0x00030159},{0x01,0x00031284},{0x02,0x00098000},{0x03,0x00018c63},{0x04,0x000210e7},{0x09,0x0002044f},{0x0a,0x0001adb1},
{0x0b,0x00054867},{0x0c,0x0008992e},{0x0d,0x0000e52c},{0x0e,0x00039ce7},{0x0f,0x00000451},{0x19,0x00000000},{0x1a,0x00010255},
{0x1b,0x00060a00},{0x1c,0x000fc378},{0x1d,0x000a1250},{0x1e,0x0004445f},{0x1f,0x00080001},{0x20,0x0000b614},{0x21,0x0006c000},
{0x22,0x00000000},{0x23,0x00001558},{0x24,0x00000060},{0x25,0x00000483},{0x26,0x0004f000},{0x27,0x000ec7d9},{0x28,0x000577c0},
{0x29,0x00004783},{0x2a,0x00000001},{0x2b,0x00021334},{0x2a,0x00000000},{0x2b,0x00000054},{0x2a,0x00000001},{0x2b,0x00000808},
{0x2b,0x00053333},{0x2c,0x0000000c},{0x2a,0x00000002},{0x2b,0x00000808},{0x2b,0x0005b333},{0x2c,0x0000000d},{0x2a,0x00000003},
{0x2b,0x00000808},{0x2b,0x00063333},{0x2c,0x0000000d},{0x2a,0x00000004},{0x2b,0x00000808},{0x2b,0x0006b333},{0x2c,0x0000000d},
{0x2a,0x00000005},{0x2b,0x00000808},{0x2b,0x00073333},{0x2c,0x0000000d},{0x2a,0x00000006},{0x2b,0x00000709},{0x2b,0x0005b333},
{0x2c,0x0000000d},{0x2a,0x00000007},{0x2b,0x00000709},{0x2b,0x00063333},{0x2c,0x0000000d},{0x2a,0x00000008},{0x2b,0x0000060a},
{0x2b,0x0004b333},{0x2c,0x0000000d},{0x2a,0x00000009},{0x2b,0x0000060a},{0x2b,0x00053333},{0x2c,0x0000000d},{0x2a,0x0000000a},
{0x2b,0x0000060a},{0x2b,0x0005b333},{0x2c,0x0000000d},{0x2a,0x0000000b},{0x2b,0x0000060a},{0x2b,0x00063333},{0x2c,0x0000000d},
{0x2a,0x0000000c},{0x2b,0x0000060a},{0x2b,0x0006b333},{0x2c,0x0000000d},{0x2a,0x0000000d},{0x2b,0x0000060a},{0x2b,0x00073333},
{0x2c,0x0000000d},{0x2a,0x0000000e},{0x2b,0x0000050b},{0x2b,0x00066666},{0x2c,0x0000001a},{0x2a,0x000e0000},{0x10,0x0004000f},
{0x11,0x000e31fc},{0x10,0x0006000f},{0x11,0x000ff9f8},{0x10,0x0002000f},{0x11,0x000203f9},{0x10,0x0003000f},{0x11,0x000ff500},
{0x10,0x00000000},{0x11,0x00000000},{0x10,0x0008000f},{0x11,0x0003f100},{0x10,0x0009000f},{0x11,0x00023100},{0x12,0x00032000},
{0x12,0x00071000},{0x12,0x000b0000},{0x12,0x000fc000},{0x13,0x000287b3},{0x13,0x000244b7},{0x13,0x000204ab},{0x13,0x0001c49f},
{0x13,0x00018493},{0x13,0x0001429b},{0x13,0x00010299},{0x13,0x0000c29c},{0x13,0x000081a0},{0x13,0x000040ac},{0x13,0x00000020},
{0x14,0x0001944c},{0x14,0x00059444},{0x14,0x0009944c},{0x14,0x000d9444},{0x15,0x0000f424},{0x15,0x0004f424},{0x15,0x0008f424},
{0x15,0x000cf424},{0x16,0x000e0330},{0x16,0x000a0330},{0x16,0x00060330},{0x16,0x00020330},{0x00,0x00010159},{0x18,0x0000f401},
{0xfe,0x00000000},{0xfe,0x00000000},{0x1f,0x00080003},{0xfe,0x00000000},{0xfe,0x00000000},{0x1e,0x00044457},{0x1f,0x00080000},
{0x00,0x00030159},{0xff,0xffffffff},
};

static const RfValue RTL8192CU_RADIOB_2T_INIT_TABLE[] = {
{0x00,0x00030159},{0x01,0x00031284},{0x02,0x00098000},{0x03,0x00018c63},{0x04,0x000210e7},{0x09,0x0002044f},{0x0a,0x0001adb1},
{0x0b,0x00054867},{0x0c,0x0008992e},{0x0d,0x0000e52c},{0x0e,0x00039ce7},{0x0f,0x00000451},{0x12,0x00032000},{0x12,0x00071000},
{0x12,0x000b0000},{0x12,0x000fc000},{0x13,0x000287af},{0x13,0x000244b7},{0x13,0x000204ab},{0x13,0x0001c49f},{0x13,0x00018493},
{0x13,0x00014297},{0x13,0x00010295},{0x13,0x0000c298},{0x13,0x0000819c},{0x13,0x000040a8},{0x13,0x0000001c},{0x14,0x0001944c},
{0x14,0x00059444},{0x14,0x0009944c},{0x14,0x000d9444},{0x15,0x0000f424},{0x15,0x0004f424},{0x15,0x0008f424},{0x15,0x000cf424},
{0x16,0x000e0330},{0x16,0x000a0330},{0x16,0x00060330},{0x16,0x00020330},{0xff,0xffffffff},
};

static const RfValue RTL8192CU_RADIOA_1T_INIT_TABLE[] = {
{0x00,0x00030159},{0x01,0x00031284},{0x02,0x00098000},{0x03,0x00018c63},{0x04,0x000210e7},{0x09,0x0002044f},{0x0a,0x0001adb1},
{0x0b,0x00054867},{0x0c,0x0008992e},{0x0d,0x0000e52c},{0x0e,0x00039ce7},{0x0f,0x00000451},{0x19,0x00000000},{0x1a,0x00010255},
{0x1b,0x00060a00},{0x1c,0x000fc378},{0x1d,0x000a1250},{0x1e,0x0004445f},{0x1f,0x00080001},{0x20,0x0000b614},{0x21,0x0006c000},
{0x22,0x00000000},{0x23,0x00001558},{0x24,0x00000060},{0x25,0x00000483},{0x26,0x0004f000},{0x27,0x000ec7d9},{0x28,0x000577c0},
{0x29,0x00004783},{0x2a,0x00000001},{0x2b,0x00021334},{0x2a,0x00000000},{0x2b,0x00000054},{0x2a,0x00000001},{0x2b,0x00000808},
{0x2b,0x00053333},{0x2c,0x0000000c},{0x2a,0x00000002},{0x2b,0x00000808},{0x2b,0x0005b333},{0x2c,0x0000000d},{0x2a,0x00000003},
{0x2b,0x00000808},{0x2b,0x00063333},{0x2c,0x0000000d},{0x2a,0x00000004},{0x2b,0x00000808},{0x2b,0x0006b333},{0x2c,0x0000000d},
{0x2a,0x00000005},{0x2b,0x00000808},{0x2b,0x00073333},{0x2c,0x0000000d},{0x2a,0x00000006},{0x2b,0x00000709},{0x2b,0x0005b333},
{0x2c,0x0000000d},{0x2a,0x00000007},{0x2b,0x00000709},{0x2b,0x00063333},{0x2c,0x0000000d},{0x2a,0x00000008},{0x2b,0x0000060a},
{0x2b,0x0004b333},{0x2c,0x0000000d},{0x2a,0x00000009},{0x2b,0x0000060a},{0x2b,0x00053333},{0x2c,0x0000000d},{0x2a,0x0000000a},
{0x2b,0x0000060a},{0x2b,0x0005b333},{0x2c,0x0000000d},{0x2a,0x0000000b},{0x2b,0x0000060a},{0x2b,0x00063333},{0x2c,0x0000000d},
{0x2a,0x0000000c},{0x2b,0x0000060a},{0x2b,0x0006b333},{0x2c,0x0000000d},{0x2a,0x0000000d},{0x2b,0x0000060a},{0x2b,0x00073333},
{0x2c,0x0000000d},{0x2a,0x0000000e},{0x2b,0x0000050b},{0x2b,0x00066666},{0x2c,0x0000001a},{0x2a,0x000e0000},{0x10,0x0004000f},
{0x11,0x000e31fc},{0x10,0x0006000f},{0x11,0x000ff9f8},{0x10,0x0002000f},{0x11,0x000203f9},{0x10,0x0003000f},{0x11,0x000ff500},
{0x10,0x00000000},{0x11,0x00000000},{0x10,0x0008000f},{0x11,0x0003f100},{0x10,0x0009000f},{0x11,0x00023100},{0x12,0x00032000},
{0x12,0x00071000},{0x12,0x000b0000},{0x12,0x000fc000},{0x13,0x000287b3},{0x13,0x000244b7},{0x13,0x000204ab},{0x13,0x0001c49f},
{0x13,0x00018493},{0x13,0x0001429b},{0x13,0x00010299},{0x13,0x0000c29c},{0x13,0x000081a0},{0x13,0x000040ac},{0x13,0x00000020},
{0x14,0x0001944c},{0x14,0x00059444},{0x14,0x0009944c},{0x14,0x000d9444},{0x15,0x0000f405},{0x15,0x0004f405},{0x15,0x0008f405},
{0x15,0x000cf405},{0x16,0x000e0330},{0x16,0x000a0330},{0x16,0x00060330},{0x16,0x00020330},{0x00,0x00010159},{0x18,0x0000f401},
{0xfe,0x00000000},{0xfe,0x00000000},{0x1f,0x00080003},{0xfe,0x00000000},{0xfe,0x00000000},{0x1e,0x00044457},{0x1f,0x00080000},
{0x00,0x00030159},{0xff,0xffffffff},
};

static const RegValue32 RTL8723A_PHY_1T_INIT_TABLE[] = {
{0x800,0x80040000},{0x804,0x00000003},{0x808,0x0000fc00},{0x80c,0x0000000a},{0x810,0x10001331},{0x814,0x020c3d10},{0x818,0x02200385},
{0x81c,0x00000000},{0x820,0x01000100},{0x824,0x00390004},{0x828,0x00000000},{0x82c,0x00000000},{0x830,0x00000000},{0x834,0x00000000},
{0x838,0x00000000},{0x83c,0x00000000},{0x840,0x00010000},{0x844,0x00000000},{0x848,0x00000000},{0x84c,0x00000000},{0x850,0x00000000},
{0x854,0x00000000},{0x858,0x569a569a},{0x85c,0x001b25a4},{0x860,0x66f60110},{0x864,0x061f0130},{0x868,0x00000000},{0x86c,0x32323200},
{0x870,0x07000760},{0x874,0x22004000},{0x878,0x00000808},{0x87c,0x00000000},{0x880,0xc0083070},{0x884,0x000004d5},{0x888,0x00000000},
{0x88c,0xccc000c0},{0x890,0x00000800},{0x894,0xfffffffe},{0x898,0x40302010},{0x89c,0x00706050},{0x900,0x00000000},{0x904,0x00000023},
{0x908,0x00000000},{0x90c,0x81121111},{0xa00,0x00d047c8},{0xa04,0x80ff000c},{0xa08,0x8c838300},{0xa0c,0x2e68120f},{0xa10,0x9500bb78},
{0xa14,0x11144028},{0xa18,0x00881117},{0xa1c,0x89140f00},{0xa20,0x1a1b0000},{0xa24,0x090e1317},{0xa28,0x00000204},{0xa2c,0x00d30000},
{0xa70,0x101fbf00},{0xa74,0x00000007},{0xa78,0x00000900},{0xc00,0x48071d40},{0xc04,0x03a05611},{0xc08,0x000000e4},{0xc0c,0x6c6c6c6c},
{0xc10,0x08800000},{0xc14,0x40000100},{0xc18,0x08800000},{0xc1c,0x40000100},{0xc20,0x00000000},{0xc24,0x00000000},{0xc28,0x00000000},
{0xc2c,0x00000000},{0xc30,0x69e9ac44},{0xc34,0x469652af},{0xc38,0x49795994},{0xc3c,0x0a97971c},{0xc40,0x1f7c403f},{0xc44,0x000100b7},
{0xc48,0xec020107},{0xc4c,0x007f037f},{0xc50,0x69543420},{0xc54,0x43bc0094},{0xc58,0x69543420},{0xc5c,0x433c0094},{0xc60,0x00000000},
{0xc64,0x7112848b},{0xc68,0x47c00bff},{0xc6c,0x00000036},{0xc70,0x2c7f000d},{0xc74,0x018610db},{0xc78,0x0000001f},{0xc7c,0x00b91612},
{0xc80,0x40000100},{0xc84,0x20f60000},{0xc88,0x40000100},{0xc8c,0x20200000},{0xc90,0x00121820},{0xc94,0x00000000},{0xc98,0x00121820},
{0xc9c,0x00007f7f},{0xca0,0x00000000},{0xca4,0x00000080},{0xca8,0x00000000},{0xcac,0x00000000},{0xcb0,0x00000000},{0xcb4,0x00000000},
{0xcb8,0x00000000},{0xcbc,0x28000000},{0xcc0,0x00000000},{0xcc4,0x00000000},{0xcc8,0x00000000},{0xccc,0x00000000},{0xcd0,0x00000000},
{0xcd4,0x00000000},{0xcd8,0x64b22427},{0xcdc,0x00766932},{0xce0,0x00222222},{0xce4,0x00000000},{0xce8,0x37644302},{0xcec,0x2f97d40c},
{0xd00,0x00080740},{0xd04,0x00020401},{0xd08,0x0000907f},{0xd0c,0x20010201},{0xd10,0xa0633333},{0xd14,0x3333bc43},{0xd18,0x7a8f5b6b},
{0xd2c,0xcc979975},{0xd30,0x00000000},{0xd34,0x80608000},{0xd38,0x00000000},{0xd3c,0x00027293},{0xd40,0x00000000},{0xd44,0x00000000},
{0xd48,0x00000000},{0xd4c,0x00000000},{0xd50,0x6437140a},{0xd54,0x00000000},{0xd58,0x00000000},{0xd5c,0x30032064},{0xd60,0x4653de68},
{0xd64,0x04518a3c},{0xd68,0x00002101},{0xd6c,0x2a201c16},{0xd70,0x1812362e},{0xd74,0x322c2220},{0xd78,0x000e3c24},{0xe00,0x2a2a2a2a},
{0xe04,0x2a2a2a2a},{0xe08,0x03902a2a},{0xe10,0x2a2a2a2a},{0xe14,0x2a2a2a2a},{0xe18,0x2a2a2a2a},{0xe1c,0x2a2a2a2a},{0xe28,0x00000000},
{0xe30,0x1000dc1f},{0xe34,0x10008c1f},{0xe38,0x02140102},{0xe3c,0x681604c2},{0xe40,0x01007c00},{0xe44,0x01004800},{0xe48,0xfb000000},
{0xe4c,0x000028d1},{0xe50,0x1000dc1f},{0xe54,0x10008c1f},{0xe58,0x02140102},{0xe5c,0x28160d05},{0xe60,0x00000008},{0xe68,0x001b25a4},
{0xe6c,0x631b25a0},{0xe70,0x631b25a0},{0xe74,0x081b25a0},{0xe78,0x081b25a0},{0xe7c,0x081b25a0},{0xe80,0x081b25a0},{0xe84,0x631b25a0},
{0xe88,0x081b25a0},{0xe8c,0x631b25a0},{0xed0,0x631b25a0},{0xed4,0x631b25a0},{0xed8,0x631b25a0},{0xedc,0x001b25a0},{0xee0,0x001b25a0},
{0xeec,0x6b1b25a0},{0xf14,0x00000003},{0xf4c,0x00000000},{0xf00,0x00000300},{0xffff,0xffffffff},
};

static const RegValue32 RTL8192CU_PHY_2T_INIT_TABLE[] = {
{0x024,0x0011800f},{0x028,0x00ffdb83},{0x800,0x80040002},{0x804,0x00000003},{0x808,0x0000fc00},{0x80c,0x0000000a},{0x810,0x10000330},
{0x814,0x020c3d10},{0x818,0x02200385},{0x81c,0x00000000},{0x820,0x01000100},{0x824,0x00390004},{0x828,0x01000100},{0x82c,0x00390004},
{0x830,0x27272727},{0x834,0x27272727},{0x838,0x27272727},{0x83c,0x27272727},{0x840,0x00010000},{0x844,0x00010000},{0x848,0x27272727},
{0x84c,0x27272727},{0x850,0x00000000},{0x854,0x00000000},{0x858,0x569a569a},{0x85c,0x0c1b25a4},{0x860,0x66e60230},{0x864,0x061f0130},
{0x868,0x27272727},{0x86c,0x2b2b2b27},{0x870,0x07000700},{0x874,0x22184000},{0x878,0x08080808},{0x87c,0x00000000},{0x880,0xc0083070},
{0x884,0x000004d5},{0x888,0x00000000},{0x88c,0xcc0000c0},{0x890,0x00000800},{0x894,0xfffffffe},{0x898,0x40302010},{0x89c,0x00706050},
{0x900,0x00000000},{0x904,0x00000023},{0x908,0x00000000},{0x90c,0x81121313},{0xa00,0x00d047c8},{0xa04,0x80ff000c},{0xa08,0x8c838300},
{0xa0c,0x2e68120f},{0xa10,0x9500bb78},{0xa14,0x11144028},{0xa18,0x00881117},{0xa1c,0x89140f00},{0xa20,0x1a1b0000},{0xa24,0x090e1317},
{0xa28,0x00000204},{0xa2c,0x00d30000},{0xa70,0x101fbf00},{0xa74,0x00000007},{0xc00,0x48071d40},{0xc04,0x03a05633},{0xc08,0x000000e4},
{0xc0c,0x6c6c6c6c},{0xc10,0x08800000},{0xc14,0x40000100},{0xc18,0x08800000},{0xc1c,0x40000100},{0xc20,0x00000000},{0xc24,0x00000000},
{0xc28,0x00000000},{0xc2c,0x00000000},{0xc30,0x69e9ac44},{0xc34,0x469652cf},{0xc38,0x49795994},{0xc3c,0x0a97971c},{0xc40,0x1f7c403f},
{0xc44,0x000100b7},{0xc48,0xec020107},{0xc4c,0x007f037f},{0xc50,0x69543420},{0xc54,0x43bc0094},{0xc58,0x69543420},{0xc5c,0x433c0094},
{0xc60,0x00000000},{0xc64,0x5116848b},{0xc68,0x47c00bff},{0xc6c,0x00000036},{0xc70,0x2c7f000d},{0xc74,0x2186115b},{0xc78,0x0000001f},
{0xc7c,0x00b99612},{0xc80,0x40000100},{0xc84,0x20f60000},{0xc88,0x40000100},{0xc8c,0xa0e40000},{0xc90,0x00121820},{0xc94,0x00000000},
{0xc98,0x00121820},{0xc9c,0x00007f7f},{0xca0,0x00000000},{0xca4,0x00000080},{0xca8,0x00000000},{0xcac,0x00000000},{0xcb0,0x00000000},
{0xcb4,0x00000000},{0xcb8,0x00000000},{0xcbc,0x28000000},{0xcc0,0x00000000},{0xcc4,0x00000000},{0xcc8,0x00000000},{0xccc,0x00000000},
{0xcd0,0x00000000},{0xcd4,0x00000000},{0xcd8,0x64b22427},{0xcdc,0x00766932},{0xce0,0x00222222},{0xce4,0x00000000},{0xce8,0x37644302},
{0xcec,0x2f97d40c},{0xd00,0x00080740},{0xd04,0x00020403},{0xd08,0x0000907f},{0xd0c,0x20010201},{0xd10,0xa0633333},{0xd14,0x3333bc43},
{0xd18,0x7a8f5b6b},{0xd2c,0xcc979975},{0xd30,0x00000000},{0xd34,0x80608000},{0xd38,0x00000000},{0xd3c,0x00027293},{0xd40,0x00000000},
{0xd44,0x00000000},{0xd48,0x00000000},{0xd4c,0x00000000},{0xd50,0x6437140a},{0xd54,0x00000000},{0xd58,0x00000000},{0xd5c,0x30032064},
{0xd60,0x4653de68},{0xd64,0x04518a3c},{0xd68,0x00002101},{0xd6c,0x2a201c16},{0xd70,0x1812362e},{0xd74,0x322c2220},{0xd78,0x000e3c24},
{0xe00,0x2a2a2a2a},{0xe04,0x2a2a2a2a},{0xe08,0x03902a2a},{0xe10,0x2a2a2a2a},{0xe14,0x2a2a2a2a},{0xe18,0x2a2a2a2a},{0xe1c,0x2a2a2a2a},
{0xe28,0x00000000},{0xe30,0x1000dc1f},{0xe34,0x10008c1f},{0xe38,0x02140102},{0xe3c,0x681604c2},{0xe40,0x01007c00},{0xe44,0x01004800},
{0xe48,0xfb000000},{0xe4c,0x000028d1},{0xe50,0x1000dc1f},{0xe54,0x10008c1f},{0xe58,0x02140102},{0xe5c,0x28160d05},{0xe60,0x00000010},
{0xe68,0x001b25a4},{0xe6c,0x63db25a4},{0xe70,0x63db25a4},{0xe74,0x0c1b25a4},{0xe78,0x0c1b25a4},{0xe7c,0x0c1b25a4},{0xe80,0x0c1b25a4},
{0xe84,0x63db25a4},{0xe88,0x0c1b25a4},{0xe8c,0x63db25a4},{0xed0,0x63db25a4},{0xed4,0x63db25a4},{0xed8,0x63db25a4},{0xedc,0x001b25a4},
{0xee0,0x001b25a4},{0xeec,0x6fdb25a4},{0xf14,0x00000003},{0xf4c,0x00000000},{0xf00,0x00000300},{0xffff,0xffffffff},
};

static const RegValue32 RTL8XXX_AGC_STANDARD_TABLE[] = {
{0xc78,0x7b000001},{0xc78,0x7b010001},{0xc78,0x7b020001},{0xc78,0x7b030001},{0xc78,0x7b040001},{0xc78,0x7b050001},{0xc78,0x7a060001},
{0xc78,0x79070001},{0xc78,0x78080001},{0xc78,0x77090001},{0xc78,0x760a0001},{0xc78,0x750b0001},{0xc78,0x740c0001},{0xc78,0x730d0001},
{0xc78,0x720e0001},{0xc78,0x710f0001},{0xc78,0x70100001},{0xc78,0x6f110001},{0xc78,0x6e120001},{0xc78,0x6d130001},{0xc78,0x6c140001},
{0xc78,0x6b150001},{0xc78,0x6a160001},{0xc78,0x69170001},{0xc78,0x68180001},{0xc78,0x67190001},{0xc78,0x661a0001},{0xc78,0x651b0001},
{0xc78,0x641c0001},{0xc78,0x631d0001},{0xc78,0x621e0001},{0xc78,0x611f0001},{0xc78,0x60200001},{0xc78,0x49210001},{0xc78,0x48220001},
{0xc78,0x47230001},{0xc78,0x46240001},{0xc78,0x45250001},{0xc78,0x44260001},{0xc78,0x43270001},{0xc78,0x42280001},{0xc78,0x41290001},
{0xc78,0x402a0001},{0xc78,0x262b0001},{0xc78,0x252c0001},{0xc78,0x242d0001},{0xc78,0x232e0001},{0xc78,0x222f0001},{0xc78,0x21300001},
{0xc78,0x20310001},{0xc78,0x06320001},{0xc78,0x05330001},{0xc78,0x04340001},{0xc78,0x03350001},{0xc78,0x02360001},{0xc78,0x01370001},
{0xc78,0x00380001},{0xc78,0x00390001},{0xc78,0x003a0001},{0xc78,0x003b0001},{0xc78,0x003c0001},{0xc78,0x003d0001},{0xc78,0x003e0001},
{0xc78,0x003f0001},{0xc78,0x7b400001},{0xc78,0x7b410001},{0xc78,0x7b420001},{0xc78,0x7b430001},{0xc78,0x7b440001},{0xc78,0x7b450001},
{0xc78,0x7a460001},{0xc78,0x79470001},{0xc78,0x78480001},{0xc78,0x77490001},{0xc78,0x764a0001},{0xc78,0x754b0001},{0xc78,0x744c0001},
{0xc78,0x734d0001},{0xc78,0x724e0001},{0xc78,0x714f0001},{0xc78,0x70500001},{0xc78,0x6f510001},{0xc78,0x6e520001},{0xc78,0x6d530001},
{0xc78,0x6c540001},{0xc78,0x6b550001},{0xc78,0x6a560001},{0xc78,0x69570001},{0xc78,0x68580001},{0xc78,0x67590001},{0xc78,0x665a0001},
{0xc78,0x655b0001},{0xc78,0x645c0001},{0xc78,0x635d0001},{0xc78,0x625e0001},{0xc78,0x615f0001},{0xc78,0x60600001},{0xc78,0x49610001},
{0xc78,0x48620001},{0xc78,0x47630001},{0xc78,0x46640001},{0xc78,0x45650001},{0xc78,0x44660001},{0xc78,0x43670001},{0xc78,0x42680001},
{0xc78,0x41690001},{0xc78,0x406a0001},{0xc78,0x266b0001},{0xc78,0x256c0001},{0xc78,0x246d0001},{0xc78,0x236e0001},{0xc78,0x226f0001},
{0xc78,0x21700001},{0xc78,0x20710001},{0xc78,0x06720001},{0xc78,0x05730001},{0xc78,0x04740001},{0xc78,0x03750001},{0xc78,0x02760001},
{0xc78,0x01770001},{0xc78,0x00780001},{0xc78,0x00790001},{0xc78,0x007a0001},{0xc78,0x007b0001},{0xc78,0x007c0001},{0xc78,0x007d0001},
{0xc78,0x007e0001},{0xc78,0x007f0001},{0xc78,0x3800001e},{0xc78,0x3801001e},{0xc78,0x3802001e},{0xc78,0x3803001e},{0xc78,0x3804001e},
{0xc78,0x3805001e},{0xc78,0x3806001e},{0xc78,0x3807001e},{0xc78,0x3808001e},{0xc78,0x3c09001e},{0xc78,0x3e0a001e},{0xc78,0x400b001e},
{0xc78,0x440c001e},{0xc78,0x480d001e},{0xc78,0x4c0e001e},{0xc78,0x500f001e},{0xc78,0x5210001e},{0xc78,0x5611001e},{0xc78,0x5a12001e},
{0xc78,0x5e13001e},{0xc78,0x6014001e},{0xc78,0x6015001e},{0xc78,0x6016001e},{0xc78,0x6217001e},{0xc78,0x6218001e},{0xc78,0x6219001e},
{0xc78,0x621a001e},{0xc78,0x621b001e},{0xc78,0x621c001e},{0xc78,0x621d001e},{0xc78,0x621e001e},{0xc78,0x621f001e},{0xffff,0xffffffff},
};

static constexpr size_t TX_DESC_SIZE = 32;
static constexpr size_t RX_DESC_SIZE = 24;
static constexpr uint16_t EFUSE_ID = 0x8129;
static constexpr size_t EFUSE_MAC = 0x16;
static constexpr size_t EFUSE_CCK_A = 0x5a;
static constexpr size_t EFUSE_CCK_B = 0x5d;
static constexpr size_t EFUSE_HT40_A = 0x60;
static constexpr size_t EFUSE_HT40_B = 0x63;
static constexpr size_t EFUSE_HT40_2S_DIFF = 0x66;
static constexpr size_t EFUSE_HT20_DIFF = 0x69;
static constexpr size_t EFUSE_OFDM_DIFF = 0x6c;
static constexpr size_t EFUSE_RF_REGULATORY = 0x79;
static constexpr size_t CHANNEL_GROUPS = 3;
static constexpr uint32_t POWER_BASE_0E00 = 0x07090c0c;
static constexpr uint32_t POWER_BASE_0E04 = 0x01020405;
static constexpr uint32_t POWER_BASE_0E10 = 0x0b0c0c0e;
static constexpr uint32_t POWER_BASE_0E14 = 0x01030506;
static constexpr uint32_t POWER_BASE_0E18 = 0x0b0c0d0e;
static constexpr uint32_t POWER_BASE_0E1C = 0x01030509;
static constexpr uint32_t POWER_BASE_0830 = 0x07090c0c;
static constexpr uint32_t POWER_BASE_0834 = 0x01020405;
static constexpr uint32_t POWER_BASE_083C = 0x0b0c0d0e;
static constexpr uint32_t POWER_BASE_0848 = 0x01030509;
static constexpr uint32_t POWER_BASE_084C = 0x0b0c0d0e;
static constexpr uint32_t POWER_BASE_0868 = 0x01030509;

static int8_t sign4(uint8_t value) {
  value &= 0x0f;
  return static_cast<int8_t>(value >= 8 ? static_cast<int>(value) - 16 : value);
}

class Rtl8192cu final : public RtlChip {
 public:
  Rtl8192cu(ChipBus *bus, uint8_t out_endpoints) : RtlChip(bus, out_endpoints) {
    this->mac_table_ = RTL8192CU_MAC_INIT_TABLE;
    this->total_page_num_ = 0xf8;
    this->page_num_hi_ = 0x0c;
    this->page_num_lo_ = 0x02;
    this->page_num_norm_ = 0x02;
    this->trxff_boundary_ = 0x27ff;
    this->write_block_size_ = 128;
    this->adda_1t_init_ = 0x0b1b25a0;
    this->adda_1t_path_on_ = 0x0bdb25a0;
    this->adda_2t_path_on_a_ = 0x04db25a4;
    this->adda_2t_path_on_b_ = 0x0b1b25a4;
    this->pbp_rx_ = B_PBP_PAGE_SIZE_128;
    this->pbp_tx_ = B_PBP_PAGE_SIZE_128;
    this->has_crystal_cap_ = false;
  }

  const char *firmware_name() const override {
    if (!this->vendor_umc_)
      return "rtl8192cufw_TMSC.bin";
    if (this->chip_cut_ != 0 || this->rtl_chip_ == RtlId::R8192C)
      return "rtl8192cufw_B.bin";
    return "rtl8192cufw_A.bin";
  }
  const char *name() const override {
    if (this->rtl_chip_ == RtlId::R8192C)
      return "RTL8192CU";
    if (this->rtl_chip_ == RtlId::R8191C)
      return "RTL8191CU";
    return "RTL8188CU";
  }
  size_t tx_desc_size() const override { return TX_DESC_SIZE; }
  size_t rx_desc_size() const override { return RX_DESC_SIZE; }
  void fill_tx_desc(uint8_t *desc, const TxFrameInfo &info) override { this->fill_tx_desc_v1_(desc, info); }
  size_t parse_rx_desc(const uint8_t *buffer, size_t length, RxFrame &frame) override {
    return this->parse_rx_desc16_(buffer, length, frame);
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
  void config_channel_(uint8_t channel, bool ht) override;
  bool llt_init_() override { return this->init_llt_table_(); }
  void init_aggregation_() override;
  void update_rate_mask_(uint32_t mask, uint8_t rate_id, bool sgi, bool ht40) override {
    this->gen1_update_rate_mask_(mask, sgi);
  }
  void report_connect_(bool connect) override { this->gen1_report_connect_(connect); }
  void report_rssi_(uint8_t rssi) override { this->gen1_report_rssi_(0, rssi); }
  int8_t cck_rssi_(uint8_t report) override;

 private:
  int iqk_path_a_();
  int iqk_path_b_();
  void iqcalibrate_(int result[][8], int t);

  uint8_t cck_a_[CHANNEL_GROUPS]{};
  uint8_t cck_b_[CHANNEL_GROUPS]{};
  uint8_t ht40_a_[CHANNEL_GROUPS]{};
  uint8_t ht40_b_[CHANNEL_GROUPS]{};
  PowerDiff ht40_2s_diff_[CHANNEL_GROUPS]{};
  PowerDiff ht20_diff_[CHANNEL_GROUPS]{};
  PowerDiff ofdm_diff_[CHANNEL_GROUPS]{};
};

bool Rtl8192cu::identify_chip_() {
  const uint32_t sys_cfg = this->read32(R_SYS_CFG);
  this->chip_cut_ = static_cast<uint8_t>((sys_cfg & B_SYS_CFG_CHIP_VERSION_MASK) >> 12);
  if (sys_cfg & B_SYS_CFG_TRP_VAUX_EN) {
    ESP_LOGE(TAG, "Unsupported test chip");
    return false;
  }

  if (sys_cfg & B_SYS_CFG_TYPE_ID) {
    const uint32_t bonding = this->read32(R_HPON_FSM) & B_HPON_FSM_BONDING_MASK;
    if (bonding == B_HPON_FSM_BONDING_1T2R) {
      this->tx_paths_ = 1;
      this->rtl_chip_ = RtlId::R8191C;
    } else {
      this->tx_paths_ = 2;
      this->rtl_chip_ = RtlId::R8192C;
    }
    this->rf_paths_ = 2;
    this->rx_paths_ = 2;
  } else {
    this->rf_paths_ = 1;
    this->rx_paths_ = 1;
    this->tx_paths_ = 1;
    this->rtl_chip_ = RtlId::R8188C;
  }

  this->vendor_umc_ = (sys_cfg & B_SYS_CFG_VENDOR_ID) != 0;

  const uint32_t val32 = this->read32(R_GPIO_OUTSTS);
  this->rom_rev_ = static_cast<uint8_t>((val32 & B_GPIO_RF_RL_ID) >> 28);

  this->config_endpoints_sie_();
  if (this->ep_tx_count_ == 0)
    return this->config_endpoints_no_sie_() && !this->failed_;
  return !this->failed_;
}

bool Rtl8192cu::parse_efuse_(const uint8_t *map) {
  if (static_cast<uint16_t>(map[0] | (map[1] << 8)) != EFUSE_ID)
    return false;
  if (map[EFUSE_RF_REGULATORY] & 0x20) {
    ESP_LOGE(TAG, "RTL8188RU high power variant is not supported");
    return false;
  }
  std::memcpy(this->mac_, map + EFUSE_MAC, sizeof(this->mac_));
  std::memcpy(this->cck_a_, map + EFUSE_CCK_A, sizeof(this->cck_a_));
  std::memcpy(this->cck_b_, map + EFUSE_CCK_B, sizeof(this->cck_b_));
  std::memcpy(this->ht40_a_, map + EFUSE_HT40_A, sizeof(this->ht40_a_));
  std::memcpy(this->ht40_b_, map + EFUSE_HT40_B, sizeof(this->ht40_b_));
  for (size_t i = 0; i < CHANNEL_GROUPS; i++) {
    this->ht40_2s_diff_[i].a = sign4(map[EFUSE_HT40_2S_DIFF + i]);
    this->ht40_2s_diff_[i].b = sign4(map[EFUSE_HT40_2S_DIFF + i] >> 4);
    this->ht20_diff_[i].a = sign4(map[EFUSE_HT20_DIFF + i]);
    this->ht20_diff_[i].b = sign4(map[EFUSE_HT20_DIFF + i] >> 4);
    this->ofdm_diff_[i].a = sign4(map[EFUSE_OFDM_DIFF + i]);
    this->ofdm_diff_[i].b = sign4(map[EFUSE_OFDM_DIFF + i] >> 4);
  }
  return true;
}

bool Rtl8192cu::init_phy_rf_chip_() {
  if (this->rf_paths_ == 1)
    return this->init_phy_rf_(RTL8192CU_RADIOA_1T_INIT_TABLE, RfPath::A);
  if (!this->init_phy_rf_(RTL8192CU_RADIOA_2T_INIT_TABLE, RfPath::A))
    return false;
  return this->init_phy_rf_(RTL8192CU_RADIOB_2T_INIT_TABLE, RfPath::B);
}

bool Rtl8192cu::power_on_() {
  int i;
  for (i = 100; i > 0 && !this->failed_; i--) {
    if (this->read8(R_APS_FSMCO) & B_APS_FSMCO_PFM_ALDN)
      break;
  }
  if (i == 0 || this->failed_)
    return false;

  this->write8(R_RSV_CTRL, 0x0);
  this->write8(R_SPS0_CTRL, 0x2b);
  this->delay_us(100);

  uint8_t val8 = this->read8(R_LDOV12D_CTRL);
  if (!(val8 & B_LDOV12D_ENABLE)) {
    val8 |= B_LDOV12D_ENABLE;
    this->write8(R_LDOV12D_CTRL, val8);

    this->delay_us(100);

    val8 = this->read8(R_SYS_ISO_CTRL);
    val8 &= static_cast<uint8_t>(~B_SYS_ISO_MD2PP);
    this->write8(R_SYS_ISO_CTRL, val8);
  }

  uint16_t val16 = this->read16(R_APS_FSMCO);
  val16 |= B_APS_FSMCO_MAC_ENABLE;
  this->write16(R_APS_FSMCO, val16);

  bool cleared = false;
  for (i = 1000; i > 0 && !this->failed_; i--) {
    if (!(this->read16(R_APS_FSMCO) & B_APS_FSMCO_MAC_ENABLE)) {
      cleared = true;
      break;
    }
  }
  if (!cleared)
    return false;

  val16 = B_APS_FSMCO_HW_SUSPEND | B_APS_FSMCO_ENABLE_POWERDOWN | B_APS_FSMCO_PFM_ALDN;
  this->write16(R_APS_FSMCO, val16);

  val16 = this->read16(R_SYS_ISO_CTRL);
  val16 &= static_cast<uint16_t>(~B_SYS_ISO_DIOR);
  this->write16(R_SYS_ISO_CTRL, val16);

  val8 = this->read8(R_APSD_CTRL);
  val8 &= static_cast<uint8_t>(~B_APSD_CTRL_OFF);
  this->write8(R_APSD_CTRL, val8);
  cleared = false;
  for (i = 200; i > 0 && !this->failed_; i--) {
    if (!(this->read8(R_APSD_CTRL) & B_APSD_CTRL_OFF_STATUS)) {
      cleared = true;
      break;
    }
  }
  if (!cleared)
    return false;

  val16 = this->read16(R_CR);
  val16 |= B_CR_HCI_TXDMA_ENABLE | B_CR_HCI_RXDMA_ENABLE | B_CR_TXDMA_ENABLE | B_CR_RXDMA_ENABLE |
           B_CR_PROTOCOL_ENABLE | B_CR_SCHEDULE_ENABLE | B_CR_MAC_TX_ENABLE | B_CR_MAC_RX_ENABLE;
  this->write16(R_CR, val16);

  this->write8(0xfe10, 0x19);
  return !this->failed_;
}

void Rtl8192cu::init_phy_bb_chip_() {
  uint8_t val8 = this->read8(R_AFE_PLL_CTRL);
  this->delay_us(2);
  val8 |= B_AFE_PLL_320_ENABLE;
  this->write8(R_AFE_PLL_CTRL, val8);
  this->delay_us(2);

  this->write8(R_AFE_PLL_CTRL + 1, 0xff);
  this->delay_us(2);

  uint16_t val16 = this->read16(R_SYS_FUNC);
  val16 |= B_SYS_FUNC_BB_GLB_RSTN | B_SYS_FUNC_BBRSTB;
  this->write16(R_SYS_FUNC, val16);

  uint32_t val32 = this->read32(R_AFE_XTAL_CTRL);
  val32 &= ~B_AFE_XTAL_RF_GATE;
  this->write32(R_AFE_XTAL_CTRL, val32);

  this->write8(R_RF_CTRL, B_RF_ENABLE | B_RF_RSTB | B_RF_SDMRSTB);

  if (this->tx_paths_ == 2) {
    this->init_phy_regs_(RTL8192CU_PHY_2T_INIT_TABLE);
  } else {
    this->init_phy_regs_(RTL8723A_PHY_1T_INIT_TABLE);
  }

  this->init_phy_regs_(RTL8XXX_AGC_STANDARD_TABLE);

  const uint32_t ldoa15 = B_LDOA15_ENABLE | B_LDOA15_OBUF;
  const uint32_t ldov12d = B_LDOV12D_ENABLE | (1u << 2) | (2u << B_LDOV12D_VADJ_SHIFT);
  const uint32_t ldohci12 = 0x57;
  const uint32_t lpldo = 1;
  val32 = (lpldo << 24) | (ldohci12 << 16) | (ldov12d << 8) | ldoa15;
  this->write32(R_LDOA15_CTRL, val32);
}

void Rtl8192cu::enable_rf_() {
  uint8_t val8 = this->read8(R_SPS0_CTRL);
  val8 |= (1u << 0) | (1u << 3);
  this->write8(R_SPS0_CTRL, val8);

  uint32_t val32 = this->read32(R_FPGA0_XAB_RF_PARM);
  val32 &= ~((1u << 4) | (1u << 5));
  val32 |= (1u << 3);
  if (this->rf_paths_ == 2) {
    val32 &= ~((1u << 20) | (1u << 21));
    val32 |= (1u << 19);
  }
  this->write32(R_FPGA0_XAB_RF_PARM, val32);

  val32 = this->read32(R_OFDM0_TRX_PATH_ENABLE);
  val32 &= ~B_OFDM_RF_PATH_TX_MASK;
  if (this->tx_paths_ == 2) {
    val32 |= B_OFDM_RF_PATH_TX_A | B_OFDM_RF_PATH_TX_B;
  } else if (this->rtl_chip_ == RtlId::R8192C || this->rtl_chip_ == RtlId::R8191C) {
    val32 |= B_OFDM_RF_PATH_TX_B;
  } else {
    val32 |= B_OFDM_RF_PATH_TX_A;
  }
  this->write32(R_OFDM0_TRX_PATH_ENABLE, val32);

  val32 = this->read32(R_FPGA0_RF_MODE);
  val32 &= ~B_FPGA_RF_MODE_JAPAN;
  this->write32(R_FPGA0_RF_MODE, val32);

  this->write32(R_RX_WAIT_CCA, this->rf_paths_ == 2 ? 0x63db25a0 : 0x631b25a0);

  this->write_rfreg(RfPath::A, B_RF6052_REG_AC, 0x32d95);
  if (this->rf_paths_ == 2)
    this->write_rfreg(RfPath::B, B_RF6052_REG_AC, 0x32d95);

  this->write8(R_TXPAUSE, 0x00);
}

void Rtl8192cu::config_channel_(uint8_t channel, bool ht) {
  uint8_t opmode = this->read8(R_BW_OPMODE);
  opmode |= B_BW_OPMODE_20MHZ;
  this->write8(R_BW_OPMODE, opmode);

  uint32_t val32 = this->read32(R_FPGA0_RF_MODE);
  val32 &= ~B_FPGA_RF_MODE;
  this->write32(R_FPGA0_RF_MODE, val32);

  val32 = this->read32(R_FPGA1_RF_MODE);
  val32 &= ~B_FPGA_RF_MODE;
  this->write32(R_FPGA1_RF_MODE, val32);

  val32 = this->read32(R_FPGA0_ANALOG2);
  val32 |= B_FPGA0_ANALOG2_20MHZ;
  this->write32(R_FPGA0_ANALOG2, val32);

  for (uint8_t i = 0; i < this->rf_paths_; i++) {
    const RfPath path = static_cast<RfPath>(i);
    val32 = this->read_rfreg(path, B_RF6052_REG_MODE_AG);
    val32 &= ~B_MODE_AG_CHANNEL_MASK;
    val32 |= channel;
    this->write_rfreg(path, B_RF6052_REG_MODE_AG, val32);
  }

  const uint8_t sifs = ht ? 0x0e : 0x0a;
  this->write8(R_SIFS_CCK + 1, sifs);
  this->write8(R_SIFS_OFDM + 1, sifs);

  this->write16(R_R2T_SIFS, 0x0808);
  this->write16(R_T2T_SIFS, 0x0a0a);

  for (uint8_t i = 0; i < this->rf_paths_; i++) {
    const RfPath path = static_cast<RfPath>(i);
    val32 = this->read_rfreg(path, B_RF6052_REG_MODE_AG);
    val32 &= ~B_MODE_AG_BW_MASK;
    val32 |= B_MODE_AG_CHANNEL_20MHZ;
    this->write_rfreg(path, B_RF6052_REG_MODE_AG, val32);
  }
}

void Rtl8192cu::set_tx_power_(uint8_t channel, bool ht40) {
  int group;
  if (channel < 4) {
    group = 0;
  } else if (channel < 10) {
    group = 1;
  } else {
    group = 2;
  }

  uint32_t cck[2] = {this->cck_a_[group], this->cck_b_[group]};
  for (auto &value : cck) {
    if (value > B_RF6052_MAX_TX_PWR)
      value = B_RF6052_MAX_TX_PWR;
  }

  uint32_t ofdmbase[2];
  ofdmbase[0] = static_cast<uint8_t>(this->ht40_a_[group] + this->ofdm_diff_[group].a);
  ofdmbase[1] = static_cast<uint8_t>(this->ht40_b_[group] + this->ofdm_diff_[group].b);

  uint32_t mcsbase[2] = {this->ht40_a_[group], this->ht40_b_[group]};
  if (!ht40) {
    mcsbase[0] = static_cast<uint8_t>(mcsbase[0] + this->ht20_diff_[group].a);
    mcsbase[1] = static_cast<uint8_t>(mcsbase[1] + this->ht20_diff_[group].b);
  }

  uint32_t val32 = this->read32(R_TX_AGC_A_CCK1_MCS32);
  val32 &= 0xffff00ff;
  val32 |= (cck[0] << 8);
  this->write32(R_TX_AGC_A_CCK1_MCS32, val32);

  val32 = this->read32(R_TX_AGC_B_CCK11_A_CCK2_11);
  val32 &= 0xff;
  val32 |= ((cck[0] << 8) | (cck[0] << 16) | (cck[0] << 24));
  this->write32(R_TX_AGC_B_CCK11_A_CCK2_11, val32);

  val32 = this->read32(R_TX_AGC_B_CCK11_A_CCK2_11);
  val32 &= 0xffffff00;
  val32 |= cck[1];
  this->write32(R_TX_AGC_B_CCK11_A_CCK2_11, val32);

  val32 = this->read32(R_TX_AGC_B_CCK1_55_MCS32);
  val32 &= 0xff;
  val32 |= ((cck[1] << 8) | (cck[1] << 16) | (cck[1] << 24));
  this->write32(R_TX_AGC_B_CCK1_55_MCS32, val32);

  const uint32_t ofdm_a = ofdmbase[0] | ofdmbase[0] << 8 | ofdmbase[0] << 16 | ofdmbase[0] << 24;
  const uint32_t ofdm_b = ofdmbase[1] | ofdmbase[1] << 8 | ofdmbase[1] << 16 | ofdmbase[1] << 24;

  this->write32(R_TX_AGC_A_RATE18_06, ofdm_a + POWER_BASE_0E00);
  this->write32(R_TX_AGC_B_RATE18_06, ofdm_b + POWER_BASE_0830);

  this->write32(R_TX_AGC_A_RATE54_24, ofdm_a + POWER_BASE_0E04);
  this->write32(R_TX_AGC_B_RATE54_24, ofdm_b + POWER_BASE_0834);

  const uint32_t mcs_a = mcsbase[0] | mcsbase[0] << 8 | mcsbase[0] << 16 | mcsbase[0] << 24;
  const uint32_t mcs_b = mcsbase[1] | mcsbase[1] << 8 | mcsbase[1] << 16 | mcsbase[1] << 24;

  this->write32(R_TX_AGC_A_MCS03_MCS00, mcs_a + POWER_BASE_0E10);
  this->write32(R_TX_AGC_B_MCS03_MCS00, mcs_b + POWER_BASE_083C);

  this->write32(R_TX_AGC_A_MCS07_MCS04, mcs_a + POWER_BASE_0E14);
  this->write32(R_TX_AGC_B_MCS07_MCS04, mcs_b + POWER_BASE_0848);

  this->write32(R_TX_AGC_A_MCS11_MCS08, mcs_a + POWER_BASE_0E18);
  this->write32(R_TX_AGC_B_MCS11_MCS08, mcs_b + POWER_BASE_084C);

  this->write32(R_TX_AGC_A_MCS15_MCS12, mcs_a + POWER_BASE_0E1C);
  int val8 = static_cast<int>((mcs_a + POWER_BASE_0E1C) >> 24);
  for (int i = 0; i < 3; i++) {
    const int base = i != 2 ? 8 : 6;
    val8 = val8 - base > 0 ? val8 - base : 0;
    this->write8(R_OFDM0_XC_TX_IQ_IMBALANCE + i, static_cast<uint8_t>(val8));
  }

  this->write32(R_TX_AGC_B_MCS15_MCS12, mcs_b + POWER_BASE_0868);
  val8 = static_cast<int>((mcs_b + POWER_BASE_0868) >> 24);
  for (int i = 0; i < 3; i++) {
    const int base = i != 2 ? 8 : 6;
    val8 = val8 - base > 0 ? val8 - base : 0;
    this->write8(R_OFDM0_XD_TX_IQ_IMBALANCE + i, static_cast<uint8_t>(val8));
  }
}

int Rtl8192cu::iqk_path_a_() {
  int result = 0;

  this->write32(R_TX_IQK_TONE_A, 0x10008c1f);
  this->write32(R_RX_IQK_TONE_A, 0x10008c1f);
  this->write32(R_TX_IQK_PI_A, 0x82140102);

  this->write32(R_RX_IQK_PI_A, this->rf_paths_ > 1 ? 0x28160202 : 0x28160502);

  if (this->rf_paths_ > 1) {
    this->write32(R_TX_IQK_TONE_B, 0x10008c22);
    this->write32(R_RX_IQK_TONE_B, 0x10008c22);
    this->write32(R_TX_IQK_PI_B, 0x82140102);
    this->write32(R_RX_IQK_PI_B, 0x28160202);
  }

  this->write32(R_IQK_AGC_RSP, 0x001028d1);

  this->write32(R_IQK_AGC_PTS, 0xf9000000);
  this->write32(R_IQK_AGC_PTS, 0xf8000000);

  this->delay_ms(1);

  const uint32_t reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_e94 = this->read32(R_TX_POWER_BEFORE_IQK_A);
  const uint32_t reg_e9c = this->read32(R_TX_POWER_AFTER_IQK_A);
  const uint32_t reg_ea4 = this->read32(R_RX_POWER_BEFORE_IQK_A_2);

  if (!(reg_eac & (1u << 28)) && ((reg_e94 & 0x03ff0000) != 0x01420000) && ((reg_e9c & 0x03ff0000) != 0x00420000)) {
    result |= 0x01;
  } else {
    return result;
  }

  if (!(reg_eac & (1u << 27)) && ((reg_ea4 & 0x03ff0000) != 0x01320000) && ((reg_eac & 0x03ff0000) != 0x00360000))
    result |= 0x02;

  return result;
}

int Rtl8192cu::iqk_path_b_() {
  int result = 0;

  this->write32(R_IQK_AGC_CONT, 0x00000002);
  this->write32(R_IQK_AGC_CONT, 0x00000000);

  this->delay_ms(1);

  const uint32_t reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_eb4 = this->read32(R_TX_POWER_BEFORE_IQK_B);
  const uint32_t reg_ebc = this->read32(R_TX_POWER_AFTER_IQK_B);
  const uint32_t reg_ec4 = this->read32(R_RX_POWER_BEFORE_IQK_B_2);
  const uint32_t reg_ecc = this->read32(R_RX_POWER_AFTER_IQK_B_2);

  if (!(reg_eac & (1u << 31)) && ((reg_eb4 & 0x03ff0000) != 0x01420000) && ((reg_ebc & 0x03ff0000) != 0x00420000)) {
    result |= 0x01;
  } else {
    return result;
  }

  if (!(reg_eac & (1u << 30)) && (((reg_ec4 & 0x03ff0000) >> 16) != 0x132) && (((reg_ecc & 0x03ff0000) >> 16) != 0x36))
    result |= 0x02;

  return result;
}

void Rtl8192cu::iqcalibrate_(int result[][8], int t) {
  static const uint16_t ADDA[16] = {R_FPGA0_XCD_SWITCH_CTRL, R_BLUETOOTH, R_RX_WAIT_CCA, R_TX_CCK_RFON,
                                    R_TX_CCK_BBON, R_TX_OFDM_RFON, R_TX_OFDM_BBON, R_TX_TO_RX,
                                    R_TX_TO_TX, R_RX_CCK, R_RX_OFDM, R_RX_WAIT_RIFS,
                                    R_RX_TO_RX, R_STANDBY, R_SLEEP, R_PMPD_ANAEN};
  static const uint16_t MAC[4] = {R_TXPAUSE, R_BEACON_CTRL, R_BEACON_CTRL_1, R_GPIO_MUXCFG};
  static const uint16_t BB[9] = {R_OFDM0_TRX_PATH_ENABLE, R_OFDM0_TR_MUX_PAR, R_FPGA0_XCD_RF_SW_CTRL,
                                 R_CONFIG_ANT_A, R_CONFIG_ANT_B, R_FPGA0_XAB_RF_SW_CTRL,
                                 R_FPGA0_XA_RF_INT_OE, R_FPGA0_XB_RF_INT_OE, R_FPGA0_RF_MODE};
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
    if (val32 & B_FPGA0_HSSI_PARM1_PI)
      this->pi_enabled_ = true;
  }

  if (!this->pi_enabled_) {
    this->write32(R_FPGA0_XA_HSSI_PARM1, 0x01000100);
    this->write32(R_FPGA0_XB_HSSI_PARM1, 0x01000100);
  }

  val32 = this->read32(R_FPGA0_RF_MODE);
  val32 &= ~B_FPGA_RF_MODE_CCK;
  this->write32(R_FPGA0_RF_MODE, val32);

  this->write32(R_OFDM0_TRX_PATH_ENABLE, 0x03a05600);
  this->write32(R_OFDM0_TR_MUX_PAR, 0x000800e4);
  this->write32(R_FPGA0_XCD_RF_SW_CTRL, 0x22204000);

  if (!this->no_pape_) {
    val32 = this->read32(R_FPGA0_XAB_RF_SW_CTRL);
    val32 |= (B_FPGA0_RF_PAPE | (B_FPGA0_RF_PAPE << B_FPGA0_RF_BD_CTRL_SHIFT));
    this->write32(R_FPGA0_XAB_RF_SW_CTRL, val32);
  }

  val32 = this->read32(R_FPGA0_XA_RF_INT_OE);
  val32 &= ~(1u << 10);
  this->write32(R_FPGA0_XA_RF_INT_OE, val32);
  val32 = this->read32(R_FPGA0_XB_RF_INT_OE);
  val32 &= ~(1u << 10);
  this->write32(R_FPGA0_XB_RF_INT_OE, val32);

  if (this->tx_paths_ > 1) {
    this->write32(R_FPGA0_XA_LSSI_PARM, 0x00010000);
    this->write32(R_FPGA0_XB_LSSI_PARM, 0x00010000);
  }

  this->mac_calibration_(MAC, this->mac_backup_);

  this->write32(R_CONFIG_ANT_A, 0x00080000);

  if (this->tx_paths_ > 1)
    this->write32(R_CONFIG_ANT_B, 0x00080000);

  this->write32(R_FPGA0_IQK, 0x80800000);
  this->write32(R_TX_IQK, 0x01007c00);
  this->write32(R_RX_IQK, 0x01004800);

  for (int i = 0; i < retry; i++) {
    const int path_a_ok = this->iqk_path_a_();
    if (path_a_ok == 0x03) {
      val32 = this->read32(R_TX_POWER_BEFORE_IQK_A);
      result[t][0] = (val32 >> 16) & 0x3ff;
      val32 = this->read32(R_TX_POWER_AFTER_IQK_A);
      result[t][1] = (val32 >> 16) & 0x3ff;
      val32 = this->read32(R_RX_POWER_BEFORE_IQK_A_2);
      result[t][2] = (val32 >> 16) & 0x3ff;
      val32 = this->read32(R_RX_POWER_AFTER_IQK_A_2);
      result[t][3] = (val32 >> 16) & 0x3ff;
      break;
    }
    if (i == (retry - 1) && path_a_ok == 0x01) {
      val32 = this->read32(R_TX_POWER_BEFORE_IQK_A);
      result[t][0] = (val32 >> 16) & 0x3ff;
      val32 = this->read32(R_TX_POWER_AFTER_IQK_A);
      result[t][1] = (val32 >> 16) & 0x3ff;
    }
  }

  if (this->tx_paths_ > 1) {
    this->write32(R_FPGA0_IQK, 0x0);
    this->write32(R_FPGA0_XA_LSSI_PARM, 0x00010000);
    this->write32(R_FPGA0_IQK, 0x80800000);

    this->path_adda_on_(ADDA, false);

    for (int i = 0; i < retry; i++) {
      const int path_b_ok = this->iqk_path_b_();
      if (path_b_ok == 0x03) {
        val32 = this->read32(R_TX_POWER_BEFORE_IQK_B);
        result[t][4] = (val32 >> 16) & 0x3ff;
        val32 = this->read32(R_TX_POWER_AFTER_IQK_B);
        result[t][5] = (val32 >> 16) & 0x3ff;
        val32 = this->read32(R_RX_POWER_BEFORE_IQK_B_2);
        result[t][6] = (val32 >> 16) & 0x3ff;
        val32 = this->read32(R_RX_POWER_AFTER_IQK_B_2);
        result[t][7] = (val32 >> 16) & 0x3ff;
        break;
      }
      if (i == (retry - 1) && path_b_ok == 0x01) {
        val32 = this->read32(R_TX_POWER_BEFORE_IQK_B);
        result[t][4] = (val32 >> 16) & 0x3ff;
        val32 = this->read32(R_TX_POWER_AFTER_IQK_B);
        result[t][5] = (val32 >> 16) & 0x3ff;
      }
    }
  }

  this->write32(R_FPGA0_IQK, 0);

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
  if (this->tx_paths_ > 1)
    this->write32(R_FPGA0_XB_LSSI_PARM, 0x00032ed3);

  this->write32(R_TX_IQK_TONE_A, 0x01008c00);
  this->write32(R_RX_IQK_TONE_A, 0x01008c00);
}

void Rtl8192cu::phy_iq_calibrate_() {
  int result[4][8];
  std::memset(result, 0, sizeof(result));
  int candidate = -1;

  for (int i = 0; i < 3; i++) {
    this->iqcalibrate_(result, i);

    if (i == 1 && this->simularity_compare_(result, 0, 1)) {
      candidate = 0;
      break;
    }

    if (i == 2) {
      if (this->simularity_compare_(result, 0, 2)) {
        candidate = 0;
        break;
      }
      if (this->simularity_compare_(result, 1, 2)) {
        candidate = 1;
      } else {
        int reg_tmp = 0;
        for (int j = 0; j < 8; j++)
          reg_tmp += result[3][j];
        candidate = reg_tmp != 0 ? 3 : -1;
      }
    }
  }

  if (candidate < 0)
    return;

  if (result[candidate][0] != 0)
    this->fill_iqk_matrix_a_(true, result, candidate, result[candidate][2] == 0);

  if (this->tx_paths_ > 1 && result[candidate][4] != 0)
    this->fill_iqk_matrix_b_(true, result, candidate, result[candidate][6] == 0);
}

void Rtl8192cu::usb_quirks_() {
  this->write8(0xfe40, 0xe0);
  this->write8(0xfe41, 0x8d);
  this->write8(0xfe42, 0x80);
  this->write32(R_TXDMA_OFFSET_CHK, 0xfd0320);

  if (this->chip_cut_ != 0 || !this->vendor_umc_) {
    this->write8(0xfe40, 0xe6);
    this->write8(0xfe41, 0x94);
    this->write8(0xfe42, 0x80);

    this->write8(0xfe40, 0xe0);
    this->write8(0xfe41, 0x19);
    this->write8(0xfe42, 0x80);

    this->write8(0xfe40, 0xe5);
    this->write8(0xfe41, 0x91);
    this->write8(0xfe42, 0x80);

    this->write8(0xfe40, 0xe2);
    this->write8(0xfe41, 0x81);
    this->write8(0xfe42, 0x80);
  }
}

void Rtl8192cu::init_aggregation_() {
  uint8_t usb_spec = this->read8(R_USB_SPECIAL_OPTION);
  usb_spec &= static_cast<uint8_t>(~B_USB_SPEC_USB_AGG_ENABLE);
  this->write8(R_USB_SPECIAL_OPTION, usb_spec);

  uint8_t agg_ctrl = this->read8(R_TRXDMA_CTRL);
  agg_ctrl &= static_cast<uint8_t>(~B_TRXDMA_CTRL_RXDMA_AGG_EN);
  this->write8(R_TRXDMA_CTRL, agg_ctrl);
}

int8_t Rtl8192cu::cck_rssi_(uint8_t report) {
  int rx_pwr_all = 0;
  switch (report & 0xc0) {
    case 0xc0:
      rx_pwr_all = -46 - (report & 0x3e);
      break;
    case 0x80:
      rx_pwr_all = -26 - (report & 0x3e);
      break;
    case 0x40:
      rx_pwr_all = -12 - (report & 0x3e);
      break;
    default:
      rx_pwr_all = 16 - (report & 0x3e);
      break;
  }
  return static_cast<int8_t>(rx_pwr_all);
}

RtlChip *create_rtl8192cu(void *memory, ChipBus *bus, uint8_t out_endpoints) {
  static_assert(sizeof(Rtl8192cu) <= RTL_CHIP_OBJECT_MAX, "chip object too large");
  return new (memory) Rtl8192cu(bus, out_endpoints);
}

}

#endif
