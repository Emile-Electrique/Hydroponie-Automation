#include "web_service.h"

#include <ArduinoJson.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <new>
#include <vector>

#include "actuator_service.h"
#include "app_config.h"
#include "auth_service.h"
#include "config_store.h"
#include "control_service.h"
#include "generated/web_assets.h"
#include "hardware_profile.h"
#include "hc_inventory.h"
#include "hc_json_writer.h"
#include "hc_outputs.h"
#include "hc_records.h"
#include "hc_requests.h"
#include "maintenance_service.h"
#include "node_identity.h"
#include "periph_service.h"
#include "phec_service.h"
#include "shared_state.h"
#include "time_service.h"
#include "web_json.h"

namespace web {
namespace {

AsyncWebServer g_server(app::kHttpPort);
AsyncWebSocket g_ws("/ws");
std::atomic<uint32_t> g_clients(0);
std::atomic<bool> g_push_now(false);
std::atomic<uint32_t> g_generated_seq(0);
// Effective live-publication cadence, refreshed whenever the render context
// adopts a new configuration revision. Read by the push loop, written under
// the render lock.
std::atomic<uint32_t> g_live_period_ms(app::kLivePeriodDefaultMs);
uint64_t g_last_push_us = 0;
uint64_t g_last_cleanup_us = 0;
uint64_t g_last_heartbeat_us = 0;

// One render context shared by HTTP handlers (AsyncTCP task) and WebSocket
// pushes (loop task), allocated in begin() and used only under g_render_mutex.
SemaphoreHandle_t g_render_mutex = NULL;
char *g_render_buf = NULL;
SharedState *g_render_state = NULL;
hc::ConfigBundle *g_render_cfg = NULL;
uint32_t g_render_cfg_rev = 0xFFFFFFFFu;

inline uint64_t monoUs() { return (uint64_t)esp_timer_get_time(); }

struct RenderLock {
  bool held;
  explicit RenderLock(uint32_t wait_ms)
      : held(g_render_mutex != NULL && xSemaphoreTake(g_render_mutex, pdMS_TO_TICKS(wait_ms)) == pdTRUE) {}
  ~RenderLock() {
    if (held) xSemaphoreGive(g_render_mutex);
  }
};

void refreshConfigLocked() {
  const uint32_t rev = g_config.revision();
  if (rev != g_render_cfg_rev) {
    g_config.get(g_render_cfg);
    g_render_cfg_rev = rev;
    g_live_period_ms.store(app::livePeriodMs(g_render_cfg->timing.live_period_ms));
  }
}

// ---------------------------------------------------------------------------
//  Responses
// ---------------------------------------------------------------------------
// Every JSON reply is copied into a stream buffer of its own and held until it
// is sent, and lwIP (up to ~5.7 KB per connection) and the Wi-Fi driver take
// further copies on the way out -- after this check, so the reserve has to
// cover them. On hardware (2026-11-17) one page reconnecting drove the free
// heap from about 56 KB to 16.8 KB, and six parallel readers to 4.7 KB with a
// 24 KB reserve. A large document that would leave less than this reserve is
// refused with a small 503 the page retries; acknowledgements and errors (under
// 1 KB) always go out, so an operation that ran is never reported as refused.
constexpr size_t kHttpHeapReserveBytes = 40u * 1024u;
constexpr size_t kGuardedReplyBytes = 1024u;
// Page files stream from flash, but their sends still take lwIP and Wi-Fi
// buffers; below this the request is refused rather than risk the heap.
constexpr size_t kAssetHeapFloorBytes = 16u * 1024u;

bool heapAllows(size_t len) {
  return heap_caps_get_free_size(MALLOC_CAP_8BIT) >= len + kHttpHeapReserveBytes &&
         heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) >= len + 4096u;
}

void sendJson(AsyncWebServerRequest *r, int code, const char *json, size_t len) {
  if (len > kGuardedReplyBytes && !heapAllows(len)) {
    AsyncWebServerResponse *busy =
        r->beginResponse(503, "application/json; charset=utf-8", "{\"ok\":false,\"code\":\"low_memory\"}");
    busy->addHeader("Cache-Control", "no-store");
    busy->addHeader("Retry-After", "1");
    r->send(busy);
    return;
  }
  AsyncResponseStream *res = r->beginResponseStream("application/json; charset=utf-8");
  res->setCode(code);
  res->addHeader("Cache-Control", "no-store");
  res->addHeader("X-Content-Type-Options", "nosniff");
  res->write((const uint8_t *)json, len);
  r->send(res);
}

void sendJson(AsyncWebServerRequest *r, int code, const char *json) { sendJson(r, code, json, strlen(json)); }

// A Host header that names something other than this node: not an address,
// and not its mDNS name (*.local). Connectivity checks always use such names.
bool hostIsAName(const String &host) {
  String h = host;
  const int colon = h.indexOf(':');
  if (colon >= 0) h = h.substring(0, colon);
  h.toLowerCase();
  if (h.length() == 0 || h.endsWith(".local")) return false;
  for (size_t i = 0; i < h.length(); ++i) {
    const char c = h[i];
    if (c >= 'a' && c <= 'z') return true;
  }
  return false;
}

void sendAccepted(AsyncWebServerRequest *r, const char *code, const char *request_id) {
  char buf[320];
  hc::JsonWriter w(buf, sizeof(buf));
  w.beginObject();
  w.kvBool("ok", true);
  w.kvStr("status", "accepted");
  w.kvStr("code", code);
  w.kvStrOrNull("request_id", request_id);
  w.endObject();
  if (w.ok()) sendJson(r, 200, buf, w.length());
  else sendJson(r, 200, "{\"ok\":true,\"status\":\"accepted\"}");
}

void sendError(AsyncWebServerRequest *r, int code, const char *err, const char *message) {
  char buf[384];
  hc::JsonWriter w(buf, sizeof(buf));
  w.beginObject();
  w.kvBool("ok", false);
  w.kvStr("status", "rejected");
  w.kvStr("code", err);
  w.kvStrOrNull("message", message);
  w.endObject();
  if (w.ok()) {
    sendJson(r, code, buf, w.length());
  } else {
    sendJson(r, code, "{\"ok\":false,\"status\":\"rejected\"}");
  }
}

void sendPending(AsyncWebServerRequest *r, const char *request_id) {
  char buf[160];
  hc::JsonWriter w(buf, sizeof(buf));
  w.beginObject();
  w.kvBool("ok", false);
  w.kvStr("status", "pending");
  w.kvStr("request_id", request_id);
  w.endObject();
  sendJson(r, 202, buf, w.length());
}

// ---------------------------------------------------------------------------
//  Request bodies, sessions, same-origin writes
// ---------------------------------------------------------------------------
struct Body {
  size_t len;
  size_t cap;
  bool too_large;
  char data[1];
};

void collectBody(AsyncWebServerRequest *r, uint8_t *data, size_t len, size_t index, size_t total) {
  if (index == 0) {
    if (r->_tempObject != NULL) {
      free(r->_tempObject);
      r->_tempObject = NULL;
    }
    const bool too_large = total > app::kMaxRequestBody;
    Body *b = (Body *)malloc(sizeof(Body) + (too_large ? 0 : total));
    if (b == NULL) return;
    b->len = 0;
    b->cap = too_large ? 0 : total;
    b->too_large = too_large;
    b->data[0] = '\0';
    r->_tempObject = b;
  }
  Body *b = (Body *)r->_tempObject;
  if (b == NULL || b->too_large) return;
  if (index + len > b->cap) {
    b->too_large = true;
    return;
  }
  memcpy(b->data + index, data, len);
  b->len = index + len;
  b->data[b->len] = '\0';
}

bool tokenFrom(AsyncWebServerRequest *r, char *out, size_t cap) {
  if (!r->hasHeader("Cookie")) return false;
  const String &cookie = r->header("Cookie");
  int at = cookie.indexOf("hydro_session=");
  if (at < 0) return false;
  at += 14;
  const int end = cookie.indexOf(';', at);
  String v = end < 0 ? cookie.substring(at) : cookie.substring(at, end);
  v.trim();
  if (v.length() != auth::kTokenChars) return false;
  hc::copyString(out, cap, v.c_str());
  return true;
}

bool authed(AsyncWebServerRequest *r) {
  char token[auth::kTokenChars + 1];
  return tokenFrom(r, token, sizeof(token)) && auth::valid(token);
}

// The single gate for every route that used to require an operator session.
// While app::kWebAuthEnabled is false the local web authentication is off by
// build configuration (see app_config.h): the route is open. Nothing else is
// relaxed -- same-origin, request/boot ids, revisions, generations, validation
// and the control interlocks are checked identically in both modes.
bool sessionSatisfied(AsyncWebServerRequest *r) { return !app::kWebAuthEnabled || authed(r); }

// A custom header forces a CORS preflight that this server never grants, so
// another site cannot submit it; a present Origin must match the Host.
bool sameOriginWrite(AsyncWebServerRequest *r) {
  if (!r->hasHeader("X-Hydro-Request") || r->header("X-Hydro-Request") != "1") return false;
  if (r->hasHeader("Origin")) {
    if (!r->hasHeader("Host")) return false;
    if (r->header("Origin") != String("http://") + r->header("Host")) return false;
  }
  return true;
}

using PostHandler = void (*)(AsyncWebServerRequest *, const char *, size_t);

void onPost(const char *uri, PostHandler fn, bool need_session) {
  g_server.on(
      uri, HTTP_POST,
      [fn, need_session](AsyncWebServerRequest *r) {
        if (!sameOriginWrite(r)) {
          return sendError(r, 403, "cross_site_request_refused", "missing X-Hydro-Request header or foreign Origin");
        }
        const Body *b = (const Body *)r->_tempObject;
        if (b != NULL && b->too_large) return sendError(r, 413, "body_too_large", "request bodies are limited to 4096 bytes");
        if (need_session && !sessionSatisfied(r)) {
          return sendError(r, 401, "authentication_required", "log in as the local operator");
        }
        fn(r, b != NULL ? b->data : "", b != NULL ? b->len : 0);
      },
      nullptr, &collectBody);
}

// ---------------------------------------------------------------------------
//  Idempotent operator requests
// ---------------------------------------------------------------------------
bool parseEnvelope(AsyncWebServerRequest *r, const char *body, size_t len, JsonDocument &doc, char *request_id,
                   uint64_t *hash) {
  if (len == 0) {
    sendError(r, 400, "body_required", NULL);
    return false;
  }
  if (deserializeJson(doc, body, len) || !doc.is<JsonObject>()) {
    sendError(r, 400, "invalid_json", NULL);
    return false;
  }
  const char *id = doc["request_id"] | "";
  if (!hc::RequestCache::validId(id)) {
    sendError(r, 400, "invalid_request_id", "request_id: 8-39 letters, digits, '.', '_' or '-'");
    return false;
  }
  const char *boot = doc["target_boot_id"] | "";
  if (strcmp(boot, g_identity.boot_id_hex) != 0) {
    sendError(r, 409, "stale_boot", "the node restarted since this page was loaded; review the state and retry");
    return false;
  }
  hc::copyString(request_id, hc::kRequestIdMax, id);
  *hash = hc::fnv1a64((const uint8_t *)body, len);
  return true;
}

// true: execute now. false: a response (stored result, pending, conflict) was sent.
bool admit(AsyncWebServerRequest *r, const char *request_id, uint64_t hash) {
  static hc::RequestRecord rec;
  switch (control::beginRequest(request_id, hash, &rec)) {
  case hc::kReqNew:
    return true;
  case hc::kReqDone:
    sendJson(r, rec.http_status, rec.result);
    return false;
  case hc::kReqPending:
    sendPending(r, request_id);
    return false;
  case hc::kReqConflict:
    sendError(r, 409, "request_id_reused_with_different_content", "a request_id identifies exactly one request");
    return false;
  case hc::kReqBusy:
    sendError(r, 503, "too_many_pending_requests", NULL);
    return false;
  default:
    sendError(r, 400, "invalid_request_id", NULL);
    return false;
  }
}

void rejectAdmitted(AsyncWebServerRequest *r, const ControlMsg &m, int code, const char *err, const char *message) {
  char buf[384];
  hc::JsonWriter w(buf, sizeof(buf));
  w.beginObject();
  w.kvBool("ok", false);
  w.kvStr("status", "rejected");
  w.kvStr("code", err);
  w.kvStrOrNull("message", message);
  w.kvStr("request_id", m.request_id);
  w.endObject();
  control::completeRequest(m.request_id, m.body_hash, (uint16_t)code, buf);
  sendJson(r, code, buf, w.length());
}

void submitAndRespond(AsyncWebServerRequest *r, ControlMsg &m) {
  if (!control::post(m, 50)) {
    if (m.json != NULL) free(m.json);
    return rejectAdmitted(r, m, 503, "controller_busy", "retry with the same request_id");
  }
  static hc::RequestRecord rec;
  const uint64_t until = monoUs() + (uint64_t)app::kRequestWaitMs * 1000ull;
  while (monoUs() < until) {
    vTaskDelay(pdMS_TO_TICKS(15));
    if (control::lookupRequest(m.request_id, &rec) && rec.done) return sendJson(r, rec.http_status, rec.result);
  }
  sendPending(r, m.request_id);  // poll GET /api/request?id=
}

ControlMsg &newMsg(uint8_t type, const char *request_id, uint64_t hash) {
  static ControlMsg m;  // AsyncTCP task only
  controlMsgClear(&m, type);
  hc::copyString(m.request_id, sizeof(m.request_id), request_id);
  hc::copyString(m.op.request_id, sizeof(m.op.request_id), request_id);
  m.body_hash = hash;
  return m;
}

ControlMsg &newOperatorMsg(const char *request_id, uint64_t hash, uint8_t op_type) {
  ControlMsg &m = newMsg(kCtlOperator, request_id, hash);
  m.op.type = op_type;
  return m;
}

bool readExpectedControlRevision(AsyncWebServerRequest *r, JsonDocument &doc, ControlMsg &m) {
  if (!doc["expected_control_revision"].is<uint32_t>()) {
    sendError(r, 400, "expected_control_revision_required", "send the control_revision shown by the interface");
    return false;
  }
  m.expected_control_revision = doc["expected_control_revision"].as<uint32_t>();
  return true;
}

bool millilitresFrom(JsonVariantConst v, double max_value, double scale, uint32_t *out) {
  if (!v.is<double>() && !v.is<long>()) return false;
  const double d = v.as<double>();
  if (!(d > 0.0) || d > max_value) return false;
  *out = (uint32_t)(d * scale + 0.5);
  return *out > 0;
}

// Bottle quantities: 0 allowed, null means unknown when allowed.
bool bottleMicrolitres(JsonVariantConst v, bool allow_null, uint32_t *out) {
  if (v.isNull()) {
    if (!allow_null) return false;
    *out = hc::kUnsetU32;
    return true;
  }
  if (!v.is<double>() && !v.is<long>()) return false;
  const double d = v.as<double>();
  if (!(d >= 0.0) || d > 100000.0) return false;  // 100 L
  *out = (uint32_t)(d * 1000.0 + 0.5);
  return true;
}

int pumpIndex(const char *instance) {
  if (instance == NULL || strncmp(instance, "pump-", 5) != 0 || instance[5] < '1' || instance[5] > '4' ||
      instance[6] != '\0') {
    return -1;
  }
  return instance[5] - '1';
}

// ---------------------------------------------------------------------------
//  Static assets
// ---------------------------------------------------------------------------
void serveAsset(AsyncWebServerRequest *r, const web_assets::Asset &a) {
  if (r->hasHeader("If-None-Match") && r->header("If-None-Match") == a.etag) {
    AsyncWebServerResponse *res = r->beginResponse(304);
    res->addHeader("ETag", a.etag);
    r->send(res);
    return;
  }
  if (heap_caps_get_free_size(MALLOC_CAP_8BIT) < kAssetHeapFloorBytes) {
    AsyncWebServerResponse *busy = r->beginResponse(503, "text/plain", "busy, retry");
    busy->addHeader("Retry-After", "2");
    r->send(busy);
    return;
  }
  AsyncWebServerResponse *res = r->beginResponse(200, a.content_type, a.gz, a.gz_len);
  res->addHeader("Content-Encoding", "gzip");
  res->addHeader("ETag", a.etag);
  res->addHeader("Cache-Control", "no-cache");
  res->addHeader("X-Content-Type-Options", "nosniff");
  if (strncmp(a.content_type, "text/html", 9) == 0) {
    res->addHeader("Content-Security-Policy",
                   "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; "
                   "connect-src 'self' ws: wss:; frame-ancestors 'none'; base-uri 'none'; form-action 'self'");
    res->addHeader("X-Frame-Options", "DENY");
    res->addHeader("Referrer-Policy", "same-origin");
  }
  r->send(res);
}

// ---------------------------------------------------------------------------
//  Handlers: reads
// ---------------------------------------------------------------------------
void handleStatus(AsyncWebServerRequest *r) {
  RenderLock lock(150);
  if (!lock.held || !g_state.snapshot(g_render_state, 100)) return sendError(r, 503, "state_busy", NULL);
  refreshConfigLocked();
  const size_t n = buildLive(*g_render_state, *g_render_cfg, g_render_buf, app::kRenderBufBytes);
  if (n == 0) return sendError(r, 500, "response_too_large", NULL);
  sendJson(r, 200, g_render_buf, n);
}

void handleConfigRead(AsyncWebServerRequest *r) {
  RenderLock lock(150);
  if (!lock.held) return sendError(r, 503, "state_busy", NULL);
  refreshConfigLocked();
  const size_t n = buildConfig(*g_render_cfg, g_render_buf, app::kRenderBufBytes);
  if (n == 0) return sendError(r, 500, "response_too_large", NULL);
  sendJson(r, 200, g_render_buf, n);
}

// The validated firmware's own clients asked for raw analog readings here.
// The analog inputs are retired: the newest PHEC frame is reported instead,
// with its raw words, and requests never trigger a bus transaction.
void handleLegacySensors(AsyncWebServerRequest *r) {
  PhecSnap p;
  if (!g_state.lock(100)) return sendError(r, 503, "state_busy", NULL);
  p = g_state.mut().phec;
  g_state.unlock();
  const uint64_t now = monoUs();
  char buf[512];
  hc::JsonWriter w(buf, sizeof(buf));
  w.beginObject();
  w.kvStr("source", p.simulated ? hc::kSimulatedMeasurementSource : hc::kMeasurementSource);
  w.kvStr("link", hc::linkStateName(p.link));
  w.kvU64("sample_seq", p.seq);
  w.key("raw_registers");
  if (p.seq != 0) {
    w.beginArray();
    for (int i = 0; i < 5; ++i) w.valueU64(p.raw[i]);
    w.endArray();
  } else {
    w.valueNull();
  }
  w.kvFixedI32OrNull("ph", p.seq != 0 ? p.value[hc::kPhecPh] : hc::kUnsetI32, 3);
  w.kvFixedI32OrNull("ec_ms_cm", p.seq != 0 ? p.value[hc::kPhecEc] : hc::kUnsetI32, 5);
  w.key("age_ms");
  if (p.rx_mono_us != 0) w.valueU64((now - p.rx_mono_us) / 1000ull); else w.valueNull();
  w.kvStr("note", "newest PHEC frame; the analog inputs are retired. Full data: /api/status and /api/sensor");
  w.endObject();
  sendJson(r, 200, buf, w.length());
}

// ---- the PHEC instrument ----------------------------------------------------
void handleSensorRead(AsyncWebServerRequest *r) {
  RenderLock lock(150);
  if (!lock.held) return sendError(r, 503, "state_busy", NULL);
  const size_t n = phec::sensorJson(g_render_buf, app::kRenderBufBytes);
  if (n == 0) return sendError(r, 503, "sensor_busy", NULL);
  sendJson(r, 200, g_render_buf, n);
}

void handleSensorDiagnostics(AsyncWebServerRequest *r) {
  RenderLock lock(150);
  if (!lock.held) return sendError(r, 503, "state_busy", NULL);
  const size_t n = phec::diagnosticsJson(g_render_buf, app::kRenderBufBytes);
  if (n == 0) return sendError(r, 503, "sensor_busy", NULL);
  sendJson(r, 200, g_render_buf, n);
}

void handleSensorOpStatus(AsyncWebServerRequest *r) {
  if (!r->hasParam("id")) return sendError(r, 400, "id_required", NULL);
  const long id = r->getParam("id")->value().toInt();
  if (id <= 0) return sendError(r, 400, "invalid_id", NULL);
  char buf[512];
  const size_t n = phec::opJson((uint32_t)id, buf, sizeof(buf));
  if (n == 0) return sendError(r, 404, "unknown_operation", "operations are kept while there is room (eight)");
  sendJson(r, 200, buf, n);
}

// A typed operation on the instrument. There is no arbitrary-register form:
// the operation name selects one of the documented actions, the controller
// validates it, and a request id identifies exactly one operation, so a
// retried request never transmits a second command.
void handleSensorOp(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  phec::OpRequest op;
  phec::opRequestClear(&op);
  if (!hc::sensorOpFromName(doc["op"] | "", &op.type)) {
    return sendError(r, 400, "unknown_operation", "see /api/capabilities sensor.operation_types");
  }
  hc::copyString(op.request_id, sizeof(op.request_id), id);
  op.body_hash = hash;
  if (doc["expected_revision"].is<uint16_t>()) op.expected_revision = doc["expected_revision"].as<uint16_t>();
  op.confirm = doc["confirm"] | false;
  const char *note = doc["note"] | "";
  if (strlen(note) >= sizeof(op.note) || !hc::isSafeUtf8Text(note)) {
    return sendError(r, 400, "invalid_note", "at most 23 bytes of text");
  }
  hc::copyString(op.note, sizeof(op.note), note);
  if (doc["uncertainty_us_cm"].is<double>() || doc["uncertainty_us_cm"].is<long>()) {
    const double u = doc["uncertainty_us_cm"].as<double>();
    if (!(u >= 0.0) || u > 100000.0) return sendError(r, 400, "invalid_uncertainty", NULL);
    op.uncertainty_cuscm = (int32_t)(u * 100.0 + 0.5);
  }
  switch (op.type) {
  case hc::kSopSetAddress:
  case hc::kSopSetBaud:
  case hc::kSopReportingTestStart:
    if (!doc["value"].is<uint32_t>()) return sendError(r, 400, "value_required", NULL);
    op.value = doc["value"].as<uint32_t>();
    break;
  case hc::kSopSetParity: {
    uint8_t p = 0;
    if (!hc::serialParityFromName(doc["value"] | "", &p)) return sendError(r, 400, "invalid_parity", "none, odd or even");
    op.value = p;
    break;
  }
  case hc::kSopCalBegin: {
    const char *kind = doc["kind"] | "";
    if (strcmp(kind, "ph") == 0) {
      op.value = 1;
    } else if (strcmp(kind, "ec") == 0) {
      op.value = 2;
    } else {
      return sendError(r, 400, "invalid_kind", "kind: ph or ec");
    }
    break;
  }
  case hc::kSopCalPoint:
    op.value = doc["point"] | 0;
    break;
  case hc::kSopSetHostTuple: {
    if (!doc["address"].is<uint8_t>() || !doc["baud"].is<uint32_t>()) {
      return sendError(r, 400, "tuple_required", "address, baud and parity");
    }
    op.address = doc["address"].as<uint8_t>();
    op.baud = doc["baud"].as<uint32_t>();
    if (!hc::serialParityFromName(doc["parity"] | "none", &op.parity)) return sendError(r, 400, "invalid_parity", NULL);
    break;
  }
  case hc::kSopTrace:
    op.value = (doc["on"] | false) ? 1u : 0u;
    break;
  default:
    break;
  }
  if (!admit(r, id, hash)) return;
  const phec::OpReceipt rc = phec::submit(op);
  char buf[400];
  hc::JsonWriter w(buf, sizeof(buf));
  w.beginObject();
  w.kvBool("ok", rc.ok);
  w.kvStr("status", rc.state);
  w.kvStr("code", rc.code);
  w.kvStrOrNull("message", rc.message);
  w.kvStr("request_id", id);
  w.key("op_id");
  if (rc.op_id != 0) w.valueU64(rc.op_id); else w.valueNull();
  w.kvI64("sensor_revision", phec::sensorRevision());
  w.endObject();
  control::completeRequest(id, hash, rc.http, buf);
  sendJson(r, rc.http, buf, w.length());
}

void handleSensorLease(AsyncWebServerRequest *r, const char *, size_t) {
  phec::leaseHeartbeat();
  sendJson(r, 200, "{\"ok\":true,\"status\":\"lease_renewed\"}");
}

// Shape kept for the validated firmware's own clients. A light without a
// usable schedule reports always_off with null times rather than inventing an
// hour, and an override is reported as the mode it forces.
void writeLegacyLight(hc::JsonWriter &w, const char *prefix, const hc::LightConfig &l, bool state) {
  char key[32];
  const bool scheduled = l.on_min != hc::kUnsetU16 && l.off_min != hc::kUnsetU16 && l.on_min != l.off_min;
  uint8_t mode = scheduled ? (uint8_t)hc::kOutModeScheduled : (uint8_t)hc::kOutModeAlwaysOff;
  if (l.override_mode == hc::kLightOverrideOn) mode = hc::kOutModeAlwaysOn;
  else if (l.override_mode == hc::kLightOverrideOff) mode = hc::kOutModeAlwaysOff;
  snprintf(key, sizeof(key), "%s_mode", prefix);
  w.kvStr(key, hc::outputModeName(mode));
  snprintf(key, sizeof(key), "%s_on", prefix);
  hc::writeTimeOfDay(w, key, l.on_min);
  snprintf(key, sizeof(key), "%s_off", prefix);
  hc::writeTimeOfDay(w, key, l.off_min);
  snprintf(key, sizeof(key), "%s_state", prefix);
  w.kvBool(key, state);
}

void handleLegacySchedule(AsyncWebServerRequest *r) {
  RenderLock lock(150);
  if (!lock.held || !g_state.snapshot(g_render_state, 100)) return sendError(r, 503, "state_busy", NULL);
  refreshConfigLocked();
  const SharedState &s = *g_render_state;
  const hc::ScheduleConfig &sc = g_render_cfg->schedule;
  hc::JsonWriter w(g_render_buf, app::kRenderBufBytes);
  w.beginObject();
  w.kvStr("circulation_mode", hc::outputModeName(sc.circulation_on ? hc::kOutModeAlwaysOn : hc::kOutModeAlwaysOff));
  w.kvNull("circulation_on_time");
  w.kvNull("circulation_off_time");
  w.kvBool("circulation_state", (s.act.commanded >> hc::kOutCirculation) & 1u);
  writeLegacyLight(w, "light1", sc.light1, (s.act.commanded >> hc::kOutLight1) & 1u);
  writeLegacyLight(w, "light2", sc.light2, (s.act.commanded >> hc::kOutLight2) & 1u);
  w.kvBool("time_valid", s.time.calendar_valid);
  w.kvStr("current_time", s.time.calendar_valid ? s.time.local_time + 11 : "");
  w.kvStr("circulation_reason", hc::circulationReasonName(s.act.circulation_reason));
  w.kvBool("schedules_suspended", s.act.schedules_suspended);
  w.kvI64("schedule_revision", sc.revision);
  w.endObject();
  sendJson(r, 200, g_render_buf, w.length());
}

void handleLegacyDosing(AsyncWebServerRequest *r) {
  RenderLock lock(150);
  if (!lock.held || !g_state.snapshot(g_render_state, 100)) return sendError(r, 503, "state_busy", NULL);
  refreshConfigLocked();
  const SharedState &s = *g_render_state;
  const uint64_t now = monoUs();
  hc::JsonWriter w(g_render_buf, app::kRenderBufBytes);
  w.beginObject();
  w.key("dosing_pumps");
  w.beginArray();
  for (int i = 0; i < 4; ++i) {
    const bool active = s.act.active_action_id != 0 && s.act.active_pump == i;
    uint64_t remaining_ms = 0;
    if (active) {
      const uint64_t elapsed = (now - s.act.active_on_us) / 1000ull;
      remaining_ms = elapsed < s.act.active_duration_ms ? s.act.active_duration_ms - elapsed : 0;
    }
    w.beginObject();
    w.kvI64("pump", i + 1);
    w.kvU64("pin", hw::kPumpPins[i]);
    w.kvStr("role", hc::pumpRoleName(g_render_cfg->install.pumps[i].role));
    w.kvBool("output_state", (s.act.commanded >> i) & 1u);
    w.kvBool("commanded_on", s.act.on_since_us[i] != 0);
    w.kvBool("timed_dose_state", active);
    w.kvFixed("timed_remaining_s", (int64_t)remaining_ms, 3);
    w.kvFixed("elapsed_on_s", (int64_t)s.act.display_on_ms[i], 3);
    w.kvU64("elapsed_on_ms", s.act.display_on_ms[i]);
    w.kvFixedU32OrNull("flow_rate_lps", g_render_cfg->install.pumps[i].rate_ul_per_s, 6);
    w.kvNull("remaining_volume_l");
    w.endObject();
  }
  w.endArray();
  w.kvFixed("max_timed_dose_s", hc::kHardMaxPumpRunMs, 3);
  w.kvStr("note", "elapsed values are commanded ON time (estimates), not measured flow; bottle quantities: /api/status inventory");
  w.endObject();
  sendJson(r, 200, g_render_buf, w.length());
}

void handleRequestStatus(AsyncWebServerRequest *r) {
  if (!sessionSatisfied(r)) return sendError(r, 401, "authentication_required", NULL);
  if (!r->hasParam("id")) return sendError(r, 400, "id_required", NULL);
  static hc::RequestRecord rec;
  if (!control::lookupRequest(r->getParam("id")->value().c_str(), &rec)) {
    return sendError(r, 404, "unknown_request", "not found in this boot's request cache");
  }
  if (!rec.done) return sendPending(r, rec.id);
  sendJson(r, rec.http_status, rec.result);
}

// The effective mode is reported truthfully: while local web authentication is
// disabled the answer says so instead of claiming a valid session exists.
void handleAuthState(AsyncWebServerRequest *r) {
  char buf[224];
  hc::JsonWriter w(buf, sizeof(buf));
  w.beginObject();
  w.kvBool("enabled", app::kWebAuthEnabled);
  w.kvStr("mode", app::kWebAuthMode);
  w.kvBool("required", app::kWebAuthEnabled);
  w.kvBool("provisioned", auth::provisioned());
  w.kvBool("authenticated", app::kWebAuthEnabled && authed(r));
  w.kvBool("password_stored", auth::provisioned());
  w.kvStr("boot_id", g_identity.boot_id_hex);
  w.endObject();
  sendJson(r, 200, buf, w.length());
}

// While the feature is off these routes refuse rather than half-work; the
// stored password is never touched by the refusal.
bool authDisabledRefusal(AsyncWebServerRequest *r) {
  if (app::kWebAuthEnabled) return false;
  sendError(r, 409, "web_auth_disabled",
            "local web authentication is disabled in this build (HYDRO_WEB_AUTH=0); stored credentials are kept");
  return true;
}

// Retired routes keep a lightweight, truthful answer instead of 404: the node
// has no measurement history and its interface exports none.
void handleRemovedHistory(AsyncWebServerRequest *r) {
  sendError(r, 410, "node_history_removed",
            "the node keeps no measurement history and offers no measurement export: the local page holds at most "
            "the last hour in browser memory, and long-term records are stored by the PC collector while it runs");
}

// ---------------------------------------------------------------------------
//  Handlers: auth
// ---------------------------------------------------------------------------
void sendAuthResult(AsyncWebServerRequest *r, auth::Result res, const char *token, uint32_t retry_s) {
  char buf[200];
  hc::JsonWriter w(buf, sizeof(buf));
  w.beginObject();
  w.kvBool("ok", res == auth::kOk);
  w.kvStr("code", auth::resultName(res));
  if (retry_s > 0) w.kvU64("retry_after_s", retry_s);
  w.endObject();
  const int code =
      res == auth::kOk ? 200 : (res == auth::kLocked || res == auth::kRateLimited ? 429 : (res == auth::kStorageFailed ? 500 : 401));
  AsyncResponseStream *out = r->beginResponseStream("application/json; charset=utf-8");
  out->setCode(code);
  out->addHeader("Cache-Control", "no-store");
  if (res == auth::kOk && token != NULL) {
    char cookie[96];
    snprintf(cookie, sizeof(cookie), "hydro_session=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=43200", token);
    out->addHeader("Set-Cookie", cookie);
  }
  out->write((const uint8_t *)buf, w.length());
  r->send(out);
}

void handleLogin(AsyncWebServerRequest *r, const char *body, size_t len) {
  if (authDisabledRefusal(r)) return;
  JsonDocument doc;
  if (deserializeJson(doc, body, len)) return sendError(r, 400, "invalid_json", NULL);
  char token[auth::kTokenChars + 1] = {0};
  uint32_t retry = 0;
  const auth::Result res = auth::login(doc["password"] | "", token, sizeof(token), &retry);
  doc.clear();
  sendAuthResult(r, res, token, retry);
}

void handleSetup(AsyncWebServerRequest *r, const char *body, size_t len) {
  if (authDisabledRefusal(r)) return;
  JsonDocument doc;
  if (deserializeJson(doc, body, len)) return sendError(r, 400, "invalid_json", NULL);
  char token[auth::kTokenChars + 1] = {0};
  uint32_t retry = 0;
  const auth::Result res = auth::setup(doc["setup_code"] | "", doc["password"] | "", token, sizeof(token), &retry);
  doc.clear();
  sendAuthResult(r, res, token, retry);
}

void handleLogout(AsyncWebServerRequest *r, const char *, size_t) {
  if (authDisabledRefusal(r)) return;
  char token[auth::kTokenChars + 1];
  if (tokenFrom(r, token, sizeof(token))) auth::logout(token);
  AsyncResponseStream *out = r->beginResponseStream("application/json; charset=utf-8");
  out->addHeader("Set-Cookie", "hydro_session=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0");
  out->print("{\"ok\":true}");
  r->send(out);
}

void handlePassword(AsyncWebServerRequest *r, const char *body, size_t len) {
  if (authDisabledRefusal(r)) return;
  JsonDocument doc;
  if (deserializeJson(doc, body, len)) return sendError(r, 400, "invalid_json", NULL);
  char token[auth::kTokenChars + 1];
  if (!tokenFrom(r, token, sizeof(token))) return sendError(r, 401, "authentication_required", NULL);
  const auth::Result res = auth::change(token, doc["current_password"] | "", doc["new_password"] | "");
  doc.clear();
  sendAuthResult(r, res, NULL, 0);
}

// ---------------------------------------------------------------------------
//  Handlers: stops (no session: always responsive, finite and idempotent)
// ---------------------------------------------------------------------------
const char *optionalRequestId(const char *body, size_t len, JsonDocument &doc) {
  if (len == 0 || deserializeJson(doc, body, len)) return "";
  const char *id = doc["request_id"] | "";
  return hc::RequestCache::validId(id) ? id : "";
}

void handleStop(AsyncWebServerRequest *r, const char *body, size_t len) {
  actuator::requestStop(hc::kStopOperator);  // before anything else
  JsonDocument doc;
  const char *id = optionalRequestId(body, len, doc);
  ControlMsg &m = newOperatorMsg("", 0, hc::kOpStop);
  hc::copyString(m.op.request_id, sizeof(m.op.request_id), id);
  control::post(m, 20);
  sendJson(r, 200, "{\"ok\":true,\"status\":\"stop_commanded\",\"code\":\"all_dosing_outputs_commanded_off\"}");
}

void handleAllOff(AsyncWebServerRequest *r, const char *body, size_t len) {
  actuator::allOff();  // TOUT ARRÊTER: all eight outputs OFF before anything else
  JsonDocument doc;
  const char *id = optionalRequestId(body, len, doc);
  ControlMsg &m = newMsg(kCtlAllOff, "", 0);
  hc::copyString(m.op.request_id, sizeof(m.op.request_id), id);
  control::post(m, 20);  // pause, persist the schedule suspension, events
  char buf[200];
  hc::JsonWriter w(buf, sizeof(buf));
  w.beginObject();
  w.kvBool("ok", true);
  w.kvStr("status", "all_outputs_off");
  w.kvStr("code", "all_eight_outputs_commanded_off_schedules_suspended");
  w.kvU64("output_generation", actuator::generation());
  w.endObject();
  sendJson(r, 200, buf, w.length());
}

// ---------------------------------------------------------------------------
//  Handlers: operator writes
// ---------------------------------------------------------------------------
void handleBatch(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  const char *action = doc["action"] | "";
  ControlMsg &m = newOperatorMsg(id, hash, hc::kOpNone);
  if (!readExpectedControlRevision(r, doc, m)) return;
  if (strcmp(action, "create") == 0 || strcmp(action, "end") == 0) {
    // A session is started by Départ and ended by Arrêter. Creating and ending
    // one separately no longer exists, on any path.
    return sendError(r, 400, "retired_action",
                     "POST /api/control with start (Départ) or stop (Arrêter)");
  } else if (strcmp(action, "set_age") == 0) {
    // The operator resolves the age of a session that outlived the boot which
    // anchored it. The node never guesses that age itself.
    m.op.type = hc::kOpSetSessionAge;
    if (!doc["age_days"].is<uint32_t>()) {
      return sendError(r, 400, "age_required", "age_days: whole days, 0 to 3650");
    }
    m.op.age_days = doc["age_days"].as<uint32_t>();
  } else {
    return sendError(r, 400, "unknown_action", "action: set_age");
  }
  if (!admit(r, id, hash)) return;
  submitAndRespond(r, m);
}

// ---- networking ----------------------------------------------------------
// The list of visible networks. Scanning is asynchronous and shares the radio
// with connection attempts, so this returns what is cached and asks for a
// refresh; it never blocks the request.
void handleWifiScan(AsyncWebServerRequest *r) {
  maint::WifiScanRow rows[16];
  bool running = false;
  uint32_t age_ms = hc::kUnsetU32;
  const uint8_t n = maint::scanResults(rows, 16, &running, &age_ms);
  static char out[1400];
  hc::JsonWriter w(out, sizeof(out));
  w.beginObject();
  w.kvBool("ok", true);
  w.kvBool("scanning", running);
  w.kvU32OrNull("age_ms", age_ms);
  w.key("networks");
  w.beginArray();
  for (uint8_t i = 0; i < n; ++i) {
    w.beginObject();
    w.kvStr("ssid", rows[i].ssid);
    w.kvI64("rssi_dbm", rows[i].rssi);
    // An enterprise or captive-login network is named as unsupported rather
    // than offered and then refused as a "wrong password".
    w.kvBool("supported", rows[i].supported);
    w.kvBool("open", rows[i].open);
    w.endObject();
  }
  w.endArray();
  w.endObject();
  if (!w.ok()) return sendError(r, 500, "scan_too_large", NULL);
  sendJson(r, 200, out);
}

// A submitted network is staged, not saved. It replaces the working
// configuration only once it has actually connected and obtained an address.
void handleWifiConnect(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  const char *ssid = doc["ssid"] | "";
  const char *password = doc["password"] | "";
  if (ssid[0] == '\0' || strlen(ssid) > 32) {
    return sendError(r, 400, "invalid_ssid", "ssid: 1 to 32 characters");
  }
  if (strlen(password) > 64) return sendError(r, 400, "invalid_password", "password: at most 64 characters");
  if (!admit(r, id, hash)) return;
  if (!maint::submitCredentials(ssid, password)) {
    return sendError(r, 409, "another_attempt_in_progress", "a connection attempt is already running");
  }
  sendAccepted(r, "connecting", id);
}

// The operator's browser as a time source: the only way to give a calendar to
// a node with no Internet and no router. An already valid clock is kept unless
// the operator explicitly replaces it.
// "YYYY-MM-DDTHH:MM[:SS]" in the node's configured time zone -> UTC ms, with
// mktime() deciding daylight saving (tm_isdst = -1). False when malformed.
bool localToUtc(const char *s, int64_t *utc_ms) {
  int y = 0, mo = 0, d = 0, hh = 0, mm = 0, ss = 0;
  const int n = sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &hh, &mm, &ss);
  if (n < 5 || y < 2024 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31 || hh > 23 || mm > 59 || ss > 59) {
    return false;
  }
  struct tm tm;
  memset(&tm, 0, sizeof(tm));
  tm.tm_year = y - 1900;
  tm.tm_mon = mo - 1;
  tm.tm_mday = d;
  tm.tm_hour = hh;
  tm.tm_min = mm;
  tm.tm_sec = ss;
  tm.tm_isdst = -1;
  const time_t t = mktime(&tm);
  if (t == (time_t)-1 || tm.tm_mday != d) return false;  // e.g. 31 February
  *utc_ms = (int64_t)t * 1000ll;
  return true;
}

