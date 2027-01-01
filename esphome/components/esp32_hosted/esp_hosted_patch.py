import hashlib

ESP_HOSTED_VERSION = "3.1.0"
ESP_HOSTED_URL = (
    "https://components-file.espressif.com/components/espressif/esp_hosted/"
    f"{ESP_HOSTED_VERSION}/espressif__esp_hosted-v{ESP_HOSTED_VERSION}.zip"
)

_BUS_FUNCTIONS = (
    "init",
    "deinit",
    "tx",
    "is_tx_ready",
    "connect_to_slave",
    "inform_slave_ps_enter",
    "inform_slave_ps_exit",
)


def _renames(bus: str) -> str:
    lines = "".join(f"#define eh_host_bus_{name} eh_host_bus_{bus}_{name}\n" for name in _BUS_FUNCTIONS)
    return f"#if EH_HOST_TRANSPORT_SPI_RUNTIME\n{lines}#endif\n"


def _prototypes(bus: str) -> str:
    return (
        f"int eh_host_bus_{bus}_init(void);\n"
        f"int eh_host_bus_{bus}_deinit(void);\n"
        f"int eh_host_bus_{bus}_tx(interface_buffer_handle_t *bh);\n"
        f"int eh_host_bus_{bus}_is_tx_ready(void);\n"
        f"int eh_host_bus_{bus}_connect_to_slave(void);\n"
        f"int eh_host_bus_{bus}_inform_slave_ps_enter(void);\n"
        f"int eh_host_bus_{bus}_inform_slave_ps_exit(void);\n"
    )


_DISPATCH_SIGNATURES = (
    ("init", "void", ""),
    ("deinit", "void", ""),
    ("tx", "interface_buffer_handle_t *bh", "bh"),
    ("is_tx_ready", "void", ""),
    ("connect_to_slave", "void", ""),
    ("inform_slave_ps_enter", "void", ""),
    ("inform_slave_ps_exit", "void", ""),
)


def _dispatch_function(name: str, params: str, args: str) -> str:
    return (
        f"int eh_host_bus_{name}({params})\n"
        "{\n"
        "    switch (bus_in_use()) {\n"
        "    case H_TRANSPORT_SPI:\n"
        f"        return eh_host_bus_spi_{name}({args});\n"
        "    case H_TRANSPORT_SPI_HD:\n"
        f"        return eh_host_bus_spi_hd_{name}({args});\n"
        "    default:\n"
        f"        return eh_host_bus_sdio_{name}({args});\n"
        "    }\n"
        "}\n"
    )


_DISPATCH = (
    """#include "eh_host_port_master_config.h"

#if EH_HOST_TRANSPORT_SPI_RUNTIME && EH_HOST_TRANSPORT_BUS_SDIO

#include <stddef.h>
#include <stdint.h>

#include "eh_host_mcu_transport_priv.h"
#include "eh_host_bus.h"
#include "eh_host_transport_config.h"

static uint8_t bus_in_use(void)
{
    struct eh_host_transport_config *config = NULL;
    if (eh_host_transport_get_config(&config) != EH_HOST_TRANSPORT_RC_OK || config == NULL) {
        return H_TRANSPORT_SDIO;
    }
    return config->transport_in_use;
}

int eh_host_bus_sdio_in_use(void)
{
    const uint8_t bus = bus_in_use();
    return bus != H_TRANSPORT_SPI && bus != H_TRANSPORT_SPI_HD;
}

int eh_host_bus_spi_fd_in_use(void)
{
    return bus_in_use() == H_TRANSPORT_SPI;
}

"""
    + "\n".join(_dispatch_function(*signature) for signature in _DISPATCH_SIGNATURES)
    + """
#endif
"""
)

