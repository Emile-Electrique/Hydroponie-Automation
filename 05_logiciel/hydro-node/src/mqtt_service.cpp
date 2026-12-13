#include "mqtt_service.h"

#include <MQTT.h>
#include <WiFi.h>
#include <esp_random.h>
#include <esp_timer.h>

#include <atomic>
#include <cstring>
#include <new>

#include "app_config.h"
#include "config_store.h"
#include "hardware_profile.h"
#include "hc_engine.h"
#include "hc_live.h"
#include "hc_outputs.h"
#include "node_identity.h"
#include "shared_state.h"
#include "time_service.h"

namespace mqtt {
namespace {

const int kReadBuf = hc::kCollectorStatusMaxJson + 256;  // only the collector heartbeat is received
const int kWriteBuf = hc::kMaxRecordJson + 256;
const size_t kScratch = hc::kMaxRecordJson + 1;
const uint32_t kBackoffMinMs = 1000;
const uint32_t kBackoffMaxMs = 60000;
const uint32_t kStableConnectionMs = 60000;
const int kCommandTimeoutMs = 5000;
const int kTcpTimeoutS = 3;
const int kRawQueueDepth = 4;

struct LiveEvent {
  hc::EngineEvent e;
  hc::RecordTime t;
  uint32_t config_revision;
};

enum RawKind : uint8_t {
  kRawConfigChanged = 1,
  kRawOta = 2,
};

struct RawRecord {
  uint8_t kind;
  uint8_t object;
  uint16_t object_revision;
  uint16_t previous_revision;
  char request_id[hc::kRequestIdMax];
  char source[16];
  char *effective;  // heap, freed by whoever drops or publishes the record
  size_t effective_len;
  hc::OtaInfo ota;  // detail points to a string literal
  hc::RecordTime t;
  uint32_t config_revision;
};

struct SampleSlot {
  bool pending;
  uint64_t created_ms;
  hc::SampleV1 s;
  hc::SampleContextV1 ctx;
  hc::SampleLiveExtras extras;
  hc::InventoryState inventory;
};

WiFiClient g_net;
// Everything below is allocated only when PC logging is first enabled.
MQTTClient *g_client_ptr = NULL;
#define g_client (*g_client_ptr)
TaskHandle_t g_task = NULL;
SemaphoreHandle_t g_slot_mutex = NULL;
SampleSlot *g_slot = NULL;
SampleSlot *g_slot_local = NULL;  // the MQTT task's private copy of the mailbox
QueueHandle_t g_event_queue = NULL;
QueueHandle_t g_raw_queue = NULL;
char *g_scratch = NULL;
hc::ConfigBundle *g_cfg = NULL;

char g_topic_records[96];
char g_topic_availability[96];
char g_topic_meta[96];
char g_topic_health[96];
char g_will[200];
char g_user[33];
char g_pass[65];

std::atomic<bool> g_started(false);
std::atomic<bool> g_reconfigure(false);
std::atomic<bool> g_quiesce_req(false);
std::atomic<bool> g_quiesced(false);
std::atomic<bool> g_accepting(false);  // logging enabled and connected

portMUX_TYPE g_boot_mux = portMUX_INITIALIZER_UNLOCKED;
hc::BootInfo g_boot;
bool g_boot_set = false;

// MQTT task only.
bool g_connected = false;
uint32_t g_backoff_ms = kBackoffMinMs;
uint64_t g_next_attempt_us = 0;
uint64_t g_connected_since_us = 0;
uint64_t g_last_health_us = 0;
uint64_t g_last_status_check_us = 0;
uint32_t g_status_signature = 0;
bool g_status_changed = false;
uint64_t g_seq = 0;
hc::CollectorTracker g_collector;

std::atomic<uint32_t> g_published(0), g_discarded(0), g_events_published(0), g_events_discarded(0);
uint32_t g_publish_failures = 0, g_disconnects = 0, g_rejected = 0;

inline uint64_t monoUs() { return (uint64_t)esp_timer_get_time(); }

void publishNetState(uint8_t broker) {
  const uint64_t now_ms = monoUs() / 1000ull;
  const bool logging = g_cfg != NULL && g_cfg->network.pc_logging_enabled != 0;
  if (!g_state.lock(20)) return;
  NetSnap &n = g_state.mut().net;
  n.mqtt_task_running = g_started.load();
  n.broker = broker;
  n.collector = g_collector.state(logging, g_connected, now_ms);
  n.collector_age_ms = g_connected ? g_collector.ageMs(now_ms) : hc::kUnsetU32;
  hc::copyString(n.collector_id, sizeof(n.collector_id), g_connected ? g_collector.collectorId() : "");
  n.broker_since_us = broker == kBrokerConnected ? g_connected_since_us : 0;
  n.records_published = g_published.load();
  n.records_discarded = g_discarded.load();
  n.events_published = g_events_published.load();
  n.events_discarded = g_events_discarded.load();
  n.publish_failures = g_publish_failures;
  n.broker_disconnects = g_disconnects;
  n.collector_rejected = g_rejected;
  n.last_mqtt_error = g_client_ptr != NULL ? (int32_t)g_client.lastError() : 0;
  g_state.unlock();
}

void messageCallback(MQTTClient *, char topic[], char bytes[], int length) {
  // Runs inside g_client.loop() in this task.
  if (length <= 0 || strcmp(topic, hc::kCollectorStatusTopic) != 0) return;
  hc::CollectorStatusMsg msg;
  if (hc::parseCollectorStatus(bytes, (size_t)length, &msg) == hc::kCollectorParseOk) {
    g_collector.onHeartbeat(msg, monoUs() / 1000ull);
  } else {
    ++g_rejected;
  }
}

// Nothing created before a connection change is ever published afterwards.
void clearPending() {
  if (g_slot != NULL && xSemaphoreTake(g_slot_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    if (g_slot->pending) ++g_discarded;
    g_slot->pending = false;
    xSemaphoreGive(g_slot_mutex);
  }
  LiveEvent ev;
  while (g_event_queue != NULL && xQueueReceive(g_event_queue, &ev, 0) == pdTRUE) ++g_events_discarded;
  RawRecord raw;
  while (g_raw_queue != NULL && xQueueReceive(g_raw_queue, &raw, 0) == pdTRUE) {
    free(raw.effective);
    ++g_events_discarded;
  }
}

void loadConfig() {
  g_config.get(g_cfg);
  hc::SecretConfig s;
  g_config.getSecrets(&s);
  hc::copyString(g_user, sizeof(g_user), s.mqtt_user);
  hc::copyString(g_pass, sizeof(g_pass), s.mqtt_password);
  memset(&s, 0, sizeof(s));
}

void applyBackoff() {
  uint32_t next = g_backoff_ms * 2u;
  if (next > kBackoffMaxMs) next = kBackoffMaxMs;
  g_backoff_ms = next;
  // +/-25 % jitter so many nodes never retry in lockstep.
  const uint32_t span = g_backoff_ms / 4u;
  const uint32_t jitter = span > 0 ? esp_random() % (2u * span) : 0u;
  g_next_attempt_us = monoUs() + (uint64_t)(g_backoff_ms - span + jitter) * 1000ull;
}

void disconnect(const char *why) {
  g_accepting.store(false);
  if (g_connected) {
    ++g_disconnects;
    log_w("mqtt: disconnected (%s), lastError=%d", why, (int)g_client.lastError());
  }
  g_connected = false;
  g_client.disconnect();
  g_collector.reset();
  clearPending();
}

bool publishAvailability(const char *state) {
  hc::RecordOrigin origin;
  identityOrigin(g_identity, &origin);
  const size_t n =
      hc::liveAvailabilityToJson(origin, state, (uint32_t)(monoUs() / 1000000ull), g_scratch, kScratch);
  return n > 0 && g_client.publish(g_topic_availability, g_scratch, (int)n, true, 1);
}

bool publishMeta() {
  hc::RecordOrigin origin;
  identityOrigin(g_identity, &origin);
  hc::BootInfo boot;
  portENTER_CRITICAL(&g_boot_mux);
  const bool have_boot = g_boot_set;
  boot = g_boot;
  portEXIT_CRITICAL(&g_boot_mux);
  char hostname[32] = "";
  if (g_state.lock(20)) {
    hc::copyString(hostname, sizeof(hostname), g_state.mut().net.hostname);
    g_state.unlock();
  }
  const String ip = WiFi.localIP().toString();
  hc::LiveMetaInfo m;
  memset(&m, 0, sizeof(m));
  m.origin = &origin;
  m.cfg = g_cfg;
  m.boot = have_boot ? &boot : NULL;
  m.output_gpios = hw::kOutputPins;
  m.hostname = hostname[0] ? hostname : g_cfg->network.hostname;
  m.ip = ip.c_str();
  char shown[hc::kMachineNameMax + 8];
  hc::machineDisplayName(g_cfg->network, g_identity.mac_hex, shown, sizeof(shown));
  m.machine_name = shown;
  m.location = g_cfg->network.location;
  m.hardware_profile = app::kHardwareProfile;
  m.partition_layout = app::kPartitionLayout;
  m.topic_records = g_topic_records;
  m.topic_availability = g_topic_availability;
  m.topic_meta = g_topic_meta;
  m.topic_health = g_topic_health;
  m.uptime_s = (uint32_t)(monoUs() / 1000000ull);
  const size_t n = hc::liveMetaToJson(m, g_scratch, kScratch);
  return n > 0 && g_client.publish(g_topic_meta, g_scratch, (int)n, true, 1);
}

bool publishHealth() {
  hc::EngineStatus st;
  hc::LiveHealthInfo h;
  memset(&h, 0, sizeof(h));
  uint8_t wifi = 0, ota = 0;
  if (!g_state.lock(50)) return false;
  {
    const SharedState &s = g_state.mut();
    st = s.ctl.st;
    // The measured values of the newest PHEC frame (pH milli-pH, EC whole
    // uS/cm), with that frame's receipt time.
    const PhecSnap &p = s.phec;
    h.ph.quality = p.quality[hc::kPhecPh];
    h.ph.control = p.value[hc::kPhecPh];
    h.ph.mono_us = p.rx_mono_us;
    h.ec.quality = p.quality[hc::kPhecEc];
    h.ec.control = hc::ecCentiToUscm(p.value[hc::kPhecEc]);
    h.ec.mono_us = p.rx_mono_us;
    h.control_storage_available = s.ctl.ledger_available;
    wifi = s.net.wifi;
    h.rssi_dbm = s.net.rssi;
    h.clock = s.time.quality;
    ota = s.sys.ota;
    h.heap_free = s.sys.heap_free;
    h.heap_min = s.sys.heap_min;
    h.heap_largest_block = s.sys.heap_largest;
    h.output_owner = s.act.owner;
    h.schedules_suspended = s.act.schedules_suspended;
  }
  g_state.unlock();
  const uint64_t now = monoUs();
  hc::RecordOrigin origin;
  identityOrigin(g_identity, &origin);
  h.origin = &origin;
  h.st = &st;
  h.now_us = now;
  h.wifi = wifiStateName(wifi);
  h.broker = brokerStateName(kBrokerConnected);
  h.ota = otaStateName(ota);
  h.collector = g_collector.state(true, g_connected, now / 1000ull);
  h.records_published = g_published.load();
  h.records_discarded = g_discarded.load();
  h.events_published = g_events_published.load();
  h.events_discarded = g_events_discarded.load();
  h.publish_failures = g_publish_failures;
  h.broker_disconnects = g_disconnects;
  h.collector_heartbeat_age_ms = g_collector.ageMs(now / 1000ull);
  h.max_input_age_ms = g_cfg->sensor.freshness_ms;
  const size_t n = hc::liveHealthToJson(h, g_scratch, kScratch);
  return n > 0 && g_client.publish(g_topic_health, g_scratch, (int)n, false, 0);
}

// State worth an early health message. Inhibitions and countdowns are left out:
// they change every decision cycle.
bool statusSignature(uint32_t *out) {
  if (!g_state.lock(20)) return false;
  const SharedState &s = g_state.mut();
  const uint32_t parts[] = {s.ctl.st.mode,         s.ctl.st.phase,       s.ctl.st.action_state,
                            s.ctl.st.hold_reason,  s.ctl.st.alarms,      s.ctl.st.batch_active ? 1u : 0u,
                            s.ctl.st.uncertain_actions, s.ctl.ledger_available ? 1u : 0u, s.sys.ota,
                            s.time.quality,        s.net.wifi,           s.act.owner,
                            s.act.schedules_suspended ? 1u : 0u,         s.net.collector};
  g_state.unlock();
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); ++i) {
    h ^= parts[i];
    h *= 16777619u;
  }
  *out = h;
  return true;
}

bool connectOnce() {
  publishNetState(kBrokerConnecting);
  g_net.setTimeout(kTcpTimeoutS);
  IPAddress literal;
  if (literal.fromString(g_cfg->network.mqtt_host)) {
    g_client.setHost(literal, (int)g_cfg->network.mqtt_port);
  } else {
    g_client.setHost(g_cfg->network.mqtt_host, (int)g_cfg->network.mqtt_port);
  }
  // Clean, non-persistent session: the broker keeps nothing for this node.
  g_client.setOptions((int)g_cfg->network.mqtt_keepalive_s, true, kCommandTimeoutMs);
  g_client.dropOverflow(true);
  {
    hc::RecordOrigin origin;
    identityOrigin(g_identity, &origin);
    if (hc::liveLastWillToJson(origin, g_will, sizeof(g_will)) == 0) g_will[0] = '\0';
  }
  g_client.setWill(g_topic_availability, g_will, true, 1);  // before connect()
  if (!g_client.connect(g_identity.node_id, g_user[0] ? g_user : NULL, g_pass[0] ? g_pass : NULL)) return false;
  if (!g_client.subscribe(hc::kCollectorStatusTopic, 0)) {
    g_client.disconnect();
    return false;
  }
  g_connected = true;
  g_connected_since_us = monoUs();
  g_collector.reset();
  clearPending();
  publishAvailability("online");
  publishMeta();
  g_last_health_us = 0;
  g_accepting.store(true);
  return true;
}

bool publishRecord(size_t n, bool is_event) {
  if (n == 0) {
    if (is_event) {
      ++g_events_discarded;
    } else {
      ++g_discarded;
    }
    return true;
  }
  if (g_client.publish(g_topic_records, g_scratch, (int)n, false, 0)) {
    if (is_event) {
      ++g_events_published;
    } else {
      ++g_published;
    }
    return true;
  }
  ++g_publish_failures;
  if (is_event) {
    ++g_events_discarded;
  } else {
    ++g_discarded;
  }
  disconnect("publish failed");
  applyBackoff();
  return false;
}

void serviceSample() {
  SampleSlot &local = *g_slot_local;
  if (xSemaphoreTake(g_slot_mutex, pdMS_TO_TICKS(20)) != pdTRUE) return;
  const bool pending = g_slot->pending;
  if (pending) {
    local = *g_slot;
    g_slot->pending = false;
  }
  xSemaphoreGive(g_slot_mutex);
  if (!pending) return;
  if (!hc::livePublishFresh(local.created_ms, monoUs() / 1000ull, app::kSampleMaxPublishDelayMs)) {
    ++g_discarded;  // too old to be published as current
    return;
  }
  if (local.extras.inventory != NULL) local.extras.inventory = &local.inventory;
  local.s.record_seq = ++g_seq;
  hc::RecordOrigin origin;
  identityOrigin(g_identity, &origin);
  publishRecord(hc::sampleToJson(local.s, &local.ctx, origin, &local.extras, g_scratch, kScratch), false);
}

void serviceEvents() {
  hc::RecordOrigin origin;
  identityOrigin(g_identity, &origin);
  char source[64];
  g_time.source(source, sizeof(source));
  static LiveEvent ev;
  for (int i = 0; i < 4 && g_connected && xQueueReceive(g_event_queue, &ev, 0) == pdTRUE; ++i) {
    const size_t n = hc::engineEventToJson(ev.e, ++g_seq, ev.t, origin, ev.config_revision, source, g_scratch, kScratch);
    publishRecord(n, true);
  }
  RawRecord raw;
  for (int i = 0; i < 2 && g_connected && xQueueReceive(g_raw_queue, &raw, 0) == pdTRUE; ++i) {
    size_t n = 0;
    if (raw.kind == kRawConfigChanged) {
      n = hc::configChangedToJson(raw.object, raw.object_revision, raw.previous_revision, raw.request_id, raw.source,
                                  raw.effective, raw.effective_len, ++g_seq, raw.t, origin, raw.config_revision,
                                  g_scratch, kScratch);
    } else if (raw.kind == kRawOta) {
      n = hc::otaEventToJson(raw.ota, ++g_seq, raw.t, origin, raw.config_revision, g_scratch, kScratch);
    }
    free(raw.effective);
    publishRecord(n, true);
    // A renamed machine (or a new hostname) is announced at once in the
    // retained /meta, not only at the next connection.
    if (raw.kind == kRawConfigChanged && raw.object == hc::kObjNetwork && g_connected) {
      loadConfig();
      publishMeta();
    }
  }
}

void run(void *) {
  g_client.begin(g_net);
  g_client.onMessageAdvanced(&messageCallback);
  for (;;) {
    const uint64_t now = monoUs();
    if (g_reconfigure.exchange(false)) {
      loadConfig();
      if (g_connected) {
        disconnect("configuration changed");
        g_backoff_ms = kBackoffMinMs;
        g_next_attempt_us = 0;
      }
    }
    if (g_quiesce_req.load()) {
      if (!g_quiesced.load()) {
        if (g_connected) publishAvailability("updating");
        g_accepting.store(false);
        clearPending();
        g_quiesced.store(true);
      }
      publishNetState(kBrokerQuiesced);
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    if (g_quiesced.exchange(false) && g_connected) {
      // Maintenance over: current records are accepted again from now on.
      publishAvailability("online");
      g_accepting.store(true);
    }

    if (!g_cfg->network.pc_logging_enabled) {
      if (g_connected) {
        publishAvailability("offline");
        disconnect("pc logging disabled");
      }
      publishNetState(kBrokerLoggingDisabled);
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (g_cfg->network.mqtt_host[0] == '\0') {
      if (g_connected) disconnect("host cleared");
      publishNetState(kBrokerUnconfigured);
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (WiFi.status() != WL_CONNECTED) {
      if (g_connected) disconnect("wifi down");
      publishNetState(kBrokerWaitingNetwork);
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (!g_connected) {
      if (now < g_next_attempt_us) {
        publishNetState(kBrokerDisconnected);
        vTaskDelay(pdMS_TO_TICKS(200));
        continue;
      }
      if (!connectOnce()) {
        applyBackoff();
        publishNetState(kBrokerDisconnected);
        vTaskDelay(pdMS_TO_TICKS(50));
        continue;
      }
    }
    if (!g_client.loop() || !g_client.connected()) {
      disconnect("connection lost");
      applyBackoff();
      continue;
    }
    if (g_connected_since_us != 0 && now - g_connected_since_us > (uint64_t)kStableConnectionMs * 1000ull) {
      g_backoff_ms = kBackoffMinMs;  // only once the connection has proved stable
    }
    serviceSample();
    if (g_connected) serviceEvents();
    if (g_connected && now - g_last_status_check_us >= 1000000ull) {
      g_last_status_check_us = now;
      uint32_t signature = 0;
      if (statusSignature(&signature) && signature != g_status_signature) {
        g_status_signature = signature;
        g_status_changed = true;
      }
    }
    const bool heartbeat_due =
        g_last_health_us == 0 || now - g_last_health_us >= (uint64_t)g_cfg->network.heartbeat_ms * 1000ull;
    const bool change_due = g_status_changed && now - g_last_health_us >= (uint64_t)app::kHealthMinGapMs * 1000ull;
    if (g_connected && (heartbeat_due || change_due)) {
      g_last_health_us = now;
      g_status_changed = false;
      publishHealth();
    }
    publishNetState(g_connected ? kBrokerConnected : kBrokerDisconnected);
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50));  // woken early when a record is offered
  }
}

void publishDisabledState() {
  if (!g_state.lock(20)) return;
  NetSnap &n = g_state.mut().net;
  n.mqtt_task_running = false;
  n.broker = kBrokerLoggingDisabled;
  n.collector = hc::kCollectorLoggingDisabled;
  n.collector_age_ms = hc::kUnsetU32;
  g_state.unlock();
}

bool ensureStarted() {
  if (g_started.load()) return true;
  hc::ConfigBundle *probe = new (std::nothrow) hc::ConfigBundle();
  if (probe == NULL) return false;
  g_config.get(probe);
  if (!probe->network.pc_logging_enabled) {
    delete probe;
    publishDisabledState();
    return true;  // nothing allocated while PC logging stays disabled
  }
  g_cfg = probe;
  g_client_ptr = new (std::nothrow) MQTTClient(kReadBuf, kWriteBuf);
  g_scratch = static_cast<char *>(malloc(kScratch));
  g_slot = new (std::nothrow) SampleSlot();
  g_slot_local = new (std::nothrow) SampleSlot();
  g_slot_mutex = xSemaphoreCreateMutex();
  g_event_queue = xQueueCreate(app::kLiveEventQueueDepth, sizeof(LiveEvent));
  g_raw_queue = xQueueCreate(kRawQueueDepth, sizeof(RawRecord));
  if (g_client_ptr == NULL || g_scratch == NULL || g_slot == NULL || g_slot_local == NULL || g_slot_mutex == NULL ||
      g_event_queue == NULL ||
      g_raw_queue == NULL) {
    log_e("mqtt: not enough memory for PC logging");
    return false;
  }
  memset(g_slot, 0, sizeof(SampleSlot));
  loadConfig();
  // Core 0 with the network stack, below the web server.
  if (xTaskCreatePinnedToCore(&run, "mqtt", app::kMqttStack, NULL, app::kMqttPrio, &g_task, 0) != pdPASS) return false;
  g_started.store(true);
  return true;
}

}  // namespace

bool begin() {
  identityTopic(g_identity, "records", g_topic_records, sizeof(g_topic_records));
  identityTopic(g_identity, "availability", g_topic_availability, sizeof(g_topic_availability));
  identityTopic(g_identity, "meta", g_topic_meta, sizeof(g_topic_meta));
  identityTopic(g_identity, "health", g_topic_health, sizeof(g_topic_health));
  return ensureStarted();
}

void reconfigure() {
  if (g_started.load()) {
    g_reconfigure.store(true);
  } else {
    ensureStarted();
  }
}

bool quiesce(uint32_t timeout_ms) {
  if (!g_started.load()) return true;
  g_quiesce_req.store(true);
  const uint64_t until = monoUs() + (uint64_t)timeout_ms * 1000ull;
  while (!g_quiesced.load() && monoUs() < until) vTaskDelay(pdMS_TO_TICKS(20));
  return g_quiesced.load();
}

void resume() { g_quiesce_req.store(false); }

bool acceptingRecords() { return g_accepting.load(); }

void offerSample(const hc::SampleV1 &s, const hc::SampleContextV1 &ctx, const hc::SampleLiveExtras &extras,
                 uint64_t created_ms) {
  if (!g_accepting.load() || g_slot == NULL) return;
  if (xSemaphoreTake(g_slot_mutex, pdMS_TO_TICKS(10)) != pdTRUE) {
    ++g_discarded;
    return;
  }
  if (g_slot->pending) ++g_discarded;  // superseded before it could be published
  g_slot->s = s;
  g_slot->ctx = ctx;
  g_slot->extras = extras;
  if (extras.inventory != NULL) {
    g_slot->inventory = *extras.inventory;
    g_slot->extras.inventory = &g_slot->inventory;
  }
  g_slot->created_ms = created_ms;
  g_slot->pending = true;
  xSemaphoreGive(g_slot_mutex);
  if (g_task != NULL) xTaskNotifyGive(g_task);
}

void offerEngineEvent(const hc::EngineEvent &e, const hc::RecordTime &t, uint32_t config_revision) {
  if (!g_accepting.load() || g_event_queue == NULL) return;
  static LiveEvent ev;  // control task only
  ev.e = e;
  ev.t = t;
  ev.config_revision = config_revision;
  if (xQueueSend(g_event_queue, &ev, 0) != pdTRUE) {
    ++g_events_discarded;
    return;
  }
  if (g_task != NULL) xTaskNotifyGive(g_task);
}

void offerConfigChanged(uint8_t object, uint16_t object_revision, uint16_t previous_revision, const char *request_id,
                        const char *source, char *effective_json, size_t effective_len, const hc::RecordTime &t,
                        uint32_t config_revision) {
  if (!g_accepting.load() || g_raw_queue == NULL) {
    free(effective_json);
    return;
  }
  RawRecord r;
  memset(&r, 0, sizeof(r));
  r.kind = kRawConfigChanged;
  r.object = object;
  r.object_revision = object_revision;
  r.previous_revision = previous_revision;
  hc::copyString(r.request_id, sizeof(r.request_id), request_id != NULL ? request_id : "");
  hc::copyString(r.source, sizeof(r.source), source != NULL ? source : "");
  r.effective = effective_json;
  r.effective_len = effective_len;
  r.t = t;
  r.config_revision = config_revision;
  if (xQueueSend(g_raw_queue, &r, 0) != pdTRUE) {
    free(effective_json);
    ++g_events_discarded;
    return;
  }
  if (g_task != NULL) xTaskNotifyGive(g_task);
}

void offerOta(const hc::OtaInfo &o, const hc::RecordTime &t, uint32_t config_revision) {
  if (!g_accepting.load() || g_raw_queue == NULL) return;
  RawRecord r;
  memset(&r, 0, sizeof(r));
  r.kind = kRawOta;
  r.ota = o;
  r.t = t;
  r.config_revision = config_revision;
  if (xQueueSend(g_raw_queue, &r, 0) != pdTRUE) ++g_events_discarded;
}

void setBootInfo(const hc::BootInfo &b) {
  portENTER_CRITICAL(&g_boot_mux);
  g_boot = b;
  g_boot_set = true;
  portEXIT_CRITICAL(&g_boot_mux);
}

TaskHandle_t taskHandle() { return g_task; }

}  // namespace mqtt