// The clock, from Connectivité > Horloge. Directions are explicit:
//   utc_ms / local   browser or typed time -> node clock (and -> RTC when asked)
//   ntp_sync         time server -> node clock (the RTC follows, rtc policy)
//   rtc_write        node clock -> RTC
// A valid clock is never replaced silently: `replace` must say so.
void handleTimeSet(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  const char *action = doc["action"] | "set";
  if (strcmp(action, "ntp_sync") == 0) {
    if (!admit(r, id, hash)) return;
    if (!g_time.requestNtpSync()) {
      return sendError(r, 409, "ntp_unavailable", "no time server configured, or no network to reach it");
    }
    return sendAccepted(r, "ntp_requested", id);
  }
  if (strcmp(action, "rtc_write") == 0) {
    if (!admit(r, id, hash)) return;
    if (!g_time.trustedSource()) {
      return sendError(r, 409, "clock_not_trusted",
                       "set the node clock first (network, this device or by hand): the RTC is never written "
                       "from an unverified or RTC-derived time");
    }
    char err[24];
    const int64_t utc = g_time.utcForMono((uint64_t)esp_timer_get_time());
    if (!periph::rtcWrite(utc, err, sizeof(err))) return sendError(r, 409, err, "the DS3231 was not updated");
    return sendAccepted(r, "rtc_written", id);
  }
  if (strcmp(action, "set") != 0) return sendError(r, 400, "unknown_action", "set, ntp_sync or rtc_write");
  int64_t utc_ms = 0;
  if (doc["local"].is<const char *>()) {
    if (!localToUtc(doc["local"].as<const char *>(), &utc_ms)) {
      return sendError(r, 400, "invalid_local_time", "local: YYYY-MM-DDTHH:MM in the node's time zone");
    }
  } else if (doc["utc_ms"].is<int64_t>()) {
    utc_ms = doc["utc_ms"].as<int64_t>();
  } else {
    return sendError(r, 400, "utc_required", "utc_ms (milliseconds since the epoch) or local");
  }
  const bool force = doc["replace"].is<bool>() && doc["replace"].as<bool>();
  const bool update_rtc = doc["update_rtc"].is<bool>() && doc["update_rtc"].as<bool>();
  if (!admit(r, id, hash)) return;
  if (!g_time.setFromOperator(utc_ms, force, (uint64_t)esp_timer_get_time())) {
    return sendError(r, 409, "clock_already_set", "the node already has a clock; confirm to replace it");
  }
  if (update_rtc) {
    char err[24];
    if (!periph::rtcWrite(utc_ms, err, sizeof(err))) return sendAccepted(r, "clock_set_rtc_not_updated", id);
    return sendAccepted(r, "clock_and_rtc_set", id);
  }
  sendAccepted(r, "clock_set", id);
}

