#include "api_server.h"
#ifdef USE_API
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include "api_connection.h"
#include "api_connection_buffer.h"
#include "esphome/components/network/util.h"
#ifdef USE_API_NOISE_GENERATE
#include "esphome/core/alloc_helpers.h"
#endif
#include "esphome/core/application.h"
#include "esphome/core/defines.h"
#include "esphome/components/api_core/entity_settings.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/util.h"
#include "esphome/core/version.h"
#ifdef USE_API_HOMEASSISTANT_SERVICES
#include "homeassistant_service.h"
#endif
#ifdef USE_API_USER_DEFINED_ACTIONS
#include "esphome/core/component_iterator.h"
#include "user_services.h"
#endif
#if defined(USE_API_MDNS_RUNTIME) && defined(USE_MDNS)
#include "esphome/components/mdns/mdns_runtime.h"
#ifdef USE_DASHBOARD_IMPORT
#include "esphome/components/dashboard_import/dashboard_import.h"
#endif
#endif

#ifdef USE_LOGGER
#include "esphome/components/logger/logger.h"
#endif
#ifdef USE_SAFE_MODE_SPLIT
#include "esphome/components/safe_mode/safe_mode.h"
#endif
#if defined(USE_IR_RF) && defined(USE_PACKAGE_MANAGER)
#include "esphome/components/ir_rf_base/ir_rf_base.h"
#endif

#include <algorithm>
#include <utility>

