// Tables after Linux rtl8xxxu, GPL-2.0-only: see NOTICE.md
#include "rtl_chip.h"

#ifdef USE_USB_WIFI

#include "rtl_regs.h"

#include "esphome/core/log.h"

#include "esp_heap_caps.h"

#include <cstring>
#include <new>

namespace esphome::usb_wifi {

static const char *const TAG = "usb_wifi.8192e";

static const RegValue8 RTL8192E_MAC_INIT_TABLE[] = {
    {0x011, 0xeb}, {0x012, 0x07}, {0x014, 0x75}, {0x303, 0xa7}, {0x428, 0x0a}, {0x429, 0x10}, {0x430, 0x00},
    {0x431, 0x00}, {0x432, 0x00}, {0x433, 0x01}, {0x434, 0x04}, {0x435, 0x05}, {0x436, 0x07}, {0x437, 0x08},
    {0x43c, 0x04}, {0x43d, 0x05}, {0x43e, 0x07}, {0x43f, 0x08}, {0x440, 0x5d}, {0x441, 0x01}, {0x442, 0x00},
    {0x444, 0x10}, {0x445, 0x00}, {0x446, 0x00}, {0x447, 0x00}, {0x448, 0x00}, {0x449, 0xf0}, {0x44a, 0x0f},
    {0x44b, 0x3e}, {0x44c, 0x10}, {0x44d, 0x00}, {0x44e, 0x00}, {0x44f, 0x00}, {0x450, 0x00}, {0x451, 0xf0},
    {0x452, 0x0f}, {0x453, 0x00}, {0x456, 0x5e}, {0x460, 0x66}, {0x461, 0x66}, {0x4c8, 0xff}, {0x4c9, 0x08},
    {0x4cc, 0xff}, {0x4cd, 0xff}, {0x4ce, 0x01}, {0x500, 0x26}, {0x501, 0xa2}, {0x502, 0x2f}, {0x503, 0x00},
    {0x504, 0x28}, {0x505, 0xa3}, {0x506, 0x5e}, {0x507, 0x00}, {0x508, 0x2b}, {0x509, 0xa4}, {0x50a, 0x5e},
    {0x50b, 0x00}, {0x50c, 0x4f}, {0x50d, 0xa4}, {0x50e, 0x00}, {0x50f, 0x00}, {0x512, 0x1c}, {0x514, 0x0a},
    {0x516, 0x0a}, {0x525, 0x4f}, {0x540, 0x12}, {0x541, 0x64}, {0x550, 0x10}, {0x551, 0x10}, {0x559, 0x02},
    {0x55c, 0x50}, {0x55d, 0xff}, {0x605, 0x30}, {0x608, 0x0e}, {0x609, 0x2a}, {0x620, 0xff}, {0x621, 0xff},
    {0x622, 0xff}, {0x623, 0xff}, {0x624, 0xff}, {0x625, 0xff}, {0x626, 0xff}, {0x627, 0xff}, {0x638, 0x50},
    {0x63c, 0x0a}, {0x63d, 0x0a}, {0x63e, 0x0e}, {0x63f, 0x0e}, {0x640, 0x40}, {0x642, 0x40}, {0x643, 0x00},
    {0x652, 0xc8}, {0x66e, 0x05}, {0x700, 0x21}, {0x701, 0x43}, {0x702, 0x65}, {0x703, 0x87}, {0x708, 0x21},
    {0x709, 0x43}, {0x70a, 0x65}, {0x70b, 0x87}, {0xffff, 0xff},
};

static const RegValue32 RTL8192EU_PHY_INIT_TABLE[] = {
    {0x800, 0x80040000}, {0x804, 0x00000003}, {0x808, 0x0000fc00}, {0x80c, 0x0000000a}, {0x810, 0x10001331},
    {0x814, 0x020c3d10}, {0x818, 0x02220385}, {0x81c, 0x00000000}, {0x820, 0x01000100}, {0x824, 0x00390204},
    {0x828, 0x01000100}, {0x82c, 0x00390204}, {0x830, 0x32323232}, {0x834, 0x30303030}, {0x838, 0x30303030},
    {0x83c, 0x30303030}, {0x840, 0x00010000}, {0x844, 0x00010000}, {0x848, 0x28282828}, {0x84c, 0x28282828},
    {0x850, 0x00000000}, {0x854, 0x00000000}, {0x858, 0x009a009a}, {0x85c, 0x01000014}, {0x860, 0x66f60000},
    {0x864, 0x061f0000}, {0x868, 0x30303030}, {0x86c, 0x30303030}, {0x870, 0x00000000}, {0x874, 0x55004200},
    {0x878, 0x08080808}, {0x87c, 0x00000000}, {0x880, 0xb0000c1c}, {0x884, 0x00000001}, {0x888, 0x00000000},
    {0x88c, 0xcc0000c0}, {0x890, 0x00000800}, {0x894, 0xfffffffe}, {0x898, 0x40302010}, {0x900, 0x00000000},
    {0x904, 0x00000023}, {0x908, 0x00000000}, {0x90c, 0x81121313}, {0x910, 0x806c0001}, {0x914, 0x00000001},
    {0x918, 0x00000000}, {0x91c, 0x00010000}, {0x924, 0x00000001}, {0x928, 0x00000000}, {0x92c, 0x00000000},
    {0x930, 0x00000000}, {0x934, 0x00000000}, {0x938, 0x00000000}, {0x93c, 0x00000000}, {0x940, 0x00000000},
    {0x944, 0x00000000}, {0x94c, 0x00000008}, {0xa00, 0x00d0c7c8}, {0xa04, 0x81ff000c}, {0xa08, 0x8c838300},
    {0xa0c, 0x2e68120f}, {0xa10, 0x95009b78}, {0xa14, 0x1114d028}, {0xa18, 0x00881117}, {0xa1c, 0x89140f00},
    {0xa20, 0x1a1b0000}, {0xa24, 0x090e1317}, {0xa28, 0x00000204}, {0xa2c, 0x00d30000}, {0xa70, 0x101fff00},
    {0xa74, 0x00000007}, {0xa78, 0x00000900}, {0xa7c, 0x225b0606}, {0xa80, 0x218075b1}, {0xb38, 0x00000000},
    {0xc00, 0x48071d40}, {0xc04, 0x03a05633}, {0xc08, 0x000000e4}, {0xc0c, 0x6c6c6c6c}, {0xc10, 0x08800000},
    {0xc14, 0x40000100}, {0xc18, 0x08800000}, {0xc1c, 0x40000100}, {0xc20, 0x00000000}, {0xc24, 0x00000000},
    {0xc28, 0x00000000}, {0xc2c, 0x00000000}, {0xc30, 0x69e9ac47}, {0xc34, 0x469652af}, {0xc38, 0x49795994},
    {0xc3c, 0x0a97971c}, {0xc40, 0x1f7c403f}, {0xc44, 0x000100b7}, {0xc48, 0xec020107}, {0xc4c, 0x007f037f},
    {0xc50, 0x00340020}, {0xc54, 0x0080801f}, {0xc58, 0x00000020}, {0xc5c, 0x00248492}, {0xc60, 0x00000000},
    {0xc64, 0x7112848b}, {0xc68, 0x47c00bff}, {0xc6c, 0x00000036}, {0xc70, 0x00000600}, {0xc74, 0x02013169},
    {0xc78, 0x0000001f}, {0xc7c, 0x00b91612}, {0xc80, 0x40000100}, {0xc84, 0x21f60000}, {0xc88, 0x40000100},
    {0xc8c, 0xa0e40000}, {0xc90, 0x00121820}, {0xc94, 0x00000000}, {0xc98, 0x00121820}, {0xc9c, 0x00007f7f},
    {0xca0, 0x00000000}, {0xca4, 0x000300a0}, {0xca8, 0x00000000}, {0xcac, 0x00000000}, {0xcb0, 0x00000000},
    {0xcb4, 0x00000000}, {0xcb8, 0x00000000}, {0xcbc, 0x28000000}, {0xcc0, 0x00000000}, {0xcc4, 0x00000000},
    {0xcc8, 0x00000000}, {0xccc, 0x00000000}, {0xcd0, 0x00000000}, {0xcd4, 0x00000000}, {0xcd8, 0x64b22427},
    {0xcdc, 0x00766932}, {0xce0, 0x00222222}, {0xce4, 0x00040000}, {0xce8, 0x77644302}, {0xcec, 0x2f97d40c},
    {0xd00, 0x00080740}, {0xd04, 0x00020403}, {0xd08, 0x0000907f}, {0xd0c, 0x20010201}, {0xd10, 0xa0633333},
    {0xd14, 0x3333bc43}, {0xd18, 0x7a8f5b6b}, {0xd1c, 0x0000007f}, {0xd2c, 0xcc979975}, {0xd30, 0x00000000},
    {0xd34, 0x80608000}, {0xd38, 0x00000000}, {0xd3c, 0x00127353}, {0xd40, 0x00000000}, {0xd44, 0x00000000},
    {0xd48, 0x00000000}, {0xd4c, 0x00000000}, {0xd50, 0x6437140a}, {0xd54, 0x00000000}, {0xd58, 0x00000282},
    {0xd5c, 0x30032064}, {0xd60, 0x4653de68}, {0xd64, 0x04518a3c}, {0xd68, 0x00002101}, {0xd6c, 0x2a201c16},
    {0xd70, 0x1812362e}, {0xd74, 0x322c2220}, {0xd78, 0x000e3c24}, {0xd80, 0x01081008}, {0xd84, 0x00000800},
    {0xd88, 0xf0b50000}, {0xe00, 0x30303030}, {0xe04, 0x30303030}, {0xe08, 0x03903030}, {0xe10, 0x30303030},
    {0xe14, 0x30303030}, {0xe18, 0x30303030}, {0xe1c, 0x30303030}, {0xe28, 0x00000000}, {0xe30, 0x1000dc1f},
    {0xe34, 0x10008c1f}, {0xe38, 0x02140102}, {0xe3c, 0x681604c2}, {0xe40, 0x01007c00}, {0xe44, 0x01004800},
    {0xe48, 0xfb000000}, {0xe4c, 0x000028d1}, {0xe50, 0x1000dc1f}, {0xe54, 0x10008c1f}, {0xe58, 0x02140102},
    {0xe5c, 0x28160d05}, {0xe60, 0x00000008}, {0xe68, 0x0fc05656}, {0xe6c, 0x03c09696}, {0xe70, 0x03c09696},
    {0xe74, 0x0c005656}, {0xe78, 0x0c005656}, {0xe7c, 0x0c005656}, {0xe80, 0x0c005656}, {0xe84, 0x03c09696},
    {0xe88, 0x0c005656}, {0xe8c, 0x03c09696}, {0xed0, 0x03c09696}, {0xed4, 0x03c09696}, {0xed8, 0x03c09696},
    {0xedc, 0x0000d6d6}, {0xee0, 0x0000d6d6}, {0xeec, 0x0fc01616}, {0xee4, 0xb0000c1c}, {0xee8, 0x00000001},
    {0xf14, 0x00000003}, {0xf4c, 0x00000000}, {0xf00, 0x00000300}, {0xffff, 0xffffffff},
};

static const RegValue32 RTL8192EU_AGC_STD_TABLE[] = {
    {0xc78, 0xfb000001}, {0xc78, 0xfb010001}, {0xc78, 0xfb020001}, {0xc78, 0xfb030001}, {0xc78, 0xfb040001},
    {0xc78, 0xfb050001}, {0xc78, 0xfa060001}, {0xc78, 0xf9070001}, {0xc78, 0xf8080001}, {0xc78, 0xf7090001},
    {0xc78, 0xf60a0001}, {0xc78, 0xf50b0001}, {0xc78, 0xf40c0001}, {0xc78, 0xf30d0001}, {0xc78, 0xf20e0001},
    {0xc78, 0xf10f0001}, {0xc78, 0xf0100001}, {0xc78, 0xef110001}, {0xc78, 0xee120001}, {0xc78, 0xed130001},
    {0xc78, 0xec140001}, {0xc78, 0xeb150001}, {0xc78, 0xea160001}, {0xc78, 0xe9170001}, {0xc78, 0xe8180001},
    {0xc78, 0xe7190001}, {0xc78, 0xc81a0001}, {0xc78, 0xc71b0001}, {0xc78, 0xc61c0001}, {0xc78, 0x071d0001},
    {0xc78, 0x061e0001}, {0xc78, 0x051f0001}, {0xc78, 0x04200001}, {0xc78, 0x03210001}, {0xc78, 0xaa220001},
    {0xc78, 0xa9230001}, {0xc78, 0xa8240001}, {0xc78, 0xa7250001}, {0xc78, 0xa6260001}, {0xc78, 0x85270001},
    {0xc78, 0x84280001}, {0xc78, 0x83290001}, {0xc78, 0x252a0001}, {0xc78, 0x242b0001}, {0xc78, 0x232c0001},
    {0xc78, 0x222d0001}, {0xc78, 0x672e0001}, {0xc78, 0x662f0001}, {0xc78, 0x65300001}, {0xc78, 0x64310001},
    {0xc78, 0x63320001}, {0xc78, 0x62330001}, {0xc78, 0x61340001}, {0xc78, 0x45350001}, {0xc78, 0x44360001},
    {0xc78, 0x43370001}, {0xc78, 0x42380001}, {0xc78, 0x41390001}, {0xc78, 0x403a0001}, {0xc78, 0x403b0001},
    {0xc78, 0x403c0001}, {0xc78, 0x403d0001}, {0xc78, 0x403e0001}, {0xc78, 0x403f0001}, {0xc78, 0xfb400001},
    {0xc78, 0xfb410001}, {0xc78, 0xfb420001}, {0xc78, 0xfb430001}, {0xc78, 0xfb440001}, {0xc78, 0xfb450001},
    {0xc78, 0xfa460001}, {0xc78, 0xf9470001}, {0xc78, 0xf8480001}, {0xc78, 0xf7490001}, {0xc78, 0xf64a0001},
    {0xc78, 0xf54b0001}, {0xc78, 0xf44c0001}, {0xc78, 0xf34d0001}, {0xc78, 0xf24e0001}, {0xc78, 0xf14f0001},
    {0xc78, 0xf0500001}, {0xc78, 0xef510001}, {0xc78, 0xee520001}, {0xc78, 0xed530001}, {0xc78, 0xec540001},
    {0xc78, 0xeb550001}, {0xc78, 0xea560001}, {0xc78, 0xe9570001}, {0xc78, 0xe8580001}, {0xc78, 0xe7590001},
    {0xc78, 0xe65a0001}, {0xc78, 0xe55b0001}, {0xc78, 0xe45c0001}, {0xc78, 0xe35d0001}, {0xc78, 0xe25e0001},
    {0xc78, 0xe15f0001}, {0xc78, 0x8a600001}, {0xc78, 0x89610001}, {0xc78, 0x88620001}, {0xc78, 0x87630001},
    {0xc78, 0x86640001}, {0xc78, 0x85650001}, {0xc78, 0x84660001}, {0xc78, 0x83670001}, {0xc78, 0x82680001},
    {0xc78, 0x6b690001}, {0xc78, 0x6a6a0001}, {0xc78, 0x696b0001}, {0xc78, 0x686c0001}, {0xc78, 0x676d0001},
    {0xc78, 0x666e0001}, {0xc78, 0x656f0001}, {0xc78, 0x64700001}, {0xc78, 0x63710001}, {0xc78, 0x62720001},
    {0xc78, 0x61730001}, {0xc78, 0x49740001}, {0xc78, 0x48750001}, {0xc78, 0x47760001}, {0xc78, 0x46770001},
    {0xc78, 0x45780001}, {0xc78, 0x44790001}, {0xc78, 0x437a0001}, {0xc78, 0x427b0001}, {0xc78, 0x417c0001},
    {0xc78, 0x407d0001}, {0xc78, 0x407e0001}, {0xc78, 0x407f0001}, {0xc50, 0x00040022}, {0xc50, 0x00040020},
    {0xffff, 0xffffffff},
};

static const RfValue RTL8192EU_RADIOA_INIT_TABLE[] = {
    {0x7f, 0x00000082}, {0x81, 0x0003fc00}, {0x00, 0x00030000}, {0x08, 0x00008400}, {0x18, 0x00000407},
    {0x19, 0x00000012}, {0x1b, 0x00000064}, {0x1e, 0x00080009}, {0x1f, 0x00000880}, {0x2f, 0x0001a060},
    {0x3f, 0x00000000}, {0x42, 0x000060c0}, {0x57, 0x000d0000}, {0x58, 0x000be180}, {0x67, 0x00001552},
    {0x83, 0x00000000}, {0xb0, 0x000ff9f1}, {0xb1, 0x00055418}, {0xb2, 0x0008cc00}, {0xb4, 0x00043083},
    {0xb5, 0x00008166}, {0xb6, 0x0000803e}, {0xb7, 0x0001c69f}, {0xb8, 0x0000407f}, {0xb9, 0x00080001},
    {0xba, 0x00040001}, {0xbb, 0x00000400}, {0xbf, 0x000c0000}, {0xc2, 0x00002400}, {0xc3, 0x00000009},
    {0xc4, 0x00040c91}, {0xc5, 0x00099999}, {0xc6, 0x000000a3}, {0xc7, 0x00088820}, {0xc8, 0x00076c06},
    {0xc9, 0x00000000}, {0xca, 0x00080000}, {0xdf, 0x00000180}, {0xef, 0x000001a0}, {0x51, 0x00069545},
    {0x52, 0x0007e45e}, {0x53, 0x00000071}, {0x56, 0x00051ff3}, {0x35, 0x000000a8}, {0x35, 0x000001e2},
    {0x35, 0x000002a8}, {0x36, 0x00001c24}, {0x36, 0x00009c24}, {0x36, 0x00011c24}, {0x36, 0x00019c24},
    {0x18, 0x00000c07}, {0x5a, 0x00048000}, {0x19, 0x000739d0}, {0x34, 0x0000add7}, {0x34, 0x00009dd4},
    {0x34, 0x00008dd1}, {0x34, 0x00007dce}, {0x34, 0x00006dcb}, {0x34, 0x00005dc8}, {0x34, 0x00004dc5},
    {0x34, 0x000034cc}, {0x34, 0x0000244f}, {0x34, 0x0000144c}, {0x34, 0x00000014}, {0x00, 0x00030159},
    {0x84, 0x00068180}, {0x86, 0x0000014e}, {0x87, 0x00048e00}, {0x8e, 0x00065540}, {0x8f, 0x00088000},
    {0xef, 0x000020a0}, {0x3b, 0x000f02b0}, {0x3b, 0x000ef7b0}, {0x3b, 0x000d4fb0}, {0x3b, 0x000cf060},
    {0x3b, 0x000b0090}, {0x3b, 0x000a0080}, {0x3b, 0x00090080}, {0x3b, 0x0008f780}, {0x3b, 0x00078730},
    {0x3b, 0x00060fb0}, {0x3b, 0x0005ffa0}, {0x3b, 0x00040620}, {0x3b, 0x00037090}, {0x3b, 0x00020080},
    {0x3b, 0x0001f060}, {0x3b, 0x0000ffb0}, {0xef, 0x000000a0}, {0xfe, 0x00000000}, {0x18, 0x0000fc07},
    {0xfe, 0x00000000}, {0xfe, 0x00000000}, {0xfe, 0x00000000}, {0xfe, 0x00000000}, {0x1e, 0x00000001},
    {0x1f, 0x00080000}, {0x00, 0x00033e70}, {0xff, 0xffffffff},
};

static const RfValue RTL8192EU_RADIOB_INIT_TABLE[] = {
    {0x7f, 0x00000082}, {0x81, 0x0003fc00}, {0x00, 0x00030000}, {0x08, 0x00008400}, {0x18, 0x00000407},
    {0x19, 0x00000012}, {0x1b, 0x00000064}, {0x1e, 0x00080009}, {0x1f, 0x00000880}, {0x2f, 0x0001a060},
    {0x3f, 0x00000000}, {0x42, 0x000060c0}, {0x57, 0x000d0000}, {0x58, 0x000be180}, {0x67, 0x00001552},
    {0x7f, 0x00000082}, {0x81, 0x0003f000}, {0x83, 0x00000000}, {0xdf, 0x00000180}, {0xef, 0x000001a0},
    {0x51, 0x00069545}, {0x52, 0x0007e42e}, {0x53, 0x00000071}, {0x56, 0x00051ff3}, {0x35, 0x000000a8},
    {0x35, 0x000001e0}, {0x35, 0x000002a8}, {0x36, 0x00001ca8}, {0x36, 0x00009c24}, {0x36, 0x00011c24},
    {0x36, 0x00019c24}, {0x18, 0x00000c07}, {0x5a, 0x00048000}, {0x19, 0x000739d0}, {0x34, 0x0000add7},
    {0x34, 0x00009dd4}, {0x34, 0x00008dd1}, {0x34, 0x00007dce}, {0x34, 0x00006dcb}, {0x34, 0x00005dc8},
    {0x34, 0x00004dc5}, {0x34, 0x000034cc}, {0x34, 0x0000244f}, {0x34, 0x0000144c}, {0x34, 0x00000014},
    {0x00, 0x00030159}, {0x84, 0x00068180}, {0x86, 0x000000ce}, {0x87, 0x00048a00}, {0x8e, 0x00065540},
    {0x8f, 0x00088000}, {0xef, 0x000020a0}, {0x3b, 0x000f02b0}, {0x3b, 0x000ef7b0}, {0x3b, 0x000d4fb0},
    {0x3b, 0x000cf060}, {0x3b, 0x000b0090}, {0x3b, 0x000a0080}, {0x3b, 0x00090080}, {0x3b, 0x0008f780},
    {0x3b, 0x00078730}, {0x3b, 0x00060fb0}, {0x3b, 0x0005ffa0}, {0x3b, 0x00040620}, {0x3b, 0x00037090},
    {0x3b, 0x00020080}, {0x3b, 0x0001f060}, {0x3b, 0x0000ffb0}, {0xef, 0x000000a0}, {0x00, 0x00010159},
    {0xfe, 0x00000000}, {0xfe, 0x00000000}, {0xfe, 0x00000000}, {0xfe, 0x00000000}, {0x1e, 0x00000001},
    {0x1f, 0x00080000}, {0x00, 0x00033e70}, {0xff, 0xffffffff},
};

static constexpr size_t TX_DESC_SIZE = 40;
static constexpr size_t RX_DESC_SIZE = 24;
static constexpr uint16_t EFUSE_ID = 0x8129;
static constexpr size_t EFUSE_TX_POWER_A = 0x10;
static constexpr size_t EFUSE_TX_POWER_B = 0x3a;
static constexpr size_t EFUSE_XTAL_K = 0xb9;
static constexpr size_t EFUSE_MAC = 0xd7;
static constexpr uint8_t TX_COUNT = 4;
static constexpr uint8_t GROUPS = 6;
static constexpr uint8_t HT40_GROUPS = 5;
static constexpr uint8_t MACID_ROLE_AP = 2;
static constexpr int8_t LNA_GAIN_TABLE_0[8] = {15, 9, -10, -21, -23, -27, -43, -44};
static constexpr int8_t LNA_GAIN_TABLE_1[8] = {24, 18, 13, -4, -11, -18, -31, -36};

static int8_t sign4(uint8_t value) {
  value &= 0x0f;
  return static_cast<int8_t>(value >= 8 ? static_cast<int>(value) - 16 : value);
}

class Rtl8192eu final : public RtlChip {
 public:
  Rtl8192eu(ChipBus *bus, uint8_t out_endpoints) : RtlChip(bus, out_endpoints) {
    this->mac_table_ = RTL8192E_MAC_INIT_TABLE;
    this->total_page_num_ = 0xf3;
    this->page_num_hi_ = 0x08;
    this->page_num_lo_ = 0x0c;
    this->page_num_norm_ = 0x00;
    this->trxff_boundary_ = 0x3cff;
    this->write_block_size_ = 128;
    this->adda_1t_init_ = 0x0fc01616;
    this->adda_1t_path_on_ = 0x0fc01616;
    this->adda_2t_path_on_a_ = 0x0fc01616;
    this->adda_2t_path_on_b_ = 0x0fc01616;
    this->needs_full_init_ = true;
    this->gen2_thermal_meter_ = true;
  }