_SPI_RUNTIME_DEFAULTS = """#if EH_HOST_TRANSPORT_SPI_RUNTIME
  #define EH_HOST_PORT_HANDSHAKE_ACTIVE_HIGH 1
  #define EH_HOST_PORT_DATAREADY_ACTIVE_HIGH 1
  #define EH_HOST_PORT_HS_VAL_ACTIVE                              EH_GPIO_HIGH
  #define EH_HOST_PORT_HS_VAL_INACTIVE                            EH_GPIO_LOW
  #define EH_HOST_PORT_HS_INTR_EDGE                               EH_GPIO_INTR_POSEDGE
  #define EH_HOST_PORT_DR_VAL_ACTIVE                              EH_GPIO_HIGH
  #define EH_HOST_PORT_DR_VAL_INACTIVE                            EH_GPIO_LOW
  #define EH_HOST_PORT_DR_INTR_EDGE                               EH_GPIO_INTR_POSEDGE
  #define EH_HOST_PORT_SPI_GPIO_HANDSHAKE_Port                    NULL
  #define EH_HOST_PORT_SPI_GPIO_HANDSHAKE_Pin                     -1
  #define EH_HOST_PORT_SPI_GPIO_DATA_READY_Port                   NULL
  #define EH_HOST_PORT_SPI_GPIO_DATA_READY_Pin                    -1
  #define EH_HOST_PORT_SPI_GPIO_MOSI_Port                         NULL
  #define EH_HOST_PORT_SPI_GPIO_MOSI_Pin                          -1
  #define EH_HOST_PORT_SPI_GPIO_MISO_Port                         NULL
  #define EH_HOST_PORT_SPI_GPIO_MISO_Pin                          -1
  #define EH_HOST_PORT_SPI_GPIO_SCLK_Port                         NULL
  #define EH_HOST_PORT_SPI_GPIO_SCLK_Pin                          -1
  #define EH_HOST_PORT_SPI_GPIO_CS_Port                           NULL
  #define EH_HOST_PORT_SPI_GPIO_CS_Pin                            -1
  #define EH_HOST_PORT_SPI_TX_Q                                   20
  #define EH_HOST_PORT_SPI_RX_Q                                   20
  #define EH_HOST_PORT_SPI_MODE                                   3
  #define EH_HOST_PORT_SPI_FD_CLK_MHZ                             10
  #define EH_HOST_PORT_SPI_HD_DATAREADY_ACTIVE_HIGH 1
  #define EH_HOST_PORT_SPI_HD_HOST_NUM_DATA_LINES                 4
  #define EH_HOST_PORT_SPI_HD_PORT_D0                             NULL
  #define EH_HOST_PORT_SPI_HD_PORT_D1                             NULL
  #define EH_HOST_PORT_SPI_HD_PORT_D2                             NULL
  #define EH_HOST_PORT_SPI_HD_PORT_D3                             NULL
  #define EH_HOST_PORT_SPI_HD_PORT_CS                             NULL
  #define EH_HOST_PORT_SPI_HD_PORT_CLK                            NULL
  #define EH_HOST_PORT_SPI_HD_PORT_DATA_READY                     NULL
  #define EH_HOST_PORT_SPI_HD_PIN_D0                              -1
  #define EH_HOST_PORT_SPI_HD_PIN_D1                              -1
  #define EH_HOST_PORT_SPI_HD_PIN_D2                              -1
  #define EH_HOST_PORT_SPI_HD_PIN_D3                              -1
  #define EH_HOST_PORT_SPI_HD_PIN_CS                              -1
  #define EH_HOST_PORT_SPI_HD_PIN_CLK                             -1
  #define EH_HOST_PORT_SPI_HD_PIN_DATA_READY                      -1
  #define EH_HOST_PORT_SPI_HD_CLK_MHZ                             40
  #define EH_HOST_PORT_SPI_HD_MODE                                3
  #define EH_HOST_PORT_SPI_HD_TX_QUEUE_SIZE                       20
  #define EH_HOST_PORT_SPI_HD_RX_QUEUE_SIZE                       20
  #define EH_HOST_PORT_SPI_HD_NUM_COMMAND_BITS                    8
  #define EH_HOST_PORT_SPI_HD_NUM_ADDRESS_BITS                    8
  #define EH_HOST_PORT_SPI_HD_NUM_DUMMY_BITS                      8
#endif

"""

_TRANSPORT = "host/mcu/eh_host_mcu_transport/"