// « Réinitialiser le Wi-Fi »: forget the saved network (and the driver's own
// copy). Only the network: settings, calibrations, sessions and the access
// point's name and key are untouched. The node then serves its access point.
void handleWifiForget(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  if (!doc["confirm"].is<bool>() || !doc["confirm"].as<bool>()) {
    return sendError(r, 400, "confirm_required", "send confirm: true");
  }
  if (!admit(r, id, hash)) return;
  maint::requestForgetNetwork();
  sendAccepted(r, "network_forgotten", id);
}

void handleControl(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  const char *action = doc["action"] | "";
  ControlMsg &m = newOperatorMsg(id, hash, hc::kOpNone);
  if (strcmp(action, "stop") == 0) {
    // Arrêter. Stops the pumps and ends the session; the next Départ prepares
    // phase 1. The outputs are commanded off before the engine is even told,
    // and a stop never depends on the revision the page happened to show.
    actuator::requestStop(hc::kStopOperator);
    m.op.type = hc::kOpStop;
  } else if (!readExpectedControlRevision(r, doc, m)) {
    return;
  } else if (strcmp(action, "start") == 0) {
    // Départ. One command: a new session at phase 1, already running, or a
    // held session released. Never two sessions, whatever the client repeats.
    m.op.type = hc::kOpStart;
  } else if (strcmp(action, "set_loops") == 0) {
    // The reading cards on the overview. A DESIRED state, not a toggle: two
    // browsers pressing the same card converge instead of alternating.
    if (!doc["ec"].is<bool>() || !doc["ph"].is<bool>()) {
      return sendError(r, 400, "loops_required", "ec and ph: true or false");
    }
    m.op.type = hc::kOpSetLoops;
    m.op.want_ec = doc["ec"].as<bool>() ? 1u : 0u;
    m.op.want_ph = doc["ph"].as<bool>() ? 1u : 0u;
  } else if (strcmp(action, "ack_alarms") == 0) {
    m.op.type = hc::kOpAckAlarms;
  } else if (strcmp(action, "ack_sensor_fault") == 0) {
    // Clears a latched sensor fault once the sensor is healthy. It never
    // starts a pump or a session.
    m.op.type = hc::kOpAckSensorFault;
  } else if (strcmp(action, "recovery_decision") == 0) {
    m.op.type = hc::kOpRecoveryDecision;
    const char *d = doc["decision"] | "";
    if (strcmp(d, "continue") == 0) {
      m.op.decision = hc::kRecContinue;
    } else if (strcmp(d, "end_batch") == 0 || strcmp(d, "end_session") == 0) {
      m.op.decision = hc::kRecEndBatch;
    } else {
      return sendError(r, 400, "invalid_decision", "decision: continue or end_session");
    }
  } else if (strcmp(action, "reconcile") == 0) {
    m.op.type = hc::kOpReconcile;
    const char *aid = doc["action_id"] | "";
    uint64_t v = 0;
    if (!hc::stringToU64(aid, strlen(aid), &v) || v == 0 || v > 0xFFFFFFFFull) {
      return sendError(r, 400, "invalid_action_id", "action_id as a decimal string");
    }
    m.op.action_id = (uint32_t)v;
    if (!doc["estimated_ml"].is<double>() && !doc["estimated_ml"].is<long>()) {
      return sendError(r, 400, "invalid_estimate", "estimated_ml is required (0 allowed)");
    }
    const double est = doc["estimated_ml"].as<double>();
    if (!(est >= 0.0) || est > 1000000.0) return sendError(r, 400, "invalid_estimate", NULL);
    m.op.estimated_ul = (uint32_t)(est * 1000.0 + 0.5);
  } else if (strcmp(action, "pause") == 0 || strcmp(action, "resume") == 0) {
    // Retired with the pause/resume lifecycle. A client built against the old
    // model is told so plainly rather than being half-served.
    return sendError(r, 400, "retired_action", "use start (Départ) and stop (Arrêter)");
  } else {
    return sendError(r, 400, "unknown_action",
                     "action: start, stop, set_loops, ack_alarms, ack_sensor_fault, recovery_decision, reconcile");
  }
  if (!admit(r, id, hash)) return;
  submitAndRespond(r, m);
}

