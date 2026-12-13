// mqtt_service.h -- LocalT MQTT transport for the LIVE-ONLY hydroponics profile
// (topic root localt/v1/nodes/<node_id>).
//
//   /records       node -> collector   QoS 0, not retained (samples and events)
//   /availability  node / Last Will    QoS 1, retained
//   /meta          node -> observers   QoS 1, retained, delivery_mode "live_only"
//   /health        node -> observers   QoS 0, not retained, rate-limited
//   localt/v1/collector/status  collector -> node, QoS 0: readiness heartbeat
//
// A record is published when it is created, or discarded: nothing is stored,
// retried or replayed, and there is no /ack subscription. A sample is built
// only while PC logging is enabled and the broker is connected, from an
// acquisition cycle newer than the previous sample, and is dropped if it
// cannot be handed to the broker within a short delay. Events are queued only
// while connected; the queue is cleared on every connection change.
//
// Collector readiness comes only from a fresh heartbeat; a broker connection
// alone is never reported as "data saved". Readiness never gates control.
// There is no /commands subscription: PC actuation is out of scope.
//
// The task and its buffers exist only once PC logging has been enabled.

#pragma once

#include <Arduino.h>

#include "hc_engine.h"
#include "hc_records.h"

namespace mqtt {

bool begin();        // starts the task when PC logging is enabled
void reconfigure();  // network configuration or MQTT credentials changed
bool quiesce(uint32_t timeout_ms);
void resume();

// True while PC logging is enabled and the broker connection is up.
bool acceptingRecords();

// The MQTT task serializes and publishes the latest offered sample if it is
// still fresh; an older unpublished sample is replaced, never queued.
void offerSample(const hc::SampleV1 &s, const hc::SampleContextV1 &ctx, const hc::SampleLiveExtras &extras,
                 uint64_t created_ms);
void offerEngineEvent(const hc::EngineEvent &e, const hc::RecordTime &t, uint32_t config_revision);
// Takes ownership of effective_json (malloc'ed); it is freed in every case.
void offerConfigChanged(uint8_t object, uint16_t object_revision, uint16_t previous_revision, const char *request_id,
                        const char *source, char *effective_json, size_t effective_len, const hc::RecordTime &t,
                        uint32_t config_revision);
void offerOta(const hc::OtaInfo &o, const hc::RecordTime &t, uint32_t config_revision);

// This boot's facts, published in the retained /meta document.
void setBootInfo(const hc::BootInfo &b);
TaskHandle_t taskHandle();

}  // namespace mqtt
