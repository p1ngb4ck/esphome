#include "esphome/core/defines.h"

#ifdef USE_ESP32_P4_RESTART_FIX

#include <esp_attr.h>
#include <esp_cpu.h>
#include <esp_idf_version.h>
#include <riscv/rv_utils.h>
#include <sdkconfig.h>
#include <soc/cache_reg.h>
#include <soc/soc.h>

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 2, 0) && ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 3, 0)
#if __has_include(<soc/hp_sys_clkrst_reg.h>)
#include <soc/hp_sys_clkrst_reg.h>
#endif
#if __has_include(<soc/dw_gdma_reg.h>) && __has_include(<soc/dw_gdma_struct.h>)
#include <soc/dw_gdma_reg.h>
#include <soc/dw_gdma_struct.h>
#if defined(HP_SYS_CLKRST_SOC_CLK_CTRL0_REG) && defined(HP_SYS_CLKRST_REG_GDMA_CPU_CLK_EN) && \
    defined(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG) && defined(HP_SYS_CLKRST_REG_GDMA_SYS_CLK_EN) && \
    defined(DMAC_CH4_ABORT) && defined(DMAC_CH4_ABORT_WE)
#define ESP32_P4_RESTART_FIX_DW_GDMA 1
#endif
#endif
#if __has_include(<soc/ahb_dma_struct.h>)
#include <soc/ahb_dma_struct.h>
#if defined(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG) && defined(HP_SYS_CLKRST_REG_AHB_PDMA_SYS_CLK_EN)
#define ESP32_P4_RESTART_FIX_AHB_GDMA 1
#endif
#endif
#if __has_include(<soc/axi_dma_struct.h>)
#include <soc/axi_dma_struct.h>
#if defined(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG) && defined(HP_SYS_CLKRST_REG_AXI_PDMA_SYS_CLK_EN)
#define ESP32_P4_RESTART_FIX_AXI_GDMA 1
#endif
#endif
#if __has_include(<soc/dma2d_struct.h>)
#include <soc/dma2d_struct.h>
#if defined(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG) && defined(HP_SYS_CLKRST_REG_DMA2D_SYS_CLK_EN)
#define ESP32_P4_RESTART_FIX_DMA2D 1
#endif
#endif
#if __has_include(<soc/usb_dwc_struct.h>) && __has_include(<soc/lp_clkrst_reg.h>)
#include <soc/lp_clkrst_reg.h>
#include <soc/usb_dwc_struct.h>
#if defined(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG) && defined(HP_SYS_CLKRST_REG_USB_OTG20_SYS_CLK_EN) && \
    defined(LP_CLKRST_HP_USB_CLKRST_CTRL1_REG) && defined(LP_CLKRST_USB_OTG20_PHYREF_CLK_EN)
#define ESP32_P4_RESTART_FIX_USB_DWC_HS 1
#endif
#if defined(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG) && defined(HP_SYS_CLKRST_REG_USB_OTG11_SYS_CLK_EN) && \
    defined(LP_CLKRST_HP_USB_CLKRST_CTRL0_REG) && defined(LP_CLKRST_USB_OTG11_48M_CLK_EN)
#define ESP32_P4_RESTART_FIX_USB_DWC_FS 1
#endif
#endif
#if __has_include(<soc/emac_dma_struct.h>) && __has_include(<soc/emac_mac_struct.h>)
#include <soc/emac_dma_struct.h>
#include <soc/emac_mac_struct.h>
#if defined(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG) && defined(HP_SYS_CLKRST_REG_EMAC_SYS_CLK_EN)
#define ESP32_P4_RESTART_FIX_EMAC 1
#endif
#endif
#if __has_include(<soc/sdmmc_struct.h>)
#include <soc/sdmmc_struct.h>
#if defined(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG) && defined(HP_SYS_CLKRST_REG_SDMMC_SYS_CLK_EN)
#define ESP32_P4_RESTART_FIX_SDMMC 1
#endif
#endif
#if CONFIG_SPIRAM && __has_include(<soc/spi_mem_s_reg.h>) && __has_include(<soc/spi_mem_s_struct.h>)
#include <soc/spi_mem_s_reg.h>
#include <soc/spi_mem_s_struct.h>
#if defined(SPI_MEM_S_ALL_FIFO_EMPTY) && defined(SPI_MEM_S_RDATA_AFIFO_REMPTY) && \
    defined(SPI_MEM_S_RADDR_AFIFO_REMPTY) && defined(SPI_MEM_S_WDATA_AFIFO_REMPTY) && \
    defined(SPI_MEM_S_WBLEN_AFIFO_REMPTY) && defined(SPI_MEM_S_ALL_AXI_TRANS_AFIFO_EMPTY)