  const char *firmware_name() const override { return "rtl8192eu_nic.bin"; }
  const char *name() const override { return this->tx_paths_ == 1 ? "RTL8191EU" : "RTL8192EU"; }
  size_t tx_desc_size() const override { return TX_DESC_SIZE; }
  size_t rx_desc_size() const override { return RX_DESC_SIZE; }
  void fill_tx_desc(uint8_t *desc, const TxFrameInfo &info) override { this->fill_tx_desc_v2_(desc, info); }
  size_t parse_rx_desc(const uint8_t *buffer, size_t length, RxFrame &frame) override {
    return this->parse_rx_desc24_(buffer, length, frame);
  }

 protected:
  int8_t cck_rssi_(uint8_t report) override;
  bool identify_chip_() override;
  bool parse_efuse_(const uint8_t *map) override;
  bool power_on_() override;
  void init_phy_bb_chip_() override;
  bool init_phy_rf_chip_() override;
  void phy_iq_calibrate_() override;
  void enable_rf_() override;
  void set_tx_power_(uint8_t channel, bool ht40) override;
  void usb_quirks_() override;
  void report_connect_(bool connect) override { this->gen2_report_connect_(0, MACID_ROLE_AP, connect); }

 private:
  void crystal_afe_adjust_();
  bool emu_to_active_();
  int iqk_path_a_();
  int rx_iqk_path_a_();
  int iqk_path_b_();
  int rx_iqk_path_b_();
  void iqcalibrate_(int result[][8], int t);