void handleManualDose(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  ControlMsg &m = newOperatorMsg(id, hash, hc::kOpManualDose);
  if (!readExpectedControlRevision(r, doc, m)) return;
  const int pump = pumpIndex(doc["pump"] | "");
  if (pump < 0) return sendError(r, 400, "invalid_pump", "pump: pump-1 to pump-4");
  m.op.pump = (uint8_t)pump;
  const char *mode = doc["mode"] | "dose";
  if (strcmp(mode, "calibrate") == 0 || strcmp(mode, "prime") == 0) {
    // A timed run into a measuring vessel (flow calibration) or to fill the
    // tubing. It needs no calibrated flow; the controller bounds the duration
    // (1-60 s, priming 0.5-30 s) and the pump's own maximum pulse.
    m.op.kind = strcmp(mode, "prime") == 0 ? hc::kKindTestPulse : hc::kKindFlowCalibration;
    m.op.into_reservoir = 0;
    if (!doc["duration_s"].is<double>() && !doc["duration_s"].is<long>()) {
      return sendError(r, 400, "duration_required", "send duration_s");
    }
    const double s = doc["duration_s"].as<double>();
    if (!(s > 0.0) || s > 300.0) return sendError(r, 400, "invalid_duration", "duration_s: above 0 and at most 300");
    m.op.duration_ms = (uint32_t)(s * 1000.0 + 0.5);
    if (!admit(r, id, hash)) return;
    return submitAndRespond(r, m);
  }
  if (strcmp(mode, "dose") != 0) return sendError(r, 400, "invalid_mode", "mode: dose, calibrate or prime");
  // One finite volume. There is no free-duration or indefinite-run form: the
  // controller derives the ON interval from the pump's calibrated flow.
  m.op.kind = hc::kKindManualAddition;
  m.op.into_reservoir = (doc["into_reservoir"] | true) ? 1 : 0;
  if (doc["volume_ml"].isNull()) {
    return sendError(r, 400, "volume_required", "send volume_ml");
  }
  if (!millilitresFrom(doc["volume_ml"], 1000.0, 1000.0, &m.op.amount_ul)) {
    return sendError(r, 400, "invalid_volume", "volume_ml must be between 0 and 1000");
  }
  if (!admit(r, id, hash)) return;
  submitAndRespond(r, m);
}