#define ESP32_P4_RESTART_FIX_PSRAM_IDLE 1
#endif
#endif
#endif

// ESP32-P4: IDF's esp_restart_noos() resets the other core and only then stalls it (IDF 6.1
// esp_system/port/soc/esp32p4/system_internal.c, esp_restart_noos). A cache sync that core had in flight
// leaves the shared sync engine busy, and the restart's Cache_WriteBack_All(CACHE_MAP_L1_DCACHE) faults on its
// first write to the sync registers (store access fault, mtval CACHE_SYNC_MAP_REG) - or hangs there, with no
// watchdog to end it: the panel stays dead until a power cycle (2026-10-19). espressif/esp-idf#19171.
//
// Linked in through -Wl,--wrap=esp_restart_noos (esp32/__init__.py): every restart (esp_restart, the panic
// handler's, the startup's) comes here first. The other core is stalled (not reset), the sync engine is given
// the time to finish what it runs, then IDF's own esp_restart_noos() does the rest unchanged.

extern "C" void __real_esp_restart_noos(void);

// Enough for the longest writeback of the whole L1 data cache many times over; bounded so a broken engine
// cannot hold the restart (IDF's RTC watchdog, armed inside the real function, follows it).
static constexpr uint32_t SYNC_WAIT_SPINS = 10000000;
static constexpr uint32_t DRAIN_WAIT_SPINS = 100000;

#ifdef ESP32_P4_RESTART_FIX_DW_GDMA
static void IRAM_ATTR abort_dw_gdma_channel(const uint32_t abort) {
  DW_GDMA.chen1.val = abort;
  for (uint32_t i = 0; i < DRAIN_WAIT_SPINS && (DW_GDMA.chen1.val & abort); i++) {
  }
}

static void IRAM_ATTR abort_dw_gdma_channels() {
  if (!REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG, HP_SYS_CLKRST_REG_GDMA_SYS_CLK_EN) ||
      !REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL0_REG, HP_SYS_CLKRST_REG_GDMA_CPU_CLK_EN)) {
    return;
  }
  abort_dw_gdma_channel(DMAC_CH1_ABORT | DMAC_CH1_ABORT_WE);
  abort_dw_gdma_channel(DMAC_CH2_ABORT | DMAC_CH2_ABORT_WE);
  abort_dw_gdma_channel(DMAC_CH3_ABORT | DMAC_CH3_ABORT_WE);
  abort_dw_gdma_channel(DMAC_CH4_ABORT | DMAC_CH4_ABORT_WE);
}
#endif

#ifdef ESP32_P4_RESTART_FIX_AHB_GDMA
static void IRAM_ATTR stop_ahb_gdma_links() {
  if (!REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG, HP_SYS_CLKRST_REG_AHB_PDMA_SYS_CLK_EN)) {
    return;
  }
  for (uint32_t ch = 0; ch < sizeof(AHB_DMA.channel) / sizeof(AHB_DMA.channel[0]); ch++) {
    AHB_DMA.channel[ch].out.out_link.outlink_stop_chn = 1;
    AHB_DMA.channel[ch].in.in_link.inlink_stop_chn = 1;
  }
}
#endif

#ifdef ESP32_P4_RESTART_FIX_AXI_GDMA
static void IRAM_ATTR abort_axi_gdma_channels() {
  if (!REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG, HP_SYS_CLKRST_REG_AXI_PDMA_SYS_CLK_EN)) {
    return;
  }
  for (uint32_t ch = 0; ch < sizeof(AXI_DMA.out) / sizeof(AXI_DMA.out[0]); ch++) {
    AXI_DMA.out[ch].conf.out_conf0.out_cmd_disable_chn = 1;
    AXI_DMA.in[ch].conf.in_conf0.in_cmd_disable_chn = 1;
    for (uint32_t i = 0; i < DRAIN_WAIT_SPINS && !AXI_DMA.out_reset_avail_chn[ch].out_reset_avail_chn; i++) {
    }
    for (uint32_t i = 0; i < DRAIN_WAIT_SPINS && !AXI_DMA.in_reset_avail_chn[ch].in_reset_avail_chn; i++) {
    }
  }
}
#endif