  uint8_t cck_a_[GROUPS]{};
  uint8_t cck_b_[GROUPS]{};
  uint8_t ht40_a_[HT40_GROUPS]{};
  uint8_t ht40_b_[HT40_GROUPS]{};
  PowerDiff ht20_diff_[TX_COUNT]{};
  PowerDiff ht40_diff_[TX_COUNT]{};
  PowerDiff ofdm_diff_[TX_COUNT]{};
};

bool Rtl8192eu::identify_chip_() {
  const uint32_t sys_cfg = this->read32(R_SYS_CFG);
  this->chip_cut_ = static_cast<uint8_t>((sys_cfg & B_SYS_CFG_CHIP_VERSION_MASK) >>
                                          __builtin_ctz(B_SYS_CFG_CHIP_VERSION_MASK));
  if (sys_cfg & B_SYS_CFG_TRP_VAUX_EN) {
    ESP_LOGE(TAG, "Unsupported test chip");
    return false;
  }

  const uint32_t bonding = this->read32(R_HPON_FSM) & B_HPON_FSM_BONDING_MASK;
  if (bonding == B_HPON_FSM_BONDING_1T2R) {
    this->tx_paths_ = 1;
    this->is_8192e_ = false;
    this->rtl_chip_ = RtlId::R8191E;
  } else {
    this->tx_paths_ = 2;
    this->is_8192e_ = true;
    this->rtl_chip_ = RtlId::R8192E;
  }
  this->rf_paths_ = 2;
  this->rx_paths_ = 2;

  const uint32_t val32 = this->read32(R_GPIO_OUTSTS);
  this->rom_rev_ = static_cast<uint8_t>((val32 & B_GPIO_RF_RL_ID) >> __builtin_ctz(B_GPIO_RF_RL_ID));

  this->config_endpoints_sie_();
  if (this->ep_tx_count_ == 0) {
    if (!this->config_endpoints_no_sie_())
      return false;
  }
  return !this->failed_;
}

bool Rtl8192eu::parse_efuse_(const uint8_t *map) {
  if (static_cast<uint16_t>(map[0] | (map[1] << 8)) != EFUSE_ID) {
    ESP_LOGE(TAG, "EFUSE id 0x%04X, expected 0x%04X", static_cast<unsigned>(map[0] | (map[1] << 8)), EFUSE_ID);
    return false;
  }
  std::memcpy(this->mac_, map + EFUSE_MAC, sizeof(this->mac_));

  const uint8_t *a = map + EFUSE_TX_POWER_A;
  const uint8_t *b = map + EFUSE_TX_POWER_B;
  std::memcpy(this->cck_a_, a, GROUPS);
  std::memcpy(this->cck_b_, b, GROUPS);
  std::memcpy(this->ht40_a_, a + GROUPS, HT40_GROUPS);
  std::memcpy(this->ht40_b_, b + GROUPS, HT40_GROUPS);

  const size_t ht20_ofdm = GROUPS + HT40_GROUPS;
  this->ht20_diff_[0].a = sign4(a[ht20_ofdm] >> 4);
  this->ht20_diff_[0].b = sign4(b[ht20_ofdm] >> 4);
  this->ht40_diff_[0].a = 0;
  this->ht40_diff_[0].b = 0;

  const size_t pwr_diff = ht20_ofdm + 1;
  for (uint8_t i = 1; i < TX_COUNT; i++) {
    const uint8_t *da = a + pwr_diff + (i - 1) * 2;
    const uint8_t *db = b + pwr_diff + (i - 1) * 2;
    this->ofdm_diff_[i].a = sign4(da[1]);
    this->ofdm_diff_[i].b = sign4(db[1]);
    this->ht20_diff_[i].a = sign4(da[0]);
    this->ht20_diff_[i].b = sign4(db[0]);
    this->ht40_diff_[i].a = sign4(da[0] >> 4);
    this->ht40_diff_[i].b = sign4(db[0] >> 4);
  }

  this->default_crystal_cap_ = map[EFUSE_XTAL_K] & 0x3f;
  return true;
}

void Rtl8192eu::set_tx_power_(uint8_t channel, bool ht40) {
  int tx_idx = 0;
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

  uint32_t cck = this->cck_a_[group];
  uint32_t val32 = this->read32(R_TX_AGC_A_CCK1_MCS32);
  val32 &= 0xffff00ff;
  val32 |= (cck << 8);
  this->write32(R_TX_AGC_A_CCK1_MCS32, val32);

  val32 = this->read32(R_TX_AGC_B_CCK11_A_CCK2_11);
  val32 &= 0xff;
  val32 |= ((cck << 8) | (cck << 16) | (cck << 24));
  this->write32(R_TX_AGC_B_CCK11_A_CCK2_11, val32);

  uint8_t ofdmbase = this->ht40_a_[group];
  ofdmbase = static_cast<uint8_t>(ofdmbase + this->ofdm_diff_[tx_idx].a);
  uint32_t ofdm = ofdmbase | ofdmbase << 8 | ofdmbase << 16 | static_cast<uint32_t>(ofdmbase) << 24;
  this->write32(R_TX_AGC_A_RATE18_06, ofdm);
  this->write32(R_TX_AGC_A_RATE54_24, ofdm);

  uint8_t mcsbase = this->ht40_a_[group];
  if (ht40) {
    mcsbase = static_cast<uint8_t>(mcsbase + this->ht40_diff_[tx_idx++].a);
  } else {
    mcsbase = static_cast<uint8_t>(mcsbase + this->ht20_diff_[tx_idx++].a);
  }
  uint32_t mcs = mcsbase | mcsbase << 8 | mcsbase << 16 | static_cast<uint32_t>(mcsbase) << 24;
  this->write32(R_TX_AGC_A_MCS03_MCS00, mcs);
  this->write32(R_TX_AGC_A_MCS07_MCS04, mcs);
  this->write32(R_TX_AGC_A_MCS11_MCS08, mcs);
  this->write32(R_TX_AGC_A_MCS15_MCS12, mcs);

  if (this->tx_paths_ > 1) {
    cck = this->cck_b_[group];
    val32 = this->read32(R_TX_AGC_B_CCK1_55_MCS32);
    val32 &= 0xff;
    val32 |= ((cck << 8) | (cck << 16) | (cck << 24));
    this->write32(R_TX_AGC_B_CCK1_55_MCS32, val32);

    val32 = this->read32(R_TX_AGC_B_CCK11_A_CCK2_11);
    val32 &= 0xffffff00;
    val32 |= cck;
    this->write32(R_TX_AGC_B_CCK11_A_CCK2_11, val32);

    ofdmbase = this->ht40_b_[group];
    ofdmbase = static_cast<uint8_t>(ofdmbase + this->ofdm_diff_[tx_idx].b);
    ofdm = ofdmbase | ofdmbase << 8 | ofdmbase << 16 | static_cast<uint32_t>(ofdmbase) << 24;
    this->write32(R_TX_AGC_B_RATE18_06, ofdm);
    this->write32(R_TX_AGC_B_RATE54_24, ofdm);

    mcsbase = this->ht40_b_[group];
    if (ht40) {
      mcsbase = static_cast<uint8_t>(mcsbase + this->ht40_diff_[tx_idx++].b);
    } else {
      mcsbase = static_cast<uint8_t>(mcsbase + this->ht20_diff_[tx_idx++].b);
    }
    mcs = mcsbase | mcsbase << 8 | mcsbase << 16 | static_cast<uint32_t>(mcsbase) << 24;
    this->write32(R_TX_AGC_B_MCS03_MCS00, mcs);
    this->write32(R_TX_AGC_B_MCS07_MCS04, mcs);
    this->write32(R_TX_AGC_B_MCS11_MCS08, mcs);
    this->write32(R_TX_AGC_B_MCS15_MCS12, mcs);
  }
}

void Rtl8192eu::init_phy_bb_chip_() {
  uint16_t val16 = this->read16(R_SYS_FUNC);
  val16 |= B_SYS_FUNC_BB_GLB_RSTN | B_SYS_FUNC_BBRSTB | B_SYS_FUNC_DIO_RF;
  this->write16(R_SYS_FUNC, val16);

  this->write8(R_RF_CTRL, B_RF_ENABLE | B_RF_RSTB | B_RF_SDMRSTB);

  val16 = this->read16(R_SYS_FUNC);
  val16 |= (B_SYS_FUNC_USBA | B_SYS_FUNC_USBD | B_SYS_FUNC_DIO_RF | B_SYS_FUNC_BB_GLB_RSTN | B_SYS_FUNC_BBRSTB);
  this->write16(R_SYS_FUNC, val16);
  this->write8(R_RF_CTRL, B_RF_ENABLE | B_RF_RSTB | B_RF_SDMRSTB);
  this->init_phy_regs_(RTL8192EU_PHY_INIT_TABLE);
  this->init_phy_regs_(RTL8192EU_AGC_STD_TABLE);
}

bool Rtl8192eu::init_phy_rf_chip_() {
  if (!this->init_phy_rf_(RTL8192EU_RADIOA_INIT_TABLE, RfPath::A))
    return false;
  return this->init_phy_rf_(RTL8192EU_RADIOB_INIT_TABLE, RfPath::B);
}

int Rtl8192eu::iqk_path_a_() {
  int result = 0;
  this->write32(R_FPGA0_IQK, 0x00000000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_GAIN_CCA, 0x00180);
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, 0x800a0);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x20000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0x07f77);
  this->write32(R_FPGA0_IQK, 0x80800000);
  this->write32(R_TX_IQK_TONE_A, 0x18008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x38008c1c);
  this->write32(R_TX_IQK_TONE_B, 0x38008c1c);
  this->write32(R_RX_IQK_TONE_B, 0x38008c1c);
  this->write32(R_TX_IQK_PI_A, 0x82140303);
  this->write32(R_RX_IQK_PI_A, 0x68160000);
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