void handleWaterEvent(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  const char *type = doc["type"] | "";
  ControlMsg &m = newOperatorMsg(id, hash, hc::kOpNone);
  if (!readExpectedControlRevision(r, doc, m)) return;
  if (strcmp(type, "top_up") == 0) {
    m.op.type = hc::kOpTopUp;
  } else if (strcmp(type, "confirm_volume") == 0) {
    m.op.type = hc::kOpConfirmVolume;
  } else {
    return sendError(r, 400, "invalid_type", "type: top_up or confirm_volume");
  }
  if (!doc["volume_l"].isNull() && !millilitresFrom(doc["volume_l"], 10000.0, 1000.0, &m.op.volume_ml)) {
    return sendError(r, 400, "invalid_volume", "volume_l must be between 0 and 10000");
  }
  if (!doc["added_l"].isNull() && !millilitresFrom(doc["added_l"], 10000.0, 1000.0, &m.op.added_ml)) {
    return sendError(r, 400, "invalid_added_volume", "added_l must be between 0 and 10000");
  }
  const char *basis = doc["basis"] | "operator_entered";
  m.op.volume_basis = strcmp(basis, "operator_measured") == 0 ? hc::kVolMeasured : hc::kVolOperatorEntered;
  if (!admit(r, id, hash)) return;
  submitAndRespond(r, m);
}