#ifdef ESP32_P4_RESTART_FIX_DMA2D
static void IRAM_ATTR abort_dma2d_channels() {
  if (!REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG, HP_SYS_CLKRST_REG_DMA2D_SYS_CLK_EN)) {
    return;
  }
  for (uint32_t ch = 0; ch < sizeof(DMA2D.in_channel) / sizeof(DMA2D.in_channel[0]); ch++) {
    DMA2D.in_channel[ch].in_conf0.in_cmd_disable_chn = 1;
    for (uint32_t i = 0; i < DRAIN_WAIT_SPINS && !DMA2D.in_channel[ch].in_state.in_reset_avail_chn; i++) {
    }
  }
  for (uint32_t ch = 0; ch < sizeof(DMA2D.out_channel) / sizeof(DMA2D.out_channel[0]); ch++) {
    DMA2D.out_channel[ch].out_conf0.out_cmd_disable_chn = 1;
    for (uint32_t i = 0; i < DRAIN_WAIT_SPINS && !DMA2D.out_channel[ch].out_state.out_reset_avail_chn; i++) {
    }
  }
}
#endif

#if defined(ESP32_P4_RESTART_FIX_USB_DWC_HS) || defined(ESP32_P4_RESTART_FIX_USB_DWC_FS)
static constexpr uint32_t USB_DWC_GSNPSID_4_20A = 0x4F54420A;

static void IRAM_ATTR reset_usb_dwc(usb_dwc_dev_t &dwc) {
  if (!dwc.gahbcfg_reg.dmaen) {
    return;
  }
  for (uint32_t i = 0; i < DRAIN_WAIT_SPINS && !dwc.grstctl_reg.ahbidle; i++) {
  }
  const uint32_t gsnpsid = dwc.gsnpsid_reg.val;
  dwc.grstctl_reg.csftrst = 1;
  if (gsnpsid < USB_DWC_GSNPSID_4_20A) {
    for (uint32_t i = 0; i < DRAIN_WAIT_SPINS && dwc.grstctl_reg.csftrst; i++) {
    }
  } else {
    for (uint32_t i = 0; i < DRAIN_WAIT_SPINS && !dwc.grstctl_reg.csftrstdone; i++) {
    }
    usb_dwc_grstctl_reg_t grstctl;
    grstctl.val = dwc.grstctl_reg.val;
    grstctl.csftrst = 0;
    grstctl.csftrstdone = 1;
    dwc.grstctl_reg.val = grstctl.val;
  }
  for (uint32_t i = 0; i < DRAIN_WAIT_SPINS && !dwc.grstctl_reg.ahbidle; i++) {
  }
}
#endif

#ifdef ESP32_P4_RESTART_FIX_USB_DWC_HS
static void IRAM_ATTR reset_usb_dwc_hs() {
  if (!REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG, HP_SYS_CLKRST_REG_USB_OTG20_SYS_CLK_EN) ||
      !REG_GET_BIT(LP_CLKRST_HP_USB_CLKRST_CTRL1_REG, LP_CLKRST_USB_OTG20_PHYREF_CLK_EN)) {
    return;
  }
  reset_usb_dwc(USB_DWC_HS);
}
#endif

#ifdef ESP32_P4_RESTART_FIX_USB_DWC_FS
static void IRAM_ATTR reset_usb_dwc_fs() {
  if (!REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG, HP_SYS_CLKRST_REG_USB_OTG11_SYS_CLK_EN) ||
      !REG_GET_BIT(LP_CLKRST_HP_USB_CLKRST_CTRL0_REG, LP_CLKRST_USB_OTG11_48M_CLK_EN)) {
    return;
  }
  reset_usb_dwc(USB_DWC_FS);
}
#endif