int Rtl8192eu::rx_iqk_path_a_() {
  int result = 0;
  this->write32(R_FPGA0_IQK, 0x00);
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, 0x800a0);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0xf1173);
  this->write_rfreg(RfPath::B, B_RF6052_REG_WE_LUT, 0x800a0);
  this->write_rfreg(RfPath::B, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::B, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::B, B_RF6052_REG_TXPA_G2, 0xf1173);
  this->write_rfreg(RfPath::A, B_RF6052_REG_GAIN_CCA, 0x00980);
  this->write_rfreg(RfPath::A, B_RF6052_REG_PAD_TXG, 0x511e0);
  this->write32(R_FPGA0_IQK, 0x80800000);
  this->write32(R_TX_IQK, 0x01007c00);
  this->write32(R_RX_IQK, 0x01004800);
  this->write32(R_TX_IQK_TONE_A, 0x18008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x38008c1c);
  this->write32(R_TX_IQK_TONE_B, 0x38008c1c);
  this->write32(R_RX_IQK_TONE_B, 0x38008c1c);
  this->write32(R_TX_IQK_PI_A, 0x8216031f);
  this->write32(R_RX_IQK_PI_A, 0x6816031f);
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
    this->write32(R_FPGA0_IQK, 0x00000000);
    this->write_rfreg(RfPath::A, B_RF6052_REG_GAIN_CCA, 0x180);
    return result;
  }
  const uint32_t val32 = 0x80007c00 | (reg_e94 & 0x03ff0000) | ((reg_e9c >> 16) & 0x03ff);
  this->write32(R_TX_IQK, val32);
  this->write32(R_FPGA0_IQK, 0x00000000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, 0x800a0);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0xf7ff2);
  this->write_rfreg(RfPath::B, B_RF6052_REG_WE_LUT, 0x800a0);
  this->write_rfreg(RfPath::B, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::B, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::B, B_RF6052_REG_TXPA_G2, 0xf7ff2);
  this->write_rfreg(RfPath::A, B_RF6052_REG_GAIN_CCA, 0x00980);
  this->write_rfreg(RfPath::A, B_RF6052_REG_PAD_TXG, 0x510e0);
  this->write32(R_FPGA0_IQK, 0x80800000);
  this->write32(R_RX_IQK, 0x01004800);
  this->write32(R_TX_IQK_TONE_A, 0x38008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x18008c1c);
  this->write32(R_TX_IQK_TONE_B, 0x38008c1c);
  this->write32(R_RX_IQK_TONE_B, 0x38008c1c);
  this->write32(R_TX_IQK_PI_A, 0x821608ff);
  this->write32(R_RX_IQK_PI_A, 0x281608ff);
  this->write32(R_IQK_AGC_RSP, 0x0046a891);
  this->write32(R_IQK_AGC_PTS, 0xf9000000);
  this->write32(R_IQK_AGC_PTS, 0xf8000000);
  this->delay_ms(10);
  reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_ea4 = this->read32(R_RX_POWER_BEFORE_IQK_A_2);
  this->write32(R_FPGA0_IQK, 0x00000000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_GAIN_CCA, 0x180);
  if (!(reg_eac & (1u << 27)) && ((reg_ea4 & 0x03ff0000) != 0x01320000) && ((reg_eac & 0x03ff0000) != 0x00360000)) {
    result |= 0x02;
  } else {
    ESP_LOGD(TAG, "Path A RX IQK failed");
  }
  return result;
}