// ---- manual mode, schedules, inventory ------------------------------------
void submitSimple(AsyncWebServerRequest *r, const char *body, size_t len, uint8_t type) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  ControlMsg &m = newMsg(type, id, hash);
  if (!admit(r, id, hash)) return;
  submitAndRespond(r, m);
}

void handleManualEnter(AsyncWebServerRequest *r, const char *body, size_t len) {
  submitSimple(r, body, len, kCtlManualEnter);
}

void handleManualExit(AsyncWebServerRequest *r, const char *body, size_t len) {
  submitSimple(r, body, len, kCtlManualExit);
}

void handleResumeSchedules(AsyncWebServerRequest *r, const char *body, size_t len) {
  submitSimple(r, body, len, kCtlResumeSchedules);
}

void handleManualOutput(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  uint8_t channel = 0;
  if (!hc::outputFromInstanceName(doc["output"] | "", &channel)) {
    return sendError(r, 400, "invalid_output", "output: pump-1..pump-4, circulation-0, light-1, light-2 or spare-mosfet-0");
  }
  if (!doc["on"].is<bool>()) return sendError(r, 400, "on_required", "on: true or false (the requested absolute state)");
  if (!doc["generation"].is<uint32_t>()) {
    return sendError(r, 400, "generation_required", "send the output generation shown with the current state");
  }
  ControlMsg &m = newMsg(kCtlManualOutput, id, hash);
  m.channel = channel;
  m.flag = doc["on"].as<bool>();
  m.generation = doc["generation"].as<uint32_t>();
  if (!admit(r, id, hash)) return;
  submitAndRespond(r, m);
}

