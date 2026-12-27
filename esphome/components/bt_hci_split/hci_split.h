#pragma once

#include "esphome/core/defines.h"
#ifdef USE_USB_BLUETOOTH_HCI_SPLIT

#include <cstddef>
#include <cstdint>

#include "esp_err.h"

namespace esphome::bt_hci_split {

class BrLink {
 public:
  virtual void hci_send(uint8_t *data, uint16_t len) = 0;
  virtual bool hci_send_available() = 0;
  virtual uint16_t manufacturer() const = 0;

 protected:
  ~BrLink() = default;
};

// One Bluedroid, two controllers: the USB dongle for BR/EDR, the co-processor's controller
// (esp_hosted, attached by esp32_ble) for LE. Bluedroid sees a single dual-mode controller:
//
// - Commands go by group: LE (OGF 0x08) and vendor commands (Espressif's) to the LE
//   controller, the rest to the dongle; commands naming a connection go where it lives.
//   Reset, the event masks and the flow control set-up go to both and are answered once.
// - Features come from the dongle with LE marked supported; supported commands are merged.
// - LE connection handles are renumbered (0x0E00 up) so they cannot meet the dongle's.
// - Bluedroid's address is the co-processor's, written to a Broadcom dongle as well; any other
//   dongle keeps its own on air (its BR/EDR pairing is computed by the dongle).
//
// esp32_ble attaches Bluedroid to the splitter after the esp_hosted set-up; the splitter reaches the
// co-processor's controller through esp_hosted's HCI channel itself.
esp_err_t attach();
/// The dongle is ready: BR/EDR traffic goes to it from now on.
void set_br(BrLink *br);
bool br_idle();
bool le_idle();

/// USB task: an H4 packet from the dongle.
void br_recv(uint8_t *h4, size_t len);
/// USB task: the dongle can take another packet.
void br_send_available();
/// Main loop: log ACL continuations that arrived without their start, per side, since the last call.
void report_acl();
/// Bluedroid came up with the dongle there and it still is: BR/EDR (Classic) can be used.
bool br_up();

}  // namespace esphome::bt_hci_split

#endif  // USE_USB_BLUETOOTH_HCI_SPLIT