int Rtl8192eu::iqk_path_b_() {
  int result = 0;
  this->write32(R_FPGA0_IQK, 0x00000000);
  this->write_rfreg(RfPath::B, B_RF6052_REG_GAIN_CCA, 0x00180);
  this->write_rfreg(RfPath::B, B_RF6052_REG_WE_LUT, 0x800a0);
  this->write_rfreg(RfPath::B, B_RF6052_REG_RCK_OS, 0x20000);
  this->write_rfreg(RfPath::B, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::B, B_RF6052_REG_TXPA_G2, 0x07f77);
  this->write32(R_FPGA0_IQK, 0x80800000);
  this->write32(R_TX_IQK_TONE_A, 0x38008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x38008c1c);
  this->write32(R_TX_IQK_TONE_B, 0x18008c1c);
  this->write32(R_RX_IQK_TONE_B, 0x38008c1c);
  this->write32(R_TX_IQK_PI_B, 0x82140303);
  this->write32(R_RX_IQK_PI_B, 0x68160000);
  this->write32(R_IQK_AGC_RSP, 0x00462911);
  this->write32(R_IQK_AGC_PTS, 0xfa000000);
  this->write32(R_IQK_AGC_PTS, 0xf8000000);
  this->delay_ms(1);
  const uint32_t reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_eb4 = this->read32(R_TX_POWER_BEFORE_IQK_B);
  const uint32_t reg_ebc = this->read32(R_TX_POWER_AFTER_IQK_B);
  if (!(reg_eac & (1u << 31)) && ((reg_eb4 & 0x03ff0000) != 0x01420000) && ((reg_ebc & 0x03ff0000) != 0x00420000)) {
    result |= 0x01;
  } else {
    ESP_LOGD(TAG, "Path B IQK failed");
  }
  return result;
}