#ifdef ESP32_P4_RESTART_FIX_EMAC
static void IRAM_ATTR stop_emac_dma() {
  if (!REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG, HP_SYS_CLKRST_REG_EMAC_SYS_CLK_EN)) {
    return;
  }
  EMAC_DMA.dmaoperation_mode.start_stop_transmission_command = 0;
  for (uint32_t i = 0; i < DRAIN_WAIT_SPINS && EMAC_MAC.emacdebug.mactfcs != 0; i++) {
  }
  EMAC_MAC.gmacconfig.rx = 0;
  EMAC_MAC.gmacconfig.tx = 0;
  for (uint32_t i = 0; i < DRAIN_WAIT_SPINS && EMAC_MAC.emacdebug.mtlrfrcs != 0; i++) {
  }
  EMAC_DMA.dmaoperation_mode.start_stop_rx = 0;
  for (uint32_t i = 0;
       i < DRAIN_WAIT_SPINS && (EMAC_DMA.dmastatus.trans_proc_state != 0 || EMAC_DMA.dmastatus.recv_proc_state != 0);
       i++) {
  }
}
#endif

#ifdef ESP32_P4_RESTART_FIX_SDMMC
static void IRAM_ATTR stop_sdmmc_dma() {
  if (!REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG, HP_SYS_CLKRST_REG_SDMMC_SYS_CLK_EN)) {
    return;
  }
  SDMMC.ctrl.use_internal_dma = 0;
  SDMMC.ctrl.dma_reset = 1;
  SDMMC.bmod.fb = 0;
  SDMMC.bmod.enable = 0;
  for (uint32_t i = 0; i < DRAIN_WAIT_SPINS && SDMMC.ctrl.dma_reset; i++) {
  }
}
#endif

#ifdef ESP32_P4_RESTART_FIX_PSRAM_IDLE
static void IRAM_ATTR wait_psram_transactions_done() {
  constexpr uint32_t all_transaction_done = SPI_MEM_S_ALL_FIFO_EMPTY | SPI_MEM_S_RDATA_AFIFO_REMPTY |
                                            SPI_MEM_S_RADDR_AFIFO_REMPTY | SPI_MEM_S_WDATA_AFIFO_REMPTY |
                                            SPI_MEM_S_WBLEN_AFIFO_REMPTY | SPI_MEM_S_ALL_AXI_TRANS_AFIFO_EMPTY;
  for (uint32_t i = 0; i < DRAIN_WAIT_SPINS && SPIMEM2.smem_axi_addr_ctrl.val != all_transaction_done; i++) {
  }
}
#endif

extern "C" void IRAM_ATTR __wrap_esp_restart_noos(void) {
  rv_utils_intr_global_disable();
#if !CONFIG_ESP_SYSTEM_SINGLE_CORE_MODE
  const int other = esp_cpu_get_core_id() == 0 ? 1 : 0;
  esp_cpu_stall(other);
#endif
  // A sync in progress clears SYNC_DONE until it is finished
  for (uint32_t i = 0; i < SYNC_WAIT_SPINS && !REG_GET_BIT(CACHE_SYNC_CTRL_REG, CACHE_SYNC_DONE); i++) {
  }
#ifdef ESP32_P4_RESTART_FIX_DW_GDMA
  abort_dw_gdma_channels();
#endif
#ifdef ESP32_P4_RESTART_FIX_AHB_GDMA
  stop_ahb_gdma_links();
#endif
#ifdef ESP32_P4_RESTART_FIX_AXI_GDMA
  abort_axi_gdma_channels();
#endif
#ifdef ESP32_P4_RESTART_FIX_DMA2D
  abort_dma2d_channels();
#endif
#ifdef ESP32_P4_RESTART_FIX_USB_DWC_HS
  reset_usb_dwc_hs();
#endif
#ifdef ESP32_P4_RESTART_FIX_USB_DWC_FS
  reset_usb_dwc_fs();
#endif
#ifdef ESP32_P4_RESTART_FIX_EMAC
  stop_emac_dma();
#endif
#ifdef ESP32_P4_RESTART_FIX_SDMMC
  stop_sdmmc_dma();
#endif
#ifdef ESP32_P4_RESTART_FIX_PSRAM_IDLE
  wait_psram_transactions_done();
#endif
  __real_esp_restart_noos();
}

#endif  // USE_ESP32_P4_RESTART_FIX