void handleInventory(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  ControlMsg &m = newMsg(kCtlInventory, id, hash);
  hc::InventoryEdit &e = m.inventory;
  if (!hc::inventoryActionFromName(doc["action"] | "", &e.action)) {
    return sendError(r, 400, "invalid_action", "action: configure, refill, replace or correct");
  }
  if (!hc::bottleFromId(doc["bottle"] | "", &e.slot)) return sendError(r, 400, "invalid_bottle", "bottle: bottle-1..bottle-4");
  if (!doc["expected_revision"].is<uint16_t>()) {
    return sendError(r, 400, "expected_revision_required", "send the bottle revision shown by the interface");
  }
  e.expected_revision = doc["expected_revision"].as<uint16_t>();
  JsonVariantConst v = doc["label"];
  if (!v.isUnbound()) {
    if (!v.is<const char *>() || strlen(v.as<const char *>()) >= sizeof(e.label)) {
      return sendError(r, 400, "invalid_label", "label: text of at most 23 bytes");
    }
    e.has_label = true;
    hc::copyString(e.label, sizeof(e.label), v.as<const char *>());
  }
  v = doc["pump"];
  if (!v.isUnbound()) {
    e.has_pump = true;
    if (v.isNull()) {
      e.pump = hc::kNoPump;
    } else {
      const int p = pumpIndex(v | "");
      if (p < 0) return sendError(r, 400, "invalid_pump", "pump: pump-1..pump-4 or null");
      e.pump = (uint8_t)p;
    }
  }
  v = doc["capacity_ml"];
  if (!v.isUnbound()) {
    e.has_capacity = true;
    if (!bottleMicrolitres(v, true, &e.capacity_ul)) return sendError(r, 400, "invalid_capacity", "capacity_ml: 0-100000 or null");
  }
  v = doc["low_ml"];
  if (!v.isUnbound()) {
    e.has_low = true;
    if (!bottleMicrolitres(v, true, &e.low_ul)) return sendError(r, 400, "invalid_low_threshold", "low_ml: 0-100000 or null");
  }
  v = doc["added_ml"];
  if (!v.isUnbound() && !bottleMicrolitres(v, false, &e.added_ul)) {
    return sendError(r, 400, "invalid_added_quantity", "added_ml: 0-100000");
  }
  v = doc["remaining_ml"];
  if (!v.isUnbound() && !bottleMicrolitres(v, true, &e.remaining_ul)) {
    return sendError(r, 400, "invalid_remaining_quantity", "remaining_ml: 0-100000 or null (unknown)");
  }
  if (!admit(r, id, hash)) return;
  submitAndRespond(r, m);
}

// ---- configuration, secrets, maintenance, counters ------------------------
void submitJsonBody(AsyncWebServerRequest *r, ControlMsg &m, const char *body, size_t len) {
  m.json = (char *)malloc(len + 1);
  if (m.json == NULL) return rejectAdmitted(r, m, 503, "out_of_memory", NULL);
  memcpy(m.json, body, len);
  m.json[len] = '\0';
  m.json_len = len;
  submitAndRespond(r, m);
}

void handleConfigWrite(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  uint8_t object = 0;
  if (!hc::configObjectFromName(doc["object"] | "", &object)) return sendError(r, 400, "unknown_object", NULL);
  if (!doc["expected_revision"].is<uint16_t>()) return sendError(r, 400, "expected_revision_required", NULL);
  if (!doc["values"].is<JsonObject>()) return sendError(r, 400, "values_required", NULL);
  ControlMsg &m = newMsg(kCtlConfig, id, hash);
  m.config_object = object;
  m.expected_revision = doc["expected_revision"].as<uint16_t>();
  const char *policy = doc["startup_policy"] | "keep";
  m.startup_policy = strcmp(policy, "run") == 0             ? hc::kStartupPolicyRun
                     : strcmp(policy, "mark_complete") == 0 ? hc::kStartupPolicyMarkComplete
                                                            : hc::kStartupPolicyKeep;
  doc.clear();
  if (!admit(r, id, hash)) return;
  submitJsonBody(r, m, body, len);
}

void handleSecretsWrite(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  const bool has_values = doc["values"].is<JsonObject>();
  doc.clear();
  if (!has_values) return sendError(r, 400, "values_required", NULL);
  ControlMsg &m = newMsg(kCtlSecrets, id, hash);
  if (!admit(r, id, hash)) return;
  submitJsonBody(r, m, body, len);
}

void handleMaintenance(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  struct Map {
    const char *name;
    uint8_t action;
    bool confirm;
  };
  static const Map kMap[] = {
      {"initialize_control_storage", kMaintInitControlStorage, true},
      {"initialize_config_storage", kMaintInitConfigStorage, true},
      {"reboot", kMaintReboot, true},
      {"ap_enable", kMaintApEnable, false},
      {"ap_disable", kMaintApDisable, false},
  };
  const char *action = doc["action"] | "";
  const Map *found = NULL;
  for (const Map &e : kMap) {
    if (strcmp(e.name, action) == 0) found = &e;
  }
  if (found == NULL) return sendError(r, 400, "unknown_action", NULL);
  if (found->confirm && strcmp(doc["confirm"] | "", "CONFIRMER") != 0) {
    return sendError(r, 400, "confirmation_required", "type CONFIRMER to confirm this maintenance operation");
  }
  ControlMsg &m = newMsg(kCtlMaintenance, id, hash);
  m.maint_action = found->action;
  if (!admit(r, id, hash)) return;
  submitAndRespond(r, m);
}

void submitCounterReset(AsyncWebServerRequest *r, const char *request_id, uint64_t hash, int pump) {
  ControlMsg &m = newMsg(kCtlCounterReset, request_id, hash);
  m.pump = (int8_t)pump;
  if (!admit(r, request_id, hash)) return;
  submitAndRespond(r, m);
}

void handleCounterReset(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument doc;
  char id[hc::kRequestIdMax];
  uint64_t hash = 0;
  if (!parseEnvelope(r, body, len, doc, id, &hash)) return;
  const char *pump = doc["pump"] | "all";
  const int index = strcmp(pump, "all") == 0 ? -1 : pumpIndex(pump);
  if (index < 0 && strcmp(pump, "all") != 0) return sendError(r, 400, "invalid_pump", NULL);
  submitCounterReset(r, id, hash, index);
}

// Legacy writes keep working only through the new authorization and policy.
void generatedId(char *out, size_t cap, const char *prefix) {
  snprintf(out, cap, "%s-%lu-%lu", prefix, (unsigned long)(monoUs() / 1000000ull),
           (unsigned long)g_generated_seq.fetch_add(1));
}

void handleLegacyResetElapsed(AsyncWebServerRequest *r, const char *body, size_t len, bool all) {
  int pump = -1;
  if (!all) {
    JsonDocument doc;
    if (deserializeJson(doc, body, len)) return sendError(r, 400, "invalid_json", NULL);
    const int n = doc["pump"] | 0;
    if (n < 1 || n > 4) return sendError(r, 400, "invalid_pump", "pump must be 1, 2, 3, or 4");
    pump = n - 1;
  }
  char id[hc::kRequestIdMax];
  generatedId(id, sizeof(id), "legacy-reset");
  submitCounterReset(r, id, hc::fnv1a64((const uint8_t *)id, strlen(id)), pump);
}

void handleLegacyScheduleWrite(AsyncWebServerRequest *r, const char *body, size_t len) {
  JsonDocument in;
  if (deserializeJson(in, body, len)) return sendError(r, 400, "invalid_json", NULL);
  // Map the validated legacy body onto the schedule configuration object.
  JsonDocument out;
  JsonObject values = out["values"].to<JsonObject>();
  const char *outputs[3] = {"circulation", "light1", "light2"};
  for (const char *o : outputs) {
    char mode_key[24], on_key[24], off_key[24];
    snprintf(mode_key, sizeof(mode_key), "%s_mode", o);
    snprintf(on_key, sizeof(on_key), "%s_on", o);
    snprintf(off_key, sizeof(off_key), "%s_off", o);
    JsonObject target = values[o].to<JsonObject>();
    target["mode"] = in[mode_key] | "";
    target["on"] = in[on_key] | "";
    target["off"] = in[off_key] | "";
  }
  static char json[768];
  const size_t n = serializeJson(out, json, sizeof(json));
  if (n == 0 || n >= sizeof(json)) return sendError(r, 400, "invalid_body", NULL);
  uint16_t revision = 0;
  {
    RenderLock lock(150);
    if (!lock.held) return sendError(r, 503, "state_busy", NULL);
    refreshConfigLocked();
    revision = g_render_cfg->schedule.revision;
  }
  char id[hc::kRequestIdMax];
  generatedId(id, sizeof(id), "legacy-schedule");
  ControlMsg &m = newMsg(kCtlConfig, id, hc::fnv1a64((const uint8_t *)json, n));
  m.config_object = hc::kObjSchedule;
  m.expected_revision = revision;
  m.startup_policy = hc::kStartupPolicyKeep;
  if (!admit(r, m.request_id, m.body_hash)) return;
  submitJsonBody(r, m, json, n);
}

// ---------------------------------------------------------------------------
//  WebSocket
// ---------------------------------------------------------------------------
void onWsEvent(AsyncWebSocket *server, AsyncWebSocketClient *client, AwsEventType type, void *arg, uint8_t *data,
               size_t len) {
  (void)arg;
  (void)data;
  (void)len;
  if (type == WS_EVT_CONNECT) {
    if (server->count() > 4) {
      client->close(1013, "too many clients");
      return;
    }
    // A slow client skips superseded frames instead of queueing them.
    client->setCloseClientOnQueueFull(false);
    g_push_now.store(true);
  } else if (type == WS_EVT_DISCONNECT) {
    g_clients.store((uint32_t)server->count());
  }
  // Incoming data is ignored: the socket is a read-only snapshot channel.
}

}  // namespace