int Rtl8192eu::rx_iqk_path_b_() {
  int result = 0;
  this->write32(R_FPGA0_IQK, 0x00000000);
  this->write_rfreg(RfPath::B, B_RF6052_REG_WE_LUT, 0x800a0);
  this->write_rfreg(RfPath::B, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::B, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::B, B_RF6052_REG_TXPA_G2, 0xf1173);
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, 0x800a0);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0xf1173);
  this->write_rfreg(RfPath::B, B_RF6052_REG_GAIN_CCA, 0x00980);
  this->write_rfreg(RfPath::B, B_RF6052_REG_PAD_TXG, 0x511e0);
  this->write32(R_FPGA0_IQK, 0x80800000);
  this->write32(R_TX_IQK, 0x01007c00);
  this->write32(R_RX_IQK, 0x01004800);
  this->write32(R_TX_IQK_TONE_A, 0x38008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x38008c1c);
  this->write32(R_TX_IQK_TONE_B, 0x18008c1c);
  this->write32(R_RX_IQK_TONE_B, 0x38008c1c);
  this->write32(R_TX_IQK_PI_B, 0x8216031f);
  this->write32(R_RX_IQK_PI_B, 0x6816031f);
  this->write32(R_IQK_AGC_RSP, 0x0046a911);
  this->write32(R_IQK_AGC_PTS, 0xfa000000);
  this->write32(R_IQK_AGC_PTS, 0xf8000000);
  this->delay_ms(10);
  uint32_t reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_eb4 = this->read32(R_TX_POWER_BEFORE_IQK_B);
  const uint32_t reg_ebc = this->read32(R_TX_POWER_AFTER_IQK_B);
  if (!(reg_eac & (1u << 31)) && ((reg_eb4 & 0x03ff0000) != 0x01420000) && ((reg_ebc & 0x03ff0000) != 0x00420000)) {
    result |= 0x01;
  } else {
    this->write32(R_FPGA0_IQK, 0x00000000);
    this->write_rfreg(RfPath::B, B_RF6052_REG_GAIN_CCA, 0x180);
    return result;
  }
  const uint32_t val32 = 0x80007c00 | (reg_eb4 & 0x03ff0000) | ((reg_ebc >> 16) & 0x03ff);
  this->write32(R_TX_IQK, val32);
  this->write32(R_FPGA0_IQK, 0x00000000);
  this->write_rfreg(RfPath::B, B_RF6052_REG_WE_LUT, 0x800a0);
  this->write_rfreg(RfPath::B, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::B, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::B, B_RF6052_REG_TXPA_G2, 0xf7ff2);
  this->write_rfreg(RfPath::A, B_RF6052_REG_WE_LUT, 0x800a0);
  this->write_rfreg(RfPath::A, B_RF6052_REG_RCK_OS, 0x30000);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G1, 0x0000f);
  this->write_rfreg(RfPath::A, B_RF6052_REG_TXPA_G2, 0xf7ff2);
  this->write_rfreg(RfPath::B, B_RF6052_REG_GAIN_CCA, 0x00980);
  this->write_rfreg(RfPath::B, B_RF6052_REG_PAD_TXG, 0x510e0);
  this->write32(R_FPGA0_IQK, 0x80800000);
  this->write32(R_RX_IQK, 0x01004800);
  this->write32(R_TX_IQK_TONE_A, 0x38008c1c);
  this->write32(R_RX_IQK_TONE_A, 0x38008c1c);
  this->write32(R_TX_IQK_TONE_B, 0x38008c1c);
  this->write32(R_RX_IQK_TONE_B, 0x18008c1c);
  this->write32(R_TX_IQK_PI_A, 0x821608ff);
  this->write32(R_RX_IQK_PI_A, 0x281608ff);
  this->write32(R_IQK_AGC_RSP, 0x0046a891);
  this->write32(R_IQK_AGC_PTS, 0xfa000000);
  this->write32(R_IQK_AGC_PTS, 0xf8000000);
  this->delay_ms(10);
  reg_eac = this->read32(R_RX_POWER_AFTER_IQK_A_2);
  const uint32_t reg_ec4 = this->read32(R_RX_POWER_BEFORE_IQK_B_2);
  const uint32_t reg_ecc = this->read32(R_RX_POWER_AFTER_IQK_B_2);
  this->write32(R_FPGA0_IQK, 0x00000000);
  this->write_rfreg(RfPath::B, B_RF6052_REG_GAIN_CCA, 0x180);
  if (!(reg_eac & (1u << 30)) && ((reg_ec4 & 0x03ff0000) != 0x01320000) && ((reg_ecc & 0x03ff0000) != 0x00360000)) {
    result |= 0x02;
  } else {
    ESP_LOGD(TAG, "Path B RX IQK failed");
  }
  return result;
}