PATCHES = [
    (
        _TRANSPORT + "CMakeLists.txt",
        """if(CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SDIO_READY)
    list(APPEND EH_TRANSPORT_SRCS "src/eh_host_bus_sdio.c")
endif()
""",
        """if(CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SDIO_READY)
    list(APPEND EH_TRANSPORT_SRCS "src/eh_host_bus_sdio.c")
    list(APPEND EH_TRANSPORT_SRCS "src/eh_host_bus_dispatch.c" "src/eh_host_bus_spi.c" "src/eh_host_bus_spi_hd.c")
endif()
""",
    ),
    (
        _TRANSPORT + "CMakeLists.txt",
        "            idf::esp_driver_sdmmc idf::sdmmc idf::esp_driver_gpio)\n",
        "            idf::esp_driver_sdmmc idf::sdmmc idf::esp_driver_gpio idf::esp_driver_spi)\n",
    ),
    (
        "host/eh_host_config/include/eh_host_port_master_config.h",
        """#ifdef CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SPI_HD
  #define EH_HOST_PORT_TRANSPORT_IN_USE EH_HOST_PORT_TRANSPORT_SPI_HD
""",
        _SPI_RUNTIME_DEFAULTS
        + """#ifdef CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SPI_HD
  #define EH_HOST_PORT_TRANSPORT_IN_USE EH_HOST_PORT_TRANSPORT_SPI_HD
""",
    ),
    (
        _TRANSPORT + "src/eh_host_bus_spi_hd.c",
        """#include "eh_host_port_master_config.h"

#if EH_HOST_TRANSPORT_BUS_SPI_HD
""",
        """#include "eh_host_port_master_config.h"

"""
        + _renames("spi_hd")
        + """
#if EH_HOST_TRANSPORT_BUS_SPI_HD || EH_HOST_TRANSPORT_SPI_RUNTIME
""",
    ),
    (
        _TRANSPORT + "src/eh_host_bus_spi_hd.c",
        "#define EH_SPIHD_MAX_BUF            ESP_TRANSPORT_HOST_MAX_BUF_SIZE\n",
        """#if EH_HOST_TRANSPORT_SPI_RUNTIME
#define EH_SPIHD_MAX_BUF            ESP_TRANSPORT_SPI_HD_MAX_BUF_SIZE
#else
#define EH_SPIHD_MAX_BUF            ESP_TRANSPORT_HOST_MAX_BUF_SIZE
#endif
""",
    ),
    (
        "port/os/idf/src/eh_host_port_transport_config.c",
        """#if H_TRANSPORT_IN_USE == H_TRANSPORT_SPI_HD
/* Command, address and dummy bits are fixed by the slave HD protocol. */
""",
        """#if H_TRANSPORT_IN_USE == H_TRANSPORT_SPI_HD || EH_HOST_TRANSPORT_SPI_RUNTIME
/* Command, address and dummy bits are fixed by the slave HD protocol. */
""",
    ),
    (
        "port/os/idf/src/eh_host_port_transport_defaults.c",
        """#ifdef CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SPI_HD
struct eh_host_spi_hd_config eh_host_get_default_spi_hd_config(void)
""",
        """#if defined(CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SPI_HD) || EH_HOST_TRANSPORT_SPI_RUNTIME
struct eh_host_spi_hd_config eh_host_get_default_spi_hd_config(void)
""",
    ),
    (
        "host/eh_host_config/include/eh_host_port_master_config.h",
        """#ifdef CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SDIO
#  define EH_HOST_TRANSPORT_BUS_SDIO        1
""",
        """#ifdef CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SDIO
#  define EH_HOST_TRANSPORT_SPI_RUNTIME     1
#else
#  define EH_HOST_TRANSPORT_SPI_RUNTIME     0
#endif

#ifdef CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SDIO
#  define EH_HOST_TRANSPORT_BUS_SDIO        1
""",
    ),
    (
        _TRANSPORT + "src/eh_host_bus_spi.c",
        """#include "eh_host_port_master_config.h"

#if EH_HOST_TRANSPORT_BUS_SPI
""",
        """#include "eh_host_port_master_config.h"

"""
        + _renames("spi")
        + """
#if EH_HOST_TRANSPORT_BUS_SPI || EH_HOST_TRANSPORT_SPI_RUNTIME
""",
    ),
    (
        _TRANSPORT + "src/eh_host_bus_sdio.c",
        """#include "eh_host_port_master_config.h"
#include "eh_host_mcu_transport.h"
""",
        """#include "eh_host_port_master_config.h"
"""
        + _renames("sdio")
        + """#include "eh_host_mcu_transport.h"
""",
    ),
    (
        _TRANSPORT + "src/eh_host_mcu_transport_priv.h",
        "int eh_host_bus_tx(interface_buffer_handle_t *bh);\n",
        "int eh_host_bus_tx(interface_buffer_handle_t *bh);\n"
        "\n#if EH_HOST_TRANSPORT_SPI_RUNTIME\n"
        + _prototypes("spi")
        + _prototypes("spi_hd")
        + _prototypes("sdio")
        + "int eh_host_bus_sdio_in_use(void);\n"
        "int eh_host_bus_spi_fd_in_use(void);\n"
        "uint32_t eh_host_bus_spi_xfer_len(void);\n"
        "#else\n"
        "#define eh_host_bus_sdio_in_use() 1\n"
        "#define eh_host_bus_spi_fd_in_use() 0\n"
        "#endif\n",
    ),
    (
        _TRANSPORT + "include/eh_host_mcu_transport_init_event.h",
        "uint32_t eh_host_mcu_transport_get_cp_transfer_size(void);\n",
        "uint32_t eh_host_mcu_transport_get_cp_transfer_size(void);\n"
        "void eh_host_mcu_transport_reset_cp_transfer_size(void);\n",
    ),
    (
        _TRANSPORT + "src/eh_host_mcu_transport_init_event.c",
        "uint32_t eh_host_mcu_transport_get_cp_transfer_size(void) { return s_cp_transfer_size; }\n",
        "uint32_t eh_host_mcu_transport_get_cp_transfer_size(void) { return s_cp_transfer_size; }\n"
        "void eh_host_mcu_transport_reset_cp_transfer_size(void) { s_cp_transfer_size = 0; }\n",
    ),
    (
        _TRANSPORT + "src/eh_host_bus_spi.c",
        """_Static_assert(EH_SPI_MAX_BUF % HOSTED_MEM_ALIGNMENT == 0,
               "SPI transfer size must be a whole number of cache lines");
""",
        """_Static_assert(EH_SPI_MAX_BUF % HOSTED_MEM_ALIGNMENT == 0,
               "SPI transfer size must be a whole number of cache lines");

#include "eh_host_mcu_transport_init_event.h"

#define EH_SPI_START_BUF ((EH_SPI_MAX_BUF) < 1536 ? (EH_SPI_MAX_BUF) : 1536)

uint32_t eh_host_bus_spi_xfer_len(void)
{
    uint32_t len = eh_host_mcu_transport_get_cp_transfer_size();
    if (len > EH_SPI_MAX_BUF) {
        len = EH_SPI_MAX_BUF;
    }
    len -= len % HOSTED_MEM_ALIGNMENT;
    return len != 0 ? len : EH_SPI_START_BUF;
}
""",
    ),
    (
        _TRANSPORT + "src/eh_host_bus_spi.c",
        "        .length    = EH_SPI_MAX_BUF * 8,\n",
        "        .length    = eh_host_bus_spi_xfer_len() * 8,\n",
    ),
    (
        _TRANSPORT + "src/eh_host_bus_spi.c",
        """        eh_frame_result_t r = eh_frame_decode(s_rx_buf,
                                              (uint16_t)EH_SPI_MAX_BUF, &h);
""",
        """        eh_frame_result_t r = eh_frame_decode(s_rx_buf,
                                              (uint16_t)eh_host_bus_spi_xfer_len(), &h);
""",
    ),
    (
        _TRANSPORT + "src/eh_host_bus_spi.c",
        """    if (len > EH_SPI_MAX_BUF) {
        ESP_LOGE(TAG, "tx len %u > max %u", (unsigned int)len, EH_SPI_MAX_BUF);
""",
        """    if (len > eh_host_bus_spi_xfer_len()) {
        ESP_LOGE(TAG, "tx len %u > max %u", (unsigned int)len, (unsigned int)eh_host_bus_spi_xfer_len());
""",
    ),
    (
        _TRANSPORT + "src/eh_host_bus_spi.c",
        "    eh_host_port_err_t rst = eh_host_port_reset_slave();\n",
        "    eh_host_mcu_transport_reset_cp_transfer_size();\n"
        "    eh_host_port_err_t rst = eh_host_port_reset_slave();\n",
    ),
    (
        _TRANSPORT + "src/eh_host_mcu_transport_send_caps.c",
        '#include "eh_host_mcu_transport_send_caps.h"\n',
        '#include "eh_host_mcu_transport_send_caps.h"\n#include "eh_host_mcu_transport_priv.h"\n',
    ),
    (
        _TRANSPORT + "src/eh_host_mcu_transport_send_caps.c",
        """    uint32_t cp_size = eh_host_mcu_transport_get_cp_transfer_size();
    if (cp_size && cp_size != ESP_TRANSPORT_HOST_MAX_BUF_SIZE) {
        eh_tlv_builder_t b;
        eh_tlv_builder_init(&b, p, EH_TLV_SIZE(4));
        eh_tlv_add_u32_le(&b, EH_HOST_PRIV_SLV_CONFIG_SET_TRANSFER_SIZE,
                          ESP_TRANSPORT_HOST_MAX_BUF_SIZE);
""",
        """    uint32_t cp_size = eh_host_mcu_transport_get_cp_transfer_size();
    uint32_t host_size = eh_host_bus_spi_fd_in_use() ? eh_host_bus_spi_xfer_len()
                         : !eh_host_bus_sdio_in_use() ? ESP_TRANSPORT_SPI_HD_MAX_BUF_SIZE
                         : cp_size < ESP_TRANSPORT_HOST_MAX_BUF_SIZE ? cp_size
                                                                     : ESP_TRANSPORT_HOST_MAX_BUF_SIZE;
    if (cp_size && cp_size != host_size) {
        eh_tlv_builder_t b;
        eh_tlv_builder_init(&b, p, EH_TLV_SIZE(4));
        eh_tlv_add_u32_le(&b, EH_HOST_PRIV_SLV_CONFIG_SET_TRANSFER_SIZE,
                          host_size);
""",
    ),
    (
        _TRANSPORT + "src/eh_host_mcu_transport_init_event.c",
        """#if CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SDIO
    if (eh_host_mcu_transport_sdio_sw_aggr_negotiated()) {
        /* Fail-fast""",
        """#if CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SDIO
    if (eh_host_bus_sdio_in_use()) {
    if (eh_host_mcu_transport_sdio_sw_aggr_negotiated()) {
        /* Fail-fast""",
    ),
    (
        _TRANSPORT + "src/eh_host_mcu_transport_init_event.c",
        """        eh_host_bus_sdio_set_rx_staging_target(target_size);
    }
#endif
""",
        """        eh_host_bus_sdio_set_rx_staging_target(target_size);
    }
    }
#endif
""",
    ),
    (
        "port/os/idf/src/eh_host_port_transport_config.c",
        """#if H_TRANSPORT_IN_USE == H_TRANSPORT_SPI
/* SPI Full Duplex functions */
""",
        """#if H_TRANSPORT_IN_USE == H_TRANSPORT_SPI || EH_HOST_TRANSPORT_SPI_RUNTIME
/* SPI Full Duplex functions */
""",
    ),
    (
        "port/os/idf/src/eh_host_port_transport_defaults.c",
        """#ifdef CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SPI
struct eh_host_spi_config eh_host_get_default_spi_config(void)
""",
        """#if defined(CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SPI) || EH_HOST_TRANSPORT_SPI_RUNTIME
struct eh_host_spi_config eh_host_get_default_spi_config(void)
""",
    ),
    (
        "port/os/idf/src/eh_host_port_transport_defaults.c",
        """#elif EH_HOST_TRANSPORT_BUS_SDIO && defined(ESP_PLATFORM)
void eh_host_port_transport_check_max_freq(uint8_t chip_id)
{
    (void)chip_id;
""",
        """#elif EH_HOST_TRANSPORT_BUS_SDIO && defined(ESP_PLATFORM)
void eh_host_port_transport_check_max_freq(uint8_t chip_id)
{
#if EH_HOST_TRANSPORT_SPI_RUNTIME
    struct eh_host_transport_config *transport;
    if (EH_HOST_TRANSPORT_RC_OK == eh_host_transport_get_config(&transport) &&
        transport->transport_in_use == H_TRANSPORT_SPI) {
        struct eh_host_spi_config *spi;
        unsigned max_mhz = (chip_id == EH_PRIV_FIRMWARE_CHIP_ESP32) ? 10u : 40u;
        if (EH_HOST_TRANSPORT_RC_OK == eh_host_spi_get_config(&spi) && spi->clk_mhz < max_mhz) {
            ESP_LOGW(TAG, "SPI FD clock in-use: [%u]MHz. Can optimize in 1MHz steps till Max[%u]MHz",
                     (unsigned int)spi->clk_mhz, max_mhz);
        }
        return;
    }
    if (EH_HOST_TRANSPORT_RC_OK == eh_host_transport_get_config(&transport) &&
        transport->transport_in_use == H_TRANSPORT_SPI_HD) {
        struct eh_host_spi_hd_config *spi_hd;
        if (EH_HOST_TRANSPORT_RC_OK == eh_host_spi_hd_get_config(&spi_hd) && spi_hd->clk_mhz < 40u) {
            ESP_LOGW(TAG, "SPI HD clock in-use: [%u]MHz. Can optimize in 1MHz steps till Max[%u]MHz",
                     (unsigned int)spi_hd->clk_mhz, 40u);
        }
        return;
    }
#endif
    (void)chip_id;
""",
    ),
]

