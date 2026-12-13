// gen_mock_data.cpp -- writes the GET /api/config document used by the browser
// mock (tools/web_mock/server.js) with the REAL hydro_core configuration
// writers, so the mock serves exactly the shapes the firmware formats.
//
// Values come from the test fixture installation (illustrative, not a real
// commissioning). Build and run: tools/web_mock/gen_mock_data.ps1

#include <cstdio>
#include <cstring>

#include "hc_config.h"
#include "hc_fixtures.h"
#include "hc_json_writer.h"
#include "hc_types.h"

using namespace hc;

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: gen_mock_data <config.json>\n");
    return 2;
  }
  static ConfigBundle cfg;
  fx::config(&cfg, false);
  copyString(cfg.network.hostname, sizeof(cfg.network.hostname), "hydro-node");
  cfg.network.pc_logging_enabled = 1;
  SecretPresence sp;
  memset(&sp, 0, sizeof(sp));
  sp.wifi_password = true;
  sp.operator_password = true;
  static char buf[16384];
  JsonWriter w(buf, sizeof(buf));
  w.beginObject();
  w.kvU64("config_revision", cfg.config_revision);
  w.kvStr("storage", "loaded");
  w.key("objects");
  w.beginObject();
  for (uint8_t o = kObjProfile; o <= kObjNetwork; ++o) {
    w.key(configObjectName(o));
    writeObjectJson(w, cfg, o, sp);
  }
  w.endObject();
  w.key("commissioning_missing");
  w.beginObject();
  for (uint8_t m = kModeMonitor; m <= kModePhAutoScheduled; ++m) {
    w.key(controlModeName(m));
    w.beginArray();
    const uint32_t bits = commissioningMissing(cfg, m);
    for (int i = 0; i < 32; ++i) {
      if (bits & (1u << i)) w.valueStr(commissionMissingName(1u << i));
    }
    w.endArray();
  }
  w.endObject();
  w.endObject();
  if (!w.ok()) {
    fprintf(stderr, "configuration document too large\n");
    return 1;
  }
  FILE *f = fopen(argv[1], "wb");
  if (f == NULL) {
    fprintf(stderr, "cannot write %s\n", argv[1]);
    return 1;
  }
  fwrite(buf, 1, w.length(), f);
  fputc('\n', f);
  fclose(f);
  printf("wrote %s (%u bytes)\n", argv[1], (unsigned)w.length());
  return 0;
}