void Rtl8192eu::iqcalibrate_(int result[][8], int t) {
  static const uint16_t ADDA_REGS_LIST[16] = {R_FPGA0_XCD_SWITCH_CTRL, R_BLUETOOTH,      R_RX_WAIT_CCA,    R_TX_CCK_RFON,
                                              R_TX_CCK_BBON,            R_TX_OFDM_RFON,   R_TX_OFDM_BBON,   R_TX_TO_RX,
                                              R_TX_TO_TX,               R_RX_CCK,         R_RX_OFDM,        R_RX_WAIT_RIFS,
                                              R_RX_TO_RX,               R_STANDBY,        R_SLEEP,          R_PMPD_ANAEN};
  static const uint16_t IQK_MAC_REGS[4] = {R_TXPAUSE, R_BEACON_CTRL, R_BEACON_CTRL_1, R_GPIO_MUXCFG};
  static const uint16_t IQK_BB_REGS[9] = {R_OFDM0_TRX_PATH_ENABLE, R_OFDM0_TR_MUX_PAR,     R_FPGA0_XCD_RF_SW_CTRL,
                                          R_CONFIG_ANT_A,          R_CONFIG_ANT_B,         R_FPGA0_XAB_RF_SW_CTRL,
                                          R_FPGA0_XA_RF_INT_OE,    R_FPGA0_XB_RF_INT_OE,   R_CCK0_AFE_SETTING};
  const uint8_t xa_agc = this->read32(R_OFDM0_XA_AGC_CORE1) & 0xff;
  const uint8_t xb_agc = this->read32(R_OFDM0_XB_AGC_CORE1) & 0xff;
  const int retry = 2;
  int path_a_ok = 0;
  int path_b_ok = 0;
  uint32_t val32;

  if (t == 0) {
    this->save_regs_(ADDA_REGS_LIST, this->adda_backup_, 16);
    this->save_mac_regs_(IQK_MAC_REGS, this->mac_backup_);
    this->save_regs_(IQK_BB_REGS, this->bb_backup_, 9);
  }

  this->path_adda_on_(ADDA_REGS_LIST, true);
  this->mac_calibration_(IQK_MAC_REGS, this->mac_backup_);

  val32 = this->read32(R_CCK0_AFE_SETTING);
  val32 |= 0x0f000000;
  this->write32(R_CCK0_AFE_SETTING, val32);

  this->write32(R_OFDM0_TRX_PATH_ENABLE, 0x03a05600);
  this->write32(R_OFDM0_TR_MUX_PAR, 0x000800e4);
  this->write32(R_FPGA0_XCD_RF_SW_CTRL, 0x22208200);

  val32 = this->read32(R_FPGA0_XAB_RF_SW_CTRL);
  val32 |= (B_FPGA0_RF_PAPE | (B_FPGA0_RF_PAPE << B_FPGA0_RF_BD_CTRL_SHIFT));
  this->write32(R_FPGA0_XAB_RF_SW_CTRL, val32);

  val32 = this->read32(R_FPGA0_XA_RF_INT_OE);
  val32 |= (1u << 10);
  this->write32(R_FPGA0_XA_RF_INT_OE, val32);
  val32 = this->read32(R_FPGA0_XB_RF_INT_OE);
  val32 |= (1u << 10);
  this->write32(R_FPGA0_XB_RF_INT_OE, val32);

  this->write32(R_FPGA0_IQK, 0x80800000);
  this->write32(R_TX_IQK, 0x01007c00);
  this->write32(R_RX_IQK, 0x01004800);

  for (int i = 0; i < retry; i++) {
    path_a_ok = this->iqk_path_a_();
    if (path_a_ok == 0x01) {
      val32 = this->read32(R_TX_POWER_BEFORE_IQK_A);
      result[t][0] = (val32 >> 16) & 0x3ff;
      val32 = this->read32(R_TX_POWER_AFTER_IQK_A);
      result[t][1] = (val32 >> 16) & 0x3ff;
      break;
    }
  }

  for (int i = 0; i < retry; i++) {
    path_a_ok = this->rx_iqk_path_a_();
    if (path_a_ok == 0x03) {
      val32 = this->read32(R_RX_POWER_BEFORE_IQK_A_2);
      result[t][2] = (val32 >> 16) & 0x3ff;
      val32 = this->read32(R_RX_POWER_AFTER_IQK_A_2);
      result[t][3] = (val32 >> 16) & 0x3ff;
      break;
    }
  }

  if (this->rf_paths_ > 1) {
    this->write32(R_FPGA0_IQK, 0x00000000);
    this->write_rfreg(RfPath::A, B_RF6052_REG_AC, 0x10000);
    this->write32(R_FPGA0_IQK, 0x80800000);

    this->path_adda_on_(ADDA_REGS_LIST, false);

    this->write32(R_FPGA0_IQK, 0x80800000);
    this->write32(R_TX_IQK, 0x01007c00);
    this->write32(R_RX_IQK, 0x01004800);

    for (int i = 0; i < retry; i++) {
      path_b_ok = this->iqk_path_b_();
      if (path_b_ok == 0x01) {
        val32 = this->read32(R_TX_POWER_BEFORE_IQK_B);
        result[t][4] = (val32 >> 16) & 0x3ff;
        val32 = this->read32(R_TX_POWER_AFTER_IQK_B);
        result[t][5] = (val32 >> 16) & 0x3ff;
        break;
      }
    }

    for (int i = 0; i < retry; i++) {
      path_b_ok = this->rx_iqk_path_b_();
      if (path_b_ok == 0x03) {
        val32 = this->read32(R_RX_POWER_BEFORE_IQK_B_2);
        result[t][6] = (val32 >> 16) & 0x3ff;
        val32 = this->read32(R_RX_POWER_AFTER_IQK_B_2);
        result[t][7] = (val32 >> 16) & 0x3ff;
        break;
      }
    }
  }

  this->write32(R_FPGA0_IQK, 0x00000000);

  if (t) {
    this->restore_regs_(ADDA_REGS_LIST, this->adda_backup_, 16);
    this->restore_mac_regs_(IQK_MAC_REGS, this->mac_backup_);
    this->restore_regs_(IQK_BB_REGS, this->bb_backup_, 9);

    val32 = this->read32(R_OFDM0_XA_AGC_CORE1);
    val32 &= 0xffffff00;
    this->write32(R_OFDM0_XA_AGC_CORE1, val32 | 0x50);
    this->write32(R_OFDM0_XA_AGC_CORE1, val32 | xa_agc);

    if (this->rf_paths_ > 1) {
      val32 = this->read32(R_OFDM0_XB_AGC_CORE1);
      val32 &= 0xffffff00;
      this->write32(R_OFDM0_XB_AGC_CORE1, val32 | 0x50);
      this->write32(R_OFDM0_XB_AGC_CORE1, val32 | xb_agc);
    }

    this->write32(R_TX_IQK_TONE_A, 0x01008c00);
    this->write32(R_RX_IQK_TONE_A, 0x01008c00);
  }
}