NEW_FILES = {
    _TRANSPORT + "src/eh_host_bus_dispatch.c": _DISPATCH,
}

_RPC_EVT = "host/features/eh_host_feat_rpc/src/eh_host_feat_rpc_evt.c"
_PORT_POWER = "port/os/idf/src/eh_host_port_power.c"

LIBRARY_PATCHES = [
    (
        _PORT_POWER,
        "eh_host_port_err_t eh_host_port_power_save_config(const eh_host_port_power_save_config_cfg_t *cfg)\n",
        "#if EH_HOST_FEAT_POWER_SAVE_READY\n"
        "eh_host_port_err_t eh_host_port_power_save_config(const eh_host_port_power_save_config_cfg_t *cfg)\n",
    ),
    (
        _PORT_POWER,
        "#if EH_HOST_PORT_HAS_WAKEUP_REASON\n",
        "#endif\n\n#if EH_HOST_PORT_HAS_WAKEUP_REASON\n",
    ),
    (
        _TRANSPORT + "src/eh_host_bus_sdio.c",
        "\tif (!target_size)\n\t\treturn;\n",
        "\tif (target_size <= ESP_TRANSPORT_SDIO_MAX_BUF_SIZE)\n\t\treturn;\n",
    ),
    (
        _RPC_EVT,
        "#include <string.h>\n",
        '#include <string.h>\n\n#include "freertos/FreeRTOS.h"\n#include "freertos/task.h"\n',
    ),
    (
        _RPC_EVT,
        "static _Thread_local int    tl_dispatch_depth;\n",
        """typedef struct eh_rpc_evt_dispatcher {
    TaskHandle_t                   task;
    struct eh_rpc_evt_dispatcher  *next;
} eh_rpc_evt_dispatcher_t;

static eh_rpc_evt_dispatcher_t *g_evt_dispatchers;

static bool evt_task_dispatches(void)
{
    TaskHandle_t task = xTaskGetCurrentTaskHandle();
    for (eh_rpc_evt_dispatcher_t *d = g_evt_dispatchers; d; d = d->next) {
        if (d->task == task) {
            return true;
        }
    }
    return false;
}
""",
    ),
    (
        _RPC_EVT,
        "    g_evt_dispatch_inflight = 0;\n",
        "    g_evt_dispatch_inflight = 0;\n    g_evt_dispatchers = NULL;\n",
    ),
    (
        _RPC_EVT,
        "    if (g_evt_drain_cv && tl_dispatch_depth == 0) {\n",
        "    if (g_evt_drain_cv && !evt_task_dispatches()) {\n",
    ),
    (
        _RPC_EVT,
        "    g_evt_dispatch_inflight++;\n",
        """    eh_rpc_evt_dispatcher_t self = { .task = xTaskGetCurrentTaskHandle(), .next = g_evt_dispatchers };
    g_evt_dispatchers = &self;
    g_evt_dispatch_inflight++;
""",
    ),
    (_RPC_EVT, "    tl_dispatch_depth++;\n", ""),
    (_RPC_EVT, "    tl_dispatch_depth--;\n", ""),
    (
        _RPC_EVT,
        "    g_evt_dispatch_inflight--;\n",
        """    for (eh_rpc_evt_dispatcher_t **pp = &g_evt_dispatchers; *pp; pp = &(*pp)->next) {
        if (*pp == &self) {
            *pp = self.next;
            break;
        }
    }
    g_evt_dispatch_inflight--;
""",
    ),
]


def patch_set(spi_runtime: bool, library: bool) -> tuple[list[tuple[str, str, str]], dict[str, str], str]:
    patches = [*(PATCHES if spi_runtime else []), *(LIBRARY_PATCHES if library else [])]
    files = NEW_FILES if spi_runtime else {}
    digest = hashlib.sha256(
        "\0".join([part for patch in patches for part in patch] + [part for item in files.items() for part in item])
        .encode()
    ).hexdigest()[:16]
    return patches, files, f"v1:{ESP_HOSTED_VERSION}:{digest}"