bool begin() {
  g_render_mutex = xSemaphoreCreateMutex();
  if (g_render_buf == NULL) g_render_buf = static_cast<char *>(malloc(app::kRenderBufBytes));
  if (g_render_state == NULL) g_render_state = new (std::nothrow) SharedState();
  if (g_render_cfg == NULL) g_render_cfg = new (std::nothrow) hc::ConfigBundle();
  if (g_render_mutex == NULL || g_render_buf == NULL || g_render_state == NULL || g_render_cfg == NULL) return false;
  refreshConfigLocked();  // before the server accepts anything: publish the real cadence from the start
  g_ws.onEvent(&onWsEvent);
  g_server.addHandler(&g_ws);

  for (size_t i = 0; i < web_assets::kAssetCount; ++i) {
    const web_assets::Asset *a = &web_assets::kAssets[i];
    g_server.on(a->path, HTTP_GET, [a](AsyncWebServerRequest *r) { serveAsset(r, *a); });
    if (strcmp(a->path, "/index.html") == 0) {
      g_server.on("/", HTTP_GET, [a](AsyncWebServerRequest *r) { serveAsset(r, *a); });
    }
  }

  g_server.on("/api/status", HTTP_GET, &handleStatus);
  g_server.on("/api/latest", HTTP_GET, &handleStatus);
  g_server.on("/api/sensors", HTTP_GET, &handleLegacySensors);
  // A plain URI also matches everything below it ("^/api/sensor(/.*)?$") and
  // handlers are tried in registration order: the longer paths come FIRST,
  // or /api/sensor answers for them (found on hydro-node2, 2026-11-21: the
  // diagnostics view and the operation status received the sensor document).
  // tools/check_routes.py refuses a build where a route is shadowed.
  g_server.on("/api/sensor/diagnostics", HTTP_GET, &handleSensorDiagnostics);
  g_server.on("/api/sensor/op", HTTP_GET, &handleSensorOpStatus);
  g_server.on("/api/sensor", HTTP_GET, &handleSensorRead);
  g_server.on("/api/schedule", HTTP_GET, &handleLegacySchedule);
  g_server.on("/api/dosing", HTTP_GET, &handleLegacyDosing);
  g_server.on("/api/config", HTTP_GET, &handleConfigRead);
  g_server.on("/api/capabilities", HTTP_GET, [](AsyncWebServerRequest *r) { sendJson(r, 200, kCapabilities); });
  g_server.on("/api/request", HTTP_GET, &handleRequestStatus);
  g_server.on("/api/auth/state", HTTP_GET, &handleAuthState);
  g_server.on("/api/wifi/scan", HTTP_GET, &handleWifiScan);
  for (const char *removed : {"/api/history", "/api/events", "/api/export.csv"}) {
    g_server.on(removed, HTTP_GET, &handleRemovedHistory);
  }

  onPost("/api/auth/login", &handleLogin, false);
  onPost("/api/auth/setup", &handleSetup, false);
  onPost("/api/auth/logout", &handleLogout, false);
  onPost("/api/auth/password", &handlePassword, true);
  onPost("/api/stop", &handleStop, false);
  onPost("/api/outputs/all-off", &handleAllOff, false);
  onPost("/api/batch", &handleBatch, true);
  onPost("/api/control", &handleControl, true);
  onPost("/api/manual-dose", &handleManualDose, true);
  onPost("/api/water-event", &handleWaterEvent, true);
  onPost("/api/manual/enter", &handleManualEnter, true);
  onPost("/api/manual/exit", &handleManualExit, true);
  onPost("/api/manual/output", &handleManualOutput, true);
  onPost("/api/outputs/resume-schedules", &handleResumeSchedules, true);
  onPost("/api/wifi/connect", &handleWifiConnect, true);
  onPost("/api/wifi/scan", [](AsyncWebServerRequest *r, const char *, size_t) {
    maint::requestScan();
    sendAccepted(r, "scan_requested", NULL);
  }, true);
  onPost("/api/time", &handleTimeSet, true);
  onPost("/api/wifi/forget", &handleWifiForget, true);
  onPost("/api/inventory", &handleInventory, true);
  onPost("/api/config", &handleConfigWrite, true);
  onPost("/api/secrets", &handleSecretsWrite, true);
  onPost("/api/maintenance", &handleMaintenance, true);
  onPost("/api/counters/reset", &handleCounterReset, true);
  onPost("/api/sensor/op", &handleSensorOp, true);
  onPost("/api/sensor/lease", &handleSensorLease, true);
  onPost("/api/schedule", &handleLegacyScheduleWrite, true);
  onPost("/api/dosing/reset_elapsed",
         [](AsyncWebServerRequest *r, const char *b, size_t l) { handleLegacyResetElapsed(r, b, l, false); }, true);
  onPost("/api/dosing/reset_all_elapsed",
         [](AsyncWebServerRequest *r, const char *b, size_t l) { handleLegacyResetElapsed(r, b, l, true); }, true);
  for (const char *removed : {"/api/dosing/timed", "/api/dosing/hold"}) {
    g_server.on(removed, HTTP_POST, [](AsyncWebServerRequest *r) {
      sendError(r, 410, "legacy_write_removed",
                "use the Manuel tab (POST /api/manual/output) or POST /api/manual-dose (authenticated, bounded)");
    });
  }

  g_server.onNotFound([](AsyncWebServerRequest *r) {
    if (r->url().startsWith("/api/")) return sendError(r, 404, "not_found", NULL);
    // Captive portal: a phone that joins the access point asks a well-known
    // name for a known answer (connectivitycheck.gstatic.com/generate_204,
    // captive.apple.com/hotspot-detect.html, www.msftconnecttest.com/...).
    // The access point's DNS sent that name here; the redirect makes the phone
    // open the application in its sign-in sheet, with no address to type.
    char portal[32];
    if (hostIsAName(r->host()) && maint::captivePortalUrl(portal, sizeof(portal))) {
      AsyncWebServerResponse *res = r->beginResponse(302, "text/plain", "");
      res->addHeader("Location", portal);
      res->addHeader("Cache-Control", "no-store");
      r->send(res);
      return;
    }
    r->send(404, "text/plain", "not found");
  });
  g_server.begin();
  return true;
}

void loop() {
  if (g_render_buf == NULL) return;
  const uint64_t now = monoUs();
  if (now - g_last_cleanup_us >= 1000000ull) {
    g_last_cleanup_us = now;
    g_ws.cleanupClients(4);
    g_clients.store((uint32_t)g_ws.count());
  }
  if (g_ws.count() == 0) return;
  // A lightweight heartbeat every second, between full documents and during a
  // sensor outage too. It carries the frame identity and age but never a new
  // measurement: the page advances the age itself and marks the controller
  // disconnected if heartbeats stop.
  if (now - g_last_heartbeat_us >= 1000000ull && now - g_last_push_us >= 500000ull) {
    g_last_heartbeat_us = now;
    PhecSnap p;
    bool latched = false, running = false;
    if (g_state.lock(10)) {
      p = g_state.mut().phec;
      latched = g_state.mut().ctl.st.sensor_fault_latched;
      running = g_state.mut().ctl.st.batch_active && g_state.mut().ctl.st.phase == hc::kPhaseMaintenance;
      g_state.unlock();
      char hb[320];
      hc::JsonWriter w(hb, sizeof(hb));
      w.beginObject();
      w.kvStr("type", "hb");
      w.kvStr("boot_id", g_identity.boot_id_hex);
      w.kvFixed("uptime_s", (int64_t)(now / 1000ull), 3);
      w.kvU64("sample_seq", p.seq);
      w.kvU32OrNull("sample_age_ms", p.rx_mono_us != 0 && now > p.rx_mono_us ? (uint32_t)((now - p.rx_mono_us) / 1000ull)
                                                                             : hc::kUnsetU32);
      w.kvStr("link", hc::linkStateName(p.link));
      w.kvStr("state", hc::measureStateName(p.measurement));
      w.kvStr("ph_gate", hc::sensorGateName(p.ph_gate));
      w.kvStr("ec_gate", hc::sensorGateName(p.ec_gate));
      w.kvBool("sensor_fault_latched", latched);
      w.kvBool("dosing_running", running);
      w.endObject();
      if (w.ok()) g_ws.textAll(hb, w.length());
    }
  }
  // The configured live cadence, not a constant of its own: the same value the
  // live document publishes as live.period_ms.
  if (!g_push_now.load() && now - g_last_push_us < (uint64_t)g_live_period_ms.load() * 1000ull) return;
  RenderLock lock(20);
  if (!lock.held) return;  // an HTTP response is rendering: try again on the next loop
  g_push_now.store(false);
  g_last_push_us = now;
  if (!g_state.snapshot(g_render_state, 50)) return;
  refreshConfigLocked();
  const size_t n = buildLive(*g_render_state, *g_render_cfg, g_render_buf, app::kRenderBufBytes);
  if (n == 0) return;
  // One copy shared by every client; skipped, like a large HTTP reply, when it
  // would leave less than the reserve (the next frame supersedes it anyway).
  if (!heapAllows(n)) return;
  AsyncWebSocketSharedBuffer shared =
      std::make_shared<std::vector<uint8_t>>((const uint8_t *)g_render_buf, (const uint8_t *)g_render_buf + n);
  g_ws.textAll(shared);
}

uint32_t clients() { return g_clients.load(); }

}  // namespace web