void Rtl8192eu::phy_iq_calibrate_() {
  int result[4][8];
  std::memset(result, 0, sizeof(result));
  int candidate = -1;

  for (int i = 0; i < 3; i++) {
    this->iqcalibrate_(result, i);
    if (i == 1) {
      if (this->gen2_simularity_compare_(result, 0, 1)) {
        candidate = 0;
        break;
      }
    }
    if (i == 2) {
      if (this->gen2_simularity_compare_(result, 0, 2)) {
        candidate = 0;
        break;
      }
      candidate = this->gen2_simularity_compare_(result, 1, 2) ? 1 : 3;
    }
  }

  uint32_t reg_e94 = 0;
  uint32_t reg_ea4 = 0;
  uint32_t reg_ec4 = 0;
  bool path_a_ok = false;
  bool path_b_ok = false;
  if (candidate >= 0) {
    reg_e94 = result[candidate][0];
    reg_ea4 = result[candidate][2];
    reg_ec4 = result[candidate][6];
    path_a_ok = true;
    path_b_ok = true;
  } else {
    reg_e94 = 0x100;
  }

  if (reg_e94 != 0 && candidate >= 0)
    this->fill_iqk_matrix_a_(path_a_ok, result, candidate, reg_ea4 == 0);
  if (this->rf_paths_ > 1 && candidate >= 0)
    this->fill_iqk_matrix_b_(path_b_ok, result, candidate, reg_ec4 == 0);
}

void Rtl8192eu::crystal_afe_adjust_() {
  uint8_t val8 = this->read8(R_AFE_PLL_CTRL);
  val8 &= 0xfb;
  this->write8(R_AFE_PLL_CTRL, val8);

  uint32_t val32 = this->read32(R_AFE_CTRL4);
  val32 &= 0xfffffc7f;
  this->write32(R_AFE_CTRL4, val32);

  val8 = this->read8(R_AFE_PLL_CTRL);
  val8 &= 0xbf;
  this->write8(R_AFE_PLL_CTRL, val8);

  val32 = this->read32(R_AFE_CTRL4);
  val32 &= 0xffdfffff;
  this->write32(R_AFE_CTRL4, val32);
}

bool Rtl8192eu::emu_to_active_() {
  uint8_t val8 = this->read8(R_APS_FSMCO + 1);
  val8 &= static_cast<uint8_t>(~(1u << 7));
  this->write8(R_APS_FSMCO + 1, val8);

  val8 = this->read8(R_APS_FSMCO + 1);
  val8 &= static_cast<uint8_t>(~(1u << 2));
  this->write8(R_APS_FSMCO + 1, val8);

  val8 = this->read8(R_APS_FSMCO + 1);
  val8 &= static_cast<uint8_t>(~((1u << 3) | (1u << 4)));
  this->write8(R_APS_FSMCO + 1, val8);

  int count;
  for (count = 500; count > 0 && !this->failed_; count--) {
    if (this->read32(R_APS_FSMCO) & (1u << 17))
      break;
    this->delay_us(10);
  }
  if (count == 0 || this->failed_)
    return false;

  val8 = this->read8(R_APS_FSMCO + 2);
  val8 |= (1u << 0);
  this->write8(R_APS_FSMCO + 2, val8);

  uint32_t val32 = this->read32(R_APS_FSMCO);
  val32 |= B_APS_FSMCO_MAC_ENABLE;
  this->write32(R_APS_FSMCO, val32);

  for (count = 500; count > 0 && !this->failed_; count--) {
    if ((this->read32(R_APS_FSMCO) & B_APS_FSMCO_MAC_ENABLE) == 0)
      return true;
    this->delay_us(10);
  }
  return false;
}

bool Rtl8192eu::power_on_() {
  uint32_t val32 = this->read32(R_SYS_CFG);
  if (val32 & B_SYS_CFG_SPS_LDO_SEL) {
    this->write8(R_LDO_SW_CTRL, 0xc3);
  } else {
    val32 = this->read32(R_8192E_LDOV12_CTRL);
    val32 &= 0xff0fffff;
    val32 |= 0x00500000;
    this->write32(R_8192E_LDOV12_CTRL, val32);
    this->write8(R_LDO_SW_CTRL, 0x83);
  }

  this->crystal_afe_adjust_();

  uint8_t val8 = this->read8(R_APS_FSMCO + 1);
  val8 &= static_cast<uint8_t>(~((1u << 3) | (1u << 4)));
  this->write8(R_APS_FSMCO + 1, val8);

  if (!this->emu_to_active_())
    return false;

  this->write16(R_CR, 0x0000);

  uint16_t val16 = this->read16(R_CR);
  val16 |= (B_CR_HCI_TXDMA_ENABLE | B_CR_HCI_RXDMA_ENABLE | B_CR_TXDMA_ENABLE | B_CR_RXDMA_ENABLE |
            B_CR_PROTOCOL_ENABLE | B_CR_SCHEDULE_ENABLE | B_CR_MAC_TX_ENABLE | B_CR_MAC_RX_ENABLE |
            B_CR_SECURITY_ENABLE | B_CR_CALTIMER_ENABLE);
  this->write16(R_CR, val16);
  return !this->failed_;
}

void Rtl8192eu::enable_rf_() {
  uint32_t val32 = this->read32(R_RX_WAIT_CCA);
  val32 |= ((1u << 22) | (1u << 23));
  this->write32(R_RX_WAIT_CCA, val32);

  uint8_t val8 = this->read8(R_GPIO_MUXCFG);
  val8 |= (1u << 5);
  this->write8(R_GPIO_MUXCFG, val8);

  this->write8(R_WLAN_ACT_CONTROL_8723B, 0x04);

  val32 = this->read32(R_PWR_DATA);
  val32 |= B_PWR_DATA_EEPRPAD_RFE_CTRL_EN;
  this->write32(R_PWR_DATA, val32);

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

  this->write8(R_TXPAUSE, 0x00);
}

void Rtl8192eu::usb_quirks_() {
  uint32_t val32 = this->read32(R_TXDMA_OFFSET_CHK);
  val32 |= B_TXDMA_OFFSET_DROP_DATA_EN;
  this->write32(R_TXDMA_OFFSET_CHK, val32);
}

int8_t Rtl8192eu::cck_rssi_(uint8_t report) {
  const uint8_t lna_idx = static_cast<uint8_t>((report & 0xe0) >> 5);
  const uint8_t vga_idx = report & 0x1f;
  const int8_t lna_gain = this->cck_agc_report_type_ == 0 ? LNA_GAIN_TABLE_0[lna_idx] : LNA_GAIN_TABLE_1[lna_idx];
  return static_cast<int8_t>(lna_gain - 2 * vga_idx);
}

RtlChip *create_rtl8192eu(void *memory, ChipBus *bus, uint8_t out_endpoints) {
  static_assert(sizeof(Rtl8192eu) <= RTL_CHIP_OBJECT_MAX, "chip object too large");
  return new (memory) Rtl8192eu(bus, out_endpoints);
}

}

#endif