namespace esphome::api {

ESPHOME_LOG_TAG(TAG, "api");

// APIServer
APIServer *global_api_server = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

APIServer::APIServer() { global_api_server = this; }

APIServer::~APIServer() {
  if (global_api_server == this)
    global_api_server = nullptr;
}

void APIServer::socket_failed_(const LogString *msg) {
  ESP_LOGW(TAG, "Socket %s: errno %d", LOG_STR_ARG(msg), errno);
  this->socket_.close();
#ifdef USE_API_OUTGOING_CONNECTION
  // Dial-out needs no listener; degrade instead of stopping the component
  this->status_set_error(LOG_STR("listen socket failed"));
#else
  this->mark_failed();
#endif
}

#if defined(USE_API_MDNS_RUNTIME) && defined(USE_MDNS)
static void announce_mdns(APIServer *server) {
  char mac[MAC_ADDRESS_BUFFER_SIZE];
  char hash[format_hex_size(sizeof(uint32_t))];
  get_mac_address_into_buffer(mac);
  format_hex_to(hash, App.get_config_hash());
  mdns::RuntimeTxt txt[13];
  size_t count = 0;
  const StringRef friendly_name = network::device_friendly_name();
  if (!friendly_name.empty())
    txt[count++] = {"friendly_name", friendly_name.c_str()};
  txt[count++] = {"version", ESPHOME_VERSION};
  txt[count++] = {"config_hash", hash};
  txt[count++] = {"mac", mac};
#ifdef USE_ESP32
  txt[count++] = {"platform", "ESP32"};
#endif
  txt[count++] = {"board", ESPHOME_BOARD};
#ifdef USE_ESP32
  if (network::addon_wifi != nullptr) {
    txt[count++] = {"network", "wifi"};
  } else if (network::addon_ethernet != nullptr) {
    txt[count++] = {"network", "ethernet"};
  }
#elif defined(USE_WIFI)
  txt[count++] = {"network", "wifi"};
#elif defined(USE_ETHERNET)
  txt[count++] = {"network", "ethernet"};
#endif
#ifdef USE_API_NOISE
  const bool has_psk = server->get_noise_ctx().has_psk();
  txt[count++] = {has_psk ? "api_encryption" : "api_encryption_supported", "Noise_NNpsk0_25519_ChaChaPoly_SHA256"};
#ifndef USE_API_NOISE_PSK_FROM_YAML
  if (!has_psk)
    txt[count++] = {"api_provisioning", "zero-psk"};
#endif
#endif
#ifdef USE_OTA_SIGNED_VERIFICATION
  txt[count++] = {"ota_signed", "1"};
#endif
#ifdef ESPHOME_PROJECT_NAME
  txt[count++] = {"project_name", ESPHOME_PROJECT_NAME};
  txt[count++] = {"project_version", ESPHOME_PROJECT_VERSION};
#endif
#ifdef USE_DASHBOARD_IMPORT
  txt[count++] = {"package_import_url", dashboard_import::get_package_import_url()};
#endif
  if (!mdns::add_runtime_service("_esphomelib", "_tcp", server->get_port(), txt, count))
    return;
  note_registration([](void *, void *, void *) { mdns::remove_runtime_service("_esphomelib", "_tcp"); }, server,
                    nullptr, nullptr);
}
#endif

void APIServer::setup() {
  global_entity_settings.sign_on(ENTITY_API_OFF, this->publish_all_entities_);
#ifdef USE_API_NOISE_GENERATE
  global_commands.add_provider(this);
#endif
#ifdef USE_API_COMMANDS
  global_user_services.carry_commands();
#endif
  api_connected_hook = []() { return global_api_server != nullptr && global_api_server->is_connected(); };
  api_port_hook = []() -> uint16_t { return global_api_server != nullptr ? global_api_server->get_port() : 0; };
#ifdef USE_API_NOISE
  api_encryption_hook = []() { return global_api_server != nullptr && global_api_server->get_noise_ctx().has_psk(); };
#endif
  note_registration(
      [](void *, void *, void *) {
        api_connected_hook = nullptr;
        api_port_hook = nullptr;
        api_encryption_hook = nullptr;
      },
      this, nullptr, nullptr);
#if defined(USE_IR_RF) && defined(USE_PACKAGE_MANAGER)
  ir_rf_base::IrRfEntity::receive_hook = [](uint32_t device_id, uint32_t key, remote_base::RawTimingsView timings) {
    if (global_api_server != nullptr)
      global_api_server->send_infrared_rf_receive_event(device_id, key, timings);
  };
  ir_rf_base::IrRfEntity::reply_hook = [](APIConnection *conn, uint32_t device_id, uint32_t key, bool sent) {
    return conn->send_infrared_rf_transmit_complete(device_id, key, sent);
  };
  note_registration(
      [](void *, void *, void *) {
        ir_rf_base::IrRfEntity::receive_hook = nullptr;
        ir_rf_base::IrRfEntity::reply_hook = nullptr;
      },
      this, nullptr, nullptr);
#endif
#ifdef USE_API_USER_DEFINED_ACTIONS
  ComponentIterator::service_step_hook = &ComponentIterator::service_step;
  note_registration([](void *, void *, void *) { ComponentIterator::service_step_hook = nullptr; }, this, nullptr,
                    nullptr);
#endif
#ifdef USE_API_HOMEASSISTANT_IMPORTS
  if (this->homeassistant_subscribe_publisher_ != nullptr)
    this->homeassistant_subscribe_publisher_();
#endif
#ifdef USE_API_NOISE
  // Always reserve the slot: flash preferences are positional on esp8266, so
  // a yaml key build must keep the layout of a runtime key build
  this->noise_pref_ = global_preferences->make_preference<SavedNoisePsk>(noise::NOISE_PSK_PREF_HASH, true);
#ifndef USE_API_NOISE_PSK_FROM_YAML
  this->setup_noise_psk_();
#endif
#endif
#if defined(USE_API_MDNS_RUNTIME) && defined(USE_MDNS)
  announce_mdns(this);
#endif

#ifdef USE_LOGGER
  if (logger::global_logger != nullptr) {
    logger::global_logger->add_log_callback(bind_method<&APIServer::on_log>(this));
  }
#endif

#ifdef USE_CAMERA
  this->listen_camera();
#endif

  App.add_on_entities_changed_callback([this]() { this->defer("relist", [this]() { this->relist_clients(); }); });
  App.add_on_entity_event_callback([this](const char *, EntityBase *entity, bool added) {
    if (added)
      return;
    for (auto &c : this->active_clients())
      c->forget_entity(entity);
  });

  // Initialize last_connected_ for reboot timeout tracking
  this->last_connected_ = App.get_loop_component_start_time();
#if defined(USE_PROVISIONING) && defined(USE_API_NOISE)
  // Register with the provisioning manager (provisioning:) as a source and
  // report our current state (provisioned == an encryption key is set). When the
  // window closes, disconnect any client still attempting to provision so it learns
  // the reason. The manager owns the timeout, window state and on_timeout automation.
  if (provisioning::global_provisioning_manager != nullptr) {
    this->provisioning_source_ = provisioning::global_provisioning_manager->register_source();
    provisioning::global_provisioning_manager->set_source_provisioned(this->provisioning_source_,
                                                                      this->noise_ctx_.has_psk());
    provisioning::global_provisioning_manager->add_on_closed_callback([this]() {
      for (auto &c : this->active_clients()) {
        DisconnectRequest req;
        req.reason = enums::DISCONNECT_REASON_PROVISIONING_CLOSED;
        // Best-effort: if the send buffer is full the reason is dropped, but the
        // client still learns the window is closed when it reconnects (rejected at
        // hello) or via the socket close.
        if (!c->send_message(req)) {
          API_LOG_MSG_DROPPED(TAG, "Disconnect request");
        }
        // Close it even if the client ignores the request
        c->flags_.next_close = true;
      }
    });
  }
#endif
  // Set warning status if reboot timeout is enabled (suppressed while provisioning
  // is pending so the device waits to be onboarded instead of rebooting).
  if (this->reboot_timeout_ != 0 && !this->provisioning_pending_()) {
    this->status_set_warning(LOG_STR("waiting for client connection"));
  }
#ifdef USE_API_OUTGOING_CONNECTION
  this->outgoing_conn_.setup();
#endif

  // Listener last: on failure socket_failed_() returns early, and an
  // outgoing_connection build keeps dialing out without one
  // monitored for incoming connections
  if (!this->socket_.open(socket::IP_DOMAIN, SOCK_STREAM, 0, true)) {
    this->socket_failed_(LOG_STR("creation"));
    return;
  }
  int enable = 1;
  int err = this->socket_.setsockopt(SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(int));
  if (err != 0) {
    ESP_LOGW(TAG, "Socket reuseaddr: errno %d", errno);
    // we can still continue
  }
  err = this->socket_.setblocking(false);
  if (err != 0) {
    this->socket_failed_(LOG_STR("nonblocking"));
    return;
  }

  struct sockaddr_storage server;

  socklen_t sl = socket::set_sockaddr_any((struct sockaddr *) &server, sizeof(server), this->port_);
  if (sl == 0) {
    this->socket_failed_(LOG_STR("set sockaddr"));
    return;
  }

  err = this->socket_.bind((struct sockaddr *) &server, sl);
  if (err != 0) {
    this->socket_failed_(LOG_STR("bind"));
    return;
  }

  err = this->socket_.listen(this->listen_backlog_);
  if (err != 0) {
    this->socket_failed_(LOG_STR("listen"));
  }
}

void APIServer::loop() {
  // Accept new clients only if the socket exists and has incoming connections
#ifdef USE_SAFE_MODE_SPLIT
  const bool accepting =
      safe_mode::global_safe_mode_component == nullptr || safe_mode::global_safe_mode_component->tiers_ready();
#else
  const bool accepting = true;
#endif
  if (accepting && App.packages_loaded() && !App.packages_busy() && this->socket_.is_open() &&
      this->socket_.ready()) {
    this->accept_new_connections_();
  }

#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
  if (this->action_response_unsent_) {
    // A retry from on_error that is dropped again sets it for the next pass
    this->action_response_unsent_ = false;
    this->fail_pending_action_responses_(false, StringRef("Not sent"));
  }
#endif

  const bool connected = network::is_connected();
#ifdef USE_NOISE_SPARE_EPHEMERAL
  if (connected && !noise::has_spare_ephemeral()) {
    this->refill_spare_ephemeral_();
  }
#endif

#ifdef USE_API_OUTGOING_CONNECTION
  if (!this->shutting_down_) {
    this->outgoing_conn_.loop(this);
  }
#endif

  if (this->api_connection_count_ == 0) {
    // Check reboot timeout - done in loop to avoid scheduler heap churn
    // (cancelled scheduler items sit in heap memory until their scheduled time).
    // Suppressed while a provisioning window is pending so the device waits to be
    // onboarded / reset instead of rebooting itself; resumes once provisioned.
    if (this->reboot_timeout_ != 0 && !this->provisioning_pending_()) {
      const uint32_t now = App.get_loop_component_start_time();
      if (App.packages_busy())
        this->last_connected_ = now;
      if (now - this->last_connected_ > this->reboot_timeout_) {
        ESP_LOGE(TAG, "No clients; rebooting");
        App.reboot();
      }
    }
    return;
  }

  // Process clients and remove disconnected ones in a single pass
  if (!connected) {
    // Network is down - disconnect all clients
    for (auto &client : this->active_clients()) {
#ifdef USE_API_LOOPBACK_CLIENTS
      // A client on the IPv4 loopback address, such as one bridged from a serial port, does not need the network
      if (client->flags_.loopback) {
        continue;
      }
#endif
      client->on_fatal_error();
      client->log_client_(ESPHOME_LOG_LEVEL_WARN, LOG_STR("Network down; disconnect"));
    }
    // Continue to process and clean up the clients below
  }

  uint8_t client_index = 0;
  while (client_index < this->api_connection_count_) {
    auto &client = this->clients_[client_index];

    // Common case: process active client
    if (!client->flags_.remove) {
      client->loop();
    }
    // Handle disconnection promptly - close socket to free LWIP PCB
    // resources and prevent retransmit crashes on ESP8266.
    if (client->flags_.remove) {
      // Rare case: handle disconnection (don't increment - swapped element needs processing)
      this->remove_client_(client_index);
    } else {
      client_index++;
    }
  }
}

#ifdef USE_NOISE_SPARE_EPHEMERAL
// An OTA handshake is not visible here and just pays the refill it triggered
void APIServer::refill_spare_ephemeral_() {
  const uint32_t now = App.get_loop_component_start_time();
  for (auto &client : this->active_clients()) {
    if (client->is_still_connecting(now)) {
      return;
    }
  }
  // Generating the key pair cannot be split across loop passes
  UnavoidableBlockingScope scope;
  noise::prepare_spare_ephemeral();
}
#endif

void APIServer::remove_client_(uint8_t client_index) {
  auto &client = this->clients_[client_index];

#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES
  this->unregister_active_action_calls_for_connection(client.get());
#endif
  ESP_LOGV(TAG, "Remove connection %s", client->get_name());

#ifdef USE_API_CLIENT_DISCONNECTED_TRIGGER
  // Save client info before closing socket and removal for the trigger
  char client_name[CLIENT_INFO_NAME_MAX_LEN];
  memcpy(client_name, client->get_name(), sizeof(client_name));
  char peername[socket::SOCKADDR_STR_LEN];
  client->get_peername_to(peername);
#endif

  // Read before the swap-and-reset below destroys the connection
  const bool was_authenticated = client->is_authenticated();
#ifdef USE_API_OUTGOING_CONNECTION
  if (client->flags_.outgoing_connection_target) {
    this->outgoing_target_count_--;
  }
  this->outgoing_conn_.on_client_removed(client.get(), was_authenticated);
#endif

  // Close socket now (was deferred from on_fatal_error to allow getpeername)
  client->helper_->close();

  // Swap-and-reset: move the removed client to the trailing slot and null it out so slots
  // [api_connection_count_, N) remain nullptr.
  const uint8_t last_index = this->api_connection_count_ - 1;
  if (client_index < last_index) {
    std::swap(this->clients_[client_index], this->clients_[last_index]);
  }
  // Drop the count before resetting the slot. reset() runs ~APIConnection(), which can reenter the
  // server (e.g. voice_assistant unsubscribes in its disconnect trigger, publishing entity state ->
  // on_*_update iterating active_clients()). Excluding the dying slot from the active range first
  // keeps that reentrant iteration from dereferencing the now-null slot.
  this->api_connection_count_--;
  this->clients_[last_index].reset();

#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
  // No client is left that could answer the pending action calls, so they fail
  bool has_subscriber = false;
  for (auto &other : this->active_clients())
    has_subscriber |= other->flags_.service_call_subscription;
  // Calls that were never sent keep their "Not sent" from loop()
  if (!has_subscriber)
    this->fail_pending_action_responses_(true, StringRef("Disconnected"));
#endif

  // Last client disconnected - set warning and start tracking for reboot timeout
  // (suppressed while provisioning is pending - see loop()).
  // Refresh on every authenticated removal, not just the last one, so an
  // unauthenticated straggler removed later (e.g. a port scan, or a dial to
  // a host that accepts TCP but never speaks the API) cannot discard a
  // healthy session's timestamp and trigger a spurious reboot
  if (was_authenticated) {
    this->last_connected_ = App.get_loop_component_start_time();
  }
  if (this->api_connection_count_ == 0 && this->reboot_timeout_ != 0 && !this->provisioning_pending_()) {
    this->status_set_warning(LOG_STR("waiting for client connection"));
  }

#ifdef USE_API_CLIENT_DISCONNECTED_TRIGGER
  // Fire trigger after client is removed so api.connected reflects the true state
  this->client_disconnected_callback_.call(StringRef(client_name), StringRef(peername));
#endif
}

void __attribute__((flatten)) APIServer::accept_new_connections_() {
  while (true) {
    struct sockaddr_storage source_addr;
    socklen_t addr_len = sizeof(source_addr);

    auto sock = this->socket_.accept_loop_monitored((struct sockaddr *) &source_addr, &addr_len);
    if (!sock)
      break;

    char peername[socket::SOCKADDR_STR_LEN];
    sock->getpeername_to(peername);

    // Check if we're at the connection limit
    if (this->at_client_limit_()) {
      ESP_LOGW(TAG, "Max connections (%d), rejecting %s", MAX_API_CONNECTIONS, peername);
      // Immediately close - socket destructor will handle cleanup
      sock.reset();
      continue;
    }

    ESP_LOGD(TAG, "Accept %s", peername);

#ifdef USE_API_LOOPBACK_CLIENTS
    uint32_t ipv4;
    this->add_client_(std::move(sock))->flags_.loopback =
        socket::sockaddr_to_ipv4((struct sockaddr *) &source_addr, &ipv4) && (ntohl(ipv4) >> 24) == 127;
#else
    this->add_client_(std::move(sock));
#endif
  }
}

APIConnection *APIServer::add_client_(std::unique_ptr<socket::Socket> sock) {
  auto *conn = new APIConnection(std::move(sock), this);  // NOLINT(cppcoreguidelines-owning-memory)
  this->clients_[this->api_connection_count_++].reset(conn);
  conn->start();

  // First client connected - clear warning. The reboot watchdog timestamp is
  // refreshed when an authenticated client is removed (see remove_client_),
  // never on bare TCP connects.
  if (this->api_connection_count_ == 1 && this->reboot_timeout_ != 0 && !this->provisioning_pending_()) {
    this->status_clear_warning();
  }
  return conn;
}

#ifdef USE_API_OUTGOING_CONNECTION
APIConnection *APIServer::add_outgoing_client_(std::unique_ptr<socket::Socket> sock) {
  // Re-check at the handoff: inbound clients may have taken the last slot and
  // the PSK may have been cleared since the dial started (mark_outgoing()
  // needs the noise helper)
  const bool at_limit = this->at_client_limit_();
  if (at_limit || !this->noise_ctx_.has_psk()) {
    ESP_LOGW(TAG, "Dropping outgoing connection (%s)",
             at_limit ? LOG_STR_LITERAL("max connections") : LOG_STR_LITERAL("no key"));
    return nullptr;
  }
  auto *conn = this->add_client_(std::move(sock));
  // After start(): sends our server hello first so the peer can pick the key
  conn->mark_outgoing();
  return conn;
}

void APIServer::on_outgoing_target_client(APIConnection *conn) {
  this->outgoing_target_count_++;
  this->outgoing_conn_.on_target_client(conn);
}
#endif

void APIServer::dump_config() {
  char addr_buf[network::USE_ADDRESS_BUFFER_SIZE];
  ESP_LOGCONFIG(TAG,
                "Server:\n"
                "  Address: %s:%u\n"
                "  Listen backlog: %u\n"
                "  Max connections: %u",
                network::get_use_address_to(addr_buf), this->port_, this->listen_backlog_, MAX_API_CONNECTIONS);
#ifdef USE_API_NOISE
  ESP_LOGCONFIG(TAG, "  Noise encryption: %s", YESNO(this->noise_ctx_.has_psk()));
  if (!this->noise_ctx_.has_psk()) {
    ESP_LOGCONFIG(TAG, "  Supports encryption: YES");
  }
#else
  ESP_LOGCONFIG(TAG, "  Noise encryption: NO");
#endif
#ifdef USE_API_OUTGOING_CONNECTION
  this->outgoing_conn_.dump_config();
#endif
#ifdef USE_API_HOMEASSISTANT_IMPORTS
  if (this->homeassistant_dump_publisher_ != nullptr)
    this->homeassistant_dump_publisher_();
#endif
}

// The checks stay apart from the loop so a publish with no client builds no stack frame
void APIServer::on_entity_state_(EntityBase &obj, uint16_t message_type, uint8_t estimated_size) {
  if (!obj.is_internal() && this->api_connection_count_ != 0 && !this->is_hidden(&obj))
    this->send_entity_state_(obj, message_type, estimated_size);
}
void __attribute__((noinline)) APIServer::send_entity_state_(EntityBase &obj, uint16_t message_type,
                                                             uint8_t estimated_size) {
  for (auto &c : this->active_clients()) {
    if (c->flags_.state_subscription)
      c->send_message_smart_(&obj, message_type, estimated_size);
  }
}

#ifdef USE_EVENT
void APIServer::on_event(event::Event *obj) {
  if (obj->is_internal() || this->is_hidden(obj))
    return;
  for (auto &c : this->active_clients()) {
    if (c->flags_.state_subscription)
      c->send_event(obj);
  }
}
#endif

#ifdef USE_ZWAVE_PROXY
void APIServer::on_zwave_proxy_request(const ZWaveProxyRequest &msg) {
  // We could add code to manage a second subscription type, but, since this message type is
  //  very infrequent and small, we simply send it to all clients
  for (auto &c : this->active_clients()) {
    if (!c->send_message(msg)) {
      API_LOG_MSG_DROPPED(TAG, "Home ID notification");
    }
  }
}
#endif

#ifdef USE_SERIAL_PROXY_USB_IDENTITY
void APIServer::send_serial_proxy_identity(const SerialProxyIdentity &msg) {
  for (auto &c : this->active_clients()) {
    if (c->flags_.serial_proxy_identity_subscription)
      c->send_serial_proxy_identity(msg);
  }
}
#endif

#ifdef USE_IR_RF
void APIServer::send_infrared_rf_receive_event([[maybe_unused]] uint32_t device_id, uint32_t key,
                                               std::span<const int32_t> timings) {
  InfraredRFReceiveEvent resp{};
#ifdef USE_DEVICES
  resp.device_id = device_id;
#endif
  resp.key = key;
  resp.timings = &timings;

  for (auto &c : this->active_clients())
    c->send_infrared_rf_receive_event(resp);
}

#endif

#ifdef USE_API_HOMEASSISTANT_SERVICES
bool APIServer::send_homeassistant_action(const HomeassistantActionRequest &call) {
  bool has_subscriber = false;
  bool sent = false;
  for (auto &client : this->active_clients()) {
    if (!client->flags_.service_call_subscription)
      continue;
    has_subscriber = true;
    sent |= client->send_homeassistant_action(call);
  }
  if (!has_subscriber) {
    // Home Assistant subscribes to actions shortly *after* authenticating, so actions
    // fired right at connection time (on_client_connected, on_time_sync, ...) can
    // arrive before the subscription and are lost - warn instead of failing silently.
    ESP_LOGW(TAG, "Home Assistant %s '%.*s' dropped; %s",
             call.is_event ? LOG_STR_LITERAL("event") : LOG_STR_LITERAL("action"),
             static_cast<int>(call.service.size()), call.service.empty() ? "" : call.service.progmem_ptr(),
             this->is_connected() ? LOG_STR_LITERAL("client has not subscribed to actions (yet)")
                                  : LOG_STR_LITERAL("no client connected"));
  }
  return sent;
}

bool APIServer::has_homeassistant_action_subscriber() const {
  for (uint8_t i = 0; i < this->api_connection_count_; i++) {
    if (this->clients_[i]->flags_.service_call_subscription)
      return true;
  }
  return false;
}
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
void APIServer::register_action_response_callback(uint32_t call_id, bool sent, ActionResponseCallback callback) {
  this->action_response_callbacks_.push_back({call_id, sent, std::move(callback)});
  // Failed on the next loop pass, so an on_error that sends the action again does not recurse
  if (!sent)
    this->action_response_unsent_ = true;
}

void APIServer::fail_pending_action_responses_(bool sent, StringRef error_message) {
  auto &pending = this->action_response_callbacks_;
  // Only the calls pending now: one an on_error starts is added behind them
  for (size_t i = 0, n = pending.size(); i < n && i < pending.size();) {
    if (pending[i].sent == sent) {
      this->fail_action_response_(pending[i].call_id, error_message);  // erases entry i
      n--;
    } else {
      i++;
    }
  }
}

void APIServer::fail_action_response_(uint32_t call_id, StringRef error_message) {
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES_JSON
  this->handle_action_response(call_id, false, error_message, nullptr, 0);
#else
  this->handle_action_response(call_id, false, error_message);
#endif
}

#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES_JSON
void APIServer::handle_action_response(uint32_t call_id, bool success, StringRef error_message,
                                       const uint8_t *response_data, size_t response_data_len) {
#else
void APIServer::handle_action_response(uint32_t call_id, bool success, StringRef error_message) {
#endif
  for (auto it = this->action_response_callbacks_.begin(); it != this->action_response_callbacks_.end(); ++it) {
    if (it->call_id == call_id) {
      auto callback = std::move(it->callback);
      this->action_response_callbacks_.erase(it);
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES_JSON
      ActionResponse response(success, error_message, response_data, response_data_len);
#else
      ActionResponse response(success, error_message);
#endif
      callback(response);
      return;
    }
  }
}
#endif  // USE_API_HOMEASSISTANT_ACTION_RESPONSES
#endif  // USE_API_HOMEASSISTANT_SERVICES

#ifdef USE_API_HOMEASSISTANT_STATES
void APIServer::add_state_subscription_(const char *entity_id, const char *attribute,
                                        Callback<void(StringRef)> callback, bool once) {
  const HomeAssistantStateSubscription sub{
      entity_id, attribute, callback, once,
      HomeAssistantStateSubscription::unsent_entity_id_len(strlen(entity_id), once)};
#ifdef HOMEASSISTANT_STATE_SUBSCRIPTION_COUNT
  static constexpr size_t COUNTED_SLOTS = HOMEASSISTANT_STATE_SUBSCRIPTION_COUNT;
  if (this->state_subs_.size() < COUNTED_SLOTS) {
    this->state_subs_.push_back(sub);
    return;
  }
#endif
  this->add_extra_state_subscription_(sub);
}

void APIServer::add_extra_state_subscription_(const HomeAssistantStateSubscription &sub) {
  uint16_t capacity;
  this->extra_state_subs_ = static_cast<HomeAssistantStateSubscription *>(callback_manager_grow(
      this->extra_state_subs_, this->extra_state_sub_count_, capacity, sizeof(HomeAssistantStateSubscription)));
  this->extra_state_subs_[this->extra_state_sub_count_++] = sub;
}

// Strings and callback of a std::string subscription; never freed, so the record's pointers stay valid
struct OwnedStateSubscription {
  std::string entity_id;
  std::string attribute;
  std::function<void(StringRef)> callback;
};

static APIServer::HomeAssistantStateSubscription make_owned_state_subscription(std::string entity_id,
                                                                               optional<std::string> attribute,
                                                                               std::function<void(StringRef)> &&f,
                                                                               bool once) {
  // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
  auto *owned = new OwnedStateSubscription{std::move(entity_id),
                                           attribute.has_value() ? std::move(*attribute) : std::string(), std::move(f)};
  return {owned->entity_id.c_str(), attribute.has_value() ? owned->attribute.c_str() : nullptr,
          Callback<void(StringRef)>::create([owned](StringRef state) { owned->callback(state); }), once,
          APIServer::HomeAssistantStateSubscription::unsent_entity_id_len(owned->entity_id.size(), once)};
}

// Not in state_subs_: its slots are counted for the homeassistant entities
void APIServer::subscribe_home_assistant_state(std::string entity_id, optional<std::string> attribute,
                                               std::function<void(StringRef)> &&f) {
  this->add_extra_state_subscription_(
      make_owned_state_subscription(std::move(entity_id), std::move(attribute), std::move(f), false));
}

void APIServer::get_home_assistant_state(std::string entity_id, optional<std::string> attribute,
                                         std::function<void(StringRef)> &&f) {
  this->add_extra_state_subscription_(
      make_owned_state_subscription(std::move(entity_id), std::move(attribute), std::move(f), true));
}

APIServer::HomeAssistantStateSubscription *APIServer::get_state_sub(size_t index) {
  std::span<HomeAssistantStateSubscription> counted = this->state_sub_list_(false);
  if (index < counted.size())
    return &counted[index];
  index -= counted.size();
  std::span<HomeAssistantStateSubscription> extra = this->state_sub_list_(true);
  return index < extra.size() ? &extra[index] : nullptr;
}

void APIServer::disarm_state_gets() {
  for (bool extra : {false, true}) {
    for (auto &sub : this->state_sub_list_(extra))
      sub.mark_done();
  }
}

#ifdef USE_API_WIZARD_LINKED_INPUTS
void APIServer::update_state_subscription_entity_id(const char *entity_id) {
  const size_t len = strlen(entity_id);
  auto update = [entity_id, len](HomeAssistantStateSubscription *it, HomeAssistantStateSubscription *end) {
    for (; it != end; ++it) {
      // A get waits for the resend of the new id, like a new subscription
      if (it->entity_id == entity_id)
        it->entity_id_len = HomeAssistantStateSubscription::unsent_entity_id_len(len, it->once);
    }
  };
#ifdef HOMEASSISTANT_STATE_SUBSCRIPTION_COUNT
  update(this->state_subs_.begin(), this->state_subs_.end());
#endif
  update(this->extra_state_subs_, this->extra_state_subs_ + this->extra_state_sub_count_);
}
#endif
#endif

#ifdef USE_API_NOISE
#ifndef USE_API_NOISE_PSK_FROM_YAML
bool APIServer::update_noise_psk_(const SavedNoisePsk &new_psk, const LogString *save_log_msg,
                                  const LogString *fail_log_msg, bool make_active) {
  if (!this->noise_pref_.save(&new_psk)) {
    ESP_LOGW(TAG, "%s", LOG_STR_ARG(fail_log_msg));
    return false;
  }
  if (!this->noise_pref_.sync()) {
    ESP_LOGW(TAG, "Failed to sync preferences");
    return false;
  }
  ESP_LOGD(TAG, "%s", LOG_STR_ARG(save_log_msg));
  if (make_active) {
    this->set_timeout(100, [this]() {
      // Re-read the PSK from preferences rather than capturing the 32-byte array
      // in the lambda (which would exceed std::function SBO and heap-allocate).
      if (!this->load_and_apply_noise_psk_()) {
        ESP_LOGW(TAG, "Failed to load saved PSK for activation");
        return;
      }
      ESP_LOGW(TAG, "Disconnecting all clients to reset PSK");
      for (auto &c : this->active_clients()) {
        DisconnectRequest req;
        if (!c->send_message(req)) {
          API_LOG_MSG_DROPPED(TAG, "Disconnect request");
        }
        // Force it: a session from before the key was active must not survive
        c->flags_.next_close = true;
      }
    });
  }
  return true;
}

bool APIServer::load_and_apply_noise_psk_() {
  // Load into a temp so a failed read cannot disturb the key in use
  SavedNoisePsk loaded{};
  if (!this->noise_pref_.load(&loaded))
    return false;
  this->saved_psk_ = loaded;
  // An unprovisioned device stores the reserved all-zeros key, which is no key
  const bool has_key = !noise::NoiseContext::is_all_zeros(this->saved_psk_.psk);
  this->noise_ctx_.set_psk(has_key ? this->saved_psk_.psk.data() : nullptr);
  return true;
}

void APIServer::set_encryption_key(const char *base64) {
  static constexpr size_t ENCODED_SIZE = 44;
  if (base64 == nullptr || base64[0] == '\0')
    return;
  noise::psk_t psk;
  if (strlen(base64) != ENCODED_SIZE || base64[ENCODED_SIZE - 1] != '=' ||
      base64_decode(reinterpret_cast<const uint8_t *>(base64), ENCODED_SIZE, psk.data(), psk.size()) != psk.size() ||
      noise::NoiseContext::is_all_zeros(psk)) {
    ESP_LOGW(TAG, "Pre-defined Noise PSK is not base64 of 32 bytes");
    return;
  }
  this->saved_psk_.psk = psk;
  this->predefined_psk_ = true;
}

void APIServer::store_and_apply_noise_psk_() {
  if (!this->noise_pref_.save(&this->saved_psk_) || !global_preferences->sync()) {
    ESP_LOGW(TAG, "Failed to save Noise PSK");
  }
  this->noise_ctx_.set_psk(this->saved_psk_.psk.data());
}

void APIServer::setup_noise_psk_() {
  if (this->predefined_psk_) {
    SavedNoisePsk saved{};
    if (this->noise_pref_.load(&saved) && saved.psk == this->saved_psk_.psk) {
      this->noise_ctx_.set_psk(this->saved_psk_.psk.data());
    } else {
      this->store_and_apply_noise_psk_();
    }
    return;
  }
  if (this->load_and_apply_noise_psk_() && this->noise_ctx_.has_psk()) {
    ESP_LOGD(TAG, "Loaded saved Noise PSK");
    return;
  }
#ifdef USE_API_NOISE_GENERATE
  if (!random_bytes(this->saved_psk_.psk.data(), this->saved_psk_.psk.size()) ||
      noise::NoiseContext::is_all_zeros(this->saved_psk_.psk)) {
    this->saved_psk_ = {};
    ESP_LOGE(TAG, "No random bytes for a Noise PSK");
    return;
  }
  this->store_and_apply_noise_psk_();
  ESP_LOGI(TAG, "Generated Noise PSK");
#endif
}

#ifdef USE_API_NOISE_GENERATE
static constexpr char KEY_COMMAND[] = "api_key";

size_t APIServer::command_name(uint16_t index, char *buffer, size_t size) const {
  if (size == 0)
    return 0;
  const size_t length = index == 0 ? std::min<size_t>(sizeof(KEY_COMMAND) - 1, size - 1) : 0;
  memcpy(buffer, KEY_COMMAND, length);
  buffer[length] = '\0';
  return length;
}

bool APIServer::run_command(const char *name, const char *, size_t, uint32_t call_id, const char **problem) {
  if (strcmp(name, KEY_COMMAND) != 0)
    return false;
  if (!global_commands.over_serial(call_id)) {
    *problem = "unknown command";
    return false;
  }
  if (!this->noise_ctx_.has_psk()) {
    *problem = "no key";
    return false;
  }
  const std::string key = base64_encode(this->saved_psk_.psk.data(), this->saved_psk_.psk.size());
  char json[64];
  const int written = snprintf(json, sizeof(json), "{\"key\":\"%s\"}", key.c_str());
  global_commands.respond(call_id, true, "", reinterpret_cast<const uint8_t *>(json), static_cast<size_t>(written));
  return true;
}
#endif

bool APIServer::save_noise_psk(noise::psk_t psk, bool make_active) {
  if (this->saved_psk_.psk == psk) {
    ESP_LOGW(TAG, "New PSK matches old");
    return true;
  }

  SavedNoisePsk new_saved_psk{psk};
  bool result = this->update_noise_psk_(new_saved_psk, LOG_STR("Noise PSK saved"), LOG_STR("Failed to save Noise PSK"),
                                        make_active);
#ifdef USE_PROVISIONING
  // The device now has a key; report provisioned so the provisioning window is
  // satisfied and the reboot timeout resumes normal operation.
  if (result && provisioning::global_provisioning_manager != nullptr) {
    provisioning::global_provisioning_manager->set_source_provisioned(this->provisioning_source_, true);
  }
#endif
  return result;
}
bool APIServer::clear_noise_psk(bool make_active) {
  SavedNoisePsk empty_psk{};
  bool result = this->update_noise_psk_(empty_psk, LOG_STR("Noise PSK cleared"), LOG_STR("Failed to clear Noise PSK"),
                                        make_active);
#ifdef USE_PROVISIONING
  // The key was cleared; report unprovisioned so a subsequent reboot reopens the
  // provisioning window.
  if (result && provisioning::global_provisioning_manager != nullptr) {
    provisioning::global_provisioning_manager->set_source_provisioned(this->provisioning_source_, false);
  }
#endif
  return result;
}
#endif  // USE_API_NOISE_PSK_FROM_YAML
#endif

#ifdef USE_HOMEASSISTANT_TIME
void APIServer::request_time() {
  for (auto &client : this->active_clients()) {
    if (!client->flags_.remove && client->is_authenticated()) {
      client->send_time_request();
      return;  // Only request from one client to avoid clock conflicts
    }
  }
}
#endif

bool APIServer::is_connected_with_state_subscription() const {
  for (uint8_t i = 0; i < this->api_connection_count_; i++) {
    if (this->clients_[i]->flags_.state_subscription) {
      return true;
    }
  }
  return false;
}

#ifdef USE_LOGGER
void APIServer::on_log(uint8_t level, const char * /*tag*/, const char *message, size_t message_len) {
  if (this->shutting_down_) {
    // Don't try to send logs during shutdown
    // as it could result in a recursion and
    // we would be filling a buffer we are trying to clear
    return;
  }
  for (auto &c : this->active_clients()) {
    if (this->log_target_ != nullptr && &*c != this->log_target_)
      continue;
    if (!c->flags_.remove && c->get_log_subscription_level() >= level)
      c->try_send_log_message(level, message, message_len);
  }
}
#endif

#ifdef USE_CAMERA
void APIServer::listen_camera() {
  camera::Camera *listed = camera::Camera::instance();
  if (listed != nullptr && !listed->is_internal() && !this->is_hidden(listed))
    camera::Camera::listen(this);
}

void APIServer::start_camera_stream() {
  camera::Camera *camera = this->source_camera();
  if (this->stream_camera_ != camera)
    this->stop_camera_stream();
  this->stream_camera_ = camera;
  if (camera != nullptr)
    camera->start_stream(camera::API_REQUESTER);
}

void APIServer::stop_camera_stream() {
  if (camera::Camera::present(this->stream_camera_))
    this->stream_camera_->stop_stream(camera::API_REQUESTER);
  this->stream_camera_ = nullptr;
}

void APIServer::on_camera_image(const std::shared_ptr<camera::CameraImage> &image) {
  for (auto &c : this->active_clients()) {
    if (!c->flags_.remove)
      c->set_camera_state(image);
  }
}
#endif

// Kept out of api_connection.cpp so GCC inlines its send path as before
void APIConnection::send_shutdown_disconnect_() {
#ifndef USE_DEEP_SLEEP
  // Queued states first: Home Assistant mishandles states after DisconnectRequest (#22610).
  // Not with deep sleep: its entities stay available, and the disconnect must not wait on a slow link
  this->flags_.state_subscription = false;
  this->active_iterator_ = ActiveIterator::NONE;
  // process_batch_ first flushes any overflow without blocking; stop once the queue stops shrinking
  for (size_t left = this->deferred_batch_.size(); left != 0;) {
    this->process_batch_();
    const size_t now_left = this->deferred_batch_.size();
    if (now_left >= left)
      break;
    left = now_left;
  }
#endif
  DisconnectRequest req;
  if (!this->send_message(req)) {
    // tx buffer full: first in the queue, so a slow link still delivers it before the teardown timeout.
    // Due at once: teardown does not advance the cached loop time the batch_delay gate reads
    this->schedule_message_front_(nullptr, DisconnectRequest::MESSAGE_TYPE, DisconnectRequest::ESTIMATED_SIZE);
    this->make_batch_due_now_();
  }
}

void APIServer::on_shutdown() {
  this->shutting_down_ = true;

  // Close the listening socket to prevent new connections
  this->socket_.close();
#ifdef USE_API_OUTGOING_CONNECTION
  this->outgoing_conn_.on_shutdown();
#endif

  // Change batch delay to 5ms for quick flushing during shutdown
  this->batch_delay_ = 5;

  for (auto &c : this->active_clients())
    c->send_shutdown_disconnect_();
}

void APIServer::relist_clients() {
  for (auto &c : this->active_clients()) {
    DisconnectRequest req;
    if (!c->send_message(req))
      c->schedule_message_front_(nullptr, DisconnectRequest::MESSAGE_TYPE, DisconnectRequest::ESTIMATED_SIZE);
  }
}

bool APIServer::teardown() {
  // If network is disconnected, no point trying to flush buffers
  if (!network::is_connected()) {
    return true;
  }
  this->loop();

  // Return true only when all clients have been torn down
  return this->api_connection_count_ == 0;
}

#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES
// Timeout for action calls - matches aioesphomeapi client timeout (default 30s)
// Can be overridden via USE_API_ACTION_CALL_TIMEOUT_MS define for testing
#ifndef USE_API_ACTION_CALL_TIMEOUT_MS
#define USE_API_ACTION_CALL_TIMEOUT_MS 30000  // NOLINT
#endif

uint32_t APIServer::register_active_action_call(uint32_t client_call_id, APIConnection *conn) {
  uint32_t action_call_id = this->next_action_call_id_++;
  // Handle wraparound (skip 0 as it means "no call")
  if (this->next_action_call_id_ == 0 || this->next_action_call_id_ >= 0x80000000) {
    this->next_action_call_id_ = 1;
  }
  this->active_action_calls_.push_back({action_call_id, client_call_id, conn});

  // Schedule automatic cleanup after timeout (client will have given up by then)
  // Uses numeric ID overload to avoid heap allocation from str_sprintf
  this->set_timeout(action_call_id, USE_API_ACTION_CALL_TIMEOUT_MS, [this, action_call_id]() {
    ESP_LOGD(TAG, "Action call %" PRIu32 " timed out", action_call_id);
    this->unregister_active_action_call(action_call_id);
  });

  return action_call_id;
}

void APIServer::unregister_active_action_call(uint32_t action_call_id) {
  // Cancel the timeout for this action call (uses numeric ID overload)
  this->cancel_timeout(action_call_id);

  // Swap-and-pop is more efficient than remove_if for unordered vectors
  for (size_t i = 0; i < this->active_action_calls_.size(); i++) {
    if (this->active_action_calls_[i].action_call_id == action_call_id) {
      std::swap(this->active_action_calls_[i], this->active_action_calls_.back());
      this->active_action_calls_.pop_back();
      return;
    }
  }
}

void APIServer::unregister_active_action_calls_for_connection(APIConnection *conn) {
  // Remove all active action calls for disconnected connection using swap-and-pop
  for (size_t i = 0; i < this->active_action_calls_.size();) {
    if (this->active_action_calls_[i].connection == conn) {
      // Cancel the timeout for this action call (uses numeric ID overload)
      this->cancel_timeout(this->active_action_calls_[i].action_call_id);

      std::swap(this->active_action_calls_[i], this->active_action_calls_.back());
      this->active_action_calls_.pop_back();
      // Don't increment i - need to check the swapped element
    } else {
      i++;
    }
  }
}

#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
void APIServer::send_action_response(uint32_t action_call_id, bool success, StringRef error_message,
                                     const uint8_t *response_data, size_t response_data_len) {
#else
void APIServer::send_action_response(uint32_t action_call_id, bool success, StringRef error_message) {
#endif
  for (auto &call : this->active_action_calls_) {
    if (call.action_call_id == action_call_id) {
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
      call.connection->send_execute_service_response(call.client_call_id, success, error_message, response_data,
                                                     response_data_len);
#else
      call.connection->send_execute_service_response(call.client_call_id, success, error_message);
#endif
      return;
    }
  }
  ESP_LOGW(TAG, "Cannot send response: no active call found for action_call_id %" PRIu32, action_call_id);
}
#endif  // USE_API_USER_DEFINED_ACTION_RESPONSES

}  // namespace esphome::api

#ifdef USE_API_USER_DEFINED_ACTIONS
namespace esphome {

bool ComponentIterator::service_step(ComponentIterator *iterator) {
  return iterator->process_platform_item_(api::global_user_services.services(), &ComponentIterator::on_service);
}

}
#endif
#endif
