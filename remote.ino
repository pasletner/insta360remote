// untested for ESP32-C3 + Arduino Core 2.x + NimBLE-Arduino
// Controls Insta360 One X2/X3 over BLE (Photo / Start / Stop)

#include <NimBLEDevice.h>

// ==== CONFIG ====
// Optional buttons (active LOW, with internal pullups)
#define BTN_PHOTO   2   // change if needed, or set to -1 to disable
#define BTN_START   3
#define BTN_STOP    4

// Insta360 BLE UUIDs (remote control service/characteristics)
static BLEUUID kSvcUUID("0000be80-0000-1000-8000-00805f9b34fb");
static BLEUUID kTxUUID ("0000be81-0000-1000-8000-00805f9b34fb"); // write
static BLEUUID kRxUUID ("0000be82-0000-1000-8000-00805f9b34fb"); // notify/read

// If you know your camera's advertised name, put it here to speed discovery.
// Otherwise we match by presence of service UUID in the advert.
static const char* kPreferNameContains = "Insta360"; // loose match

// Global BLE
static NimBLEClient* g_client = nullptr;
static NimBLERemoteCharacteristic* g_tx = nullptr; // write char
static NimBLERemoteCharacteristic* g_rx = nullptr; // notify char
static bool g_connected = false;

// --- Helpers to build & send command frames ---------------------------------
// Basic frame format (from community RE):
// [len][ 16-byte header ][ optional payload ]
// Minimal header template for Mode 0x04 commands (no payload):
//  00 00 00   04   00 00   <CMD> <00>   02 00   00 80 00 00
// len = 0x10 (16) for header-only frames
//
// Confirmed opcodes for Mode=0x04:
//   Photo=0x03, Start=0x04, Stop=0x05
// (Many others exist; these 3 are sufficient for simple remote.)

static std::vector<uint8_t> makeCmd(uint8_t cmd)
{
  std::vector<uint8_t> v;
  v.reserve(16 + 1);
  v.push_back(0x10);         // length = 16 bytes (header only)

  // 16-byte header (spaces for readability shown in comments)
  // 000000 04 0000  <cmd> 00  02 00  00800000
  v.push_back(0x00); v.push_back(0x00); v.push_back(0x00); // 000000
  v.push_back(0x04);                                       // mode = 0x04 (remote/app)
  v.push_back(0x00); v.push_back(0x00);                    // 0000
  v.push_back(cmd);                                        // command (e.g., 0x03 photo)
  v.push_back(0x00);                                       // reserved
  v.push_back(0x02); v.push_back(0x00);                    // sometimes seen as "SN/flags"
  v.push_back(0x00); v.push_back(0x80); v.push_back(0x00); v.push_back(0x00); // 00800000
  // pad to 16 bytes total header (we currently have 13 header bytes after the initial length?)
  // Count header bytes: we appended 3+1+2+2+2+4 = 14 bytes. We need exactly 16.
  // Add two trailing zeros commonly present in captures:
  v.push_back(0x00);
  v.push_back(0x00);

  return v;
}

static bool sendCmd(uint8_t cmd)
{
  if (!g_connected || !g_tx) return false;
  auto p = makeCmd(cmd);
  // BLE write: Insta360 expects writes split to 20B chunks; our frame is 17B, so single write OK.
  bool ok = g_tx->writeValue(p.data(), p.size(), false /* no response */);
  Serial.printf("Sent cmd 0x%02X (%s)\n", cmd, ok ? "ok" : "FAIL");
  return ok;
}

// --- Notification handler (optional debug)
static void onNotifyCB(NimBLERemoteCharacteristic* c, uint8_t* data, size_t len, bool isNotify)
{
  Serial.print("RX notify: ");
  for (size_t i=0;i<len;i++) { Serial.printf("%02X ", data[i]); }
  Serial.println();
}

// --- Client callbacks (connect/disconnect)
class ClientCB : public NimBLEClientCallbacks {
  void onConnect(NimBLEClient* c) override {
    Serial.println("Connected");
    g_connected = true;
  }
  void onDisconnect(NimBLEClient* c) override {
    Serial.println("Disconnected");
    g_connected = false;
    g_tx = nullptr;
    g_rx = nullptr;
  }
};

// --- Scan callbacks: stop when we find the right thing
class ScanCB : public NimBLEAdvertisedDeviceCallbacks {
  void onResult(NimBLEAdvertisedDevice* adv) override {
    bool matchSvc = adv->isAdvertisingService(kSvcUUID);
    bool matchName = false;
    std::string n = adv->getName();
    if (!n.empty() && kPreferNameContains && strstr(n.c_str(), kPreferNameContains)) {
      matchName = true;
    }
    if (matchSvc || matchName) {
      Serial.printf("Found candidate: %s\n", adv->toString().c_str());
      NimBLEDevice::getScan()->stop();
      // Connect
      g_client = NimBLEDevice::createClient();
      g_client->setClientCallbacks(new ClientCB(), false);
      if (!g_client->connect(adv)) {
        Serial.println("Connect failed.");
        NimBLEDevice::getScan()->start(0, nullptr);
        return;
      }
      // Discover service/chars
      NimBLERemoteService* svc = g_client->getService(kSvcUUID);
      if (!svc) { Serial.println("Service not found"); g_client->disconnect(); return; }
      g_tx = svc->getCharacteristic(kTxUUID);
      g_rx = svc->getCharacteristic(kRxUUID);

      if (!g_tx) { Serial.println("TX char not found"); g_client->disconnect(); return; }

      if (g_rx && g_rx->canNotify()) {
        g_rx->subscribe(true, onNotifyCB, true);
      }

      Serial.println("Ready. Type 'p'=photo, 'v'=start, 's'=stop.");
    }
  }
};

void setupButtons() {
#if BTN_PHOTO >= 0
  pinMode(BTN_PHOTO, INPUT_PULLUP);
#endif
#if BTN_START >= 0
  pinMode(BTN_START, INPUT_PULLUP);
#endif
#if BTN_STOP >= 0
  pinMode(BTN_STOP, INPUT_PULLUP);
#endif
}

void handleButtons() {
#if BTN_PHOTO >= 0
  if (digitalRead(BTN_PHOTO) == LOW) { sendCmd(0x03); delay(300); }
#endif
#if BTN_START >= 0
  if (digitalRead(BTN_START) == LOW) { sendCmd(0x04); delay(300); }
#endif
#if BTN_STOP >= 0
  if (digitalRead(BTN_STOP) == LOW) { sendCmd(0x05); delay(300); }
#endif
}

void setup() {
  Serial.begin(115200);
  Serial.println("\nInsta360 BLE remote (ESP32-C3)");

  setupButtons();

  NimBLEDevice::init("ESP32C3-Remote");
  NimBLEDevice::setPower(ESP_PWR_LVL_P7); // boost a bit for range
  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(new ScanCB(), false);
  scan->setInterval(45);
  scan->setWindow(30);
  scan->setDuplicateFilter(true);
  scan->start(0, nullptr); // continuous
  Serial.println("Scanning for Insta360...");
}

void loop() {
  // Serial command interface
  if (Serial.available()) {
    char c = (char)Serial.read();
    if      (c == 'p') sendCmd(0x03); // photo
    else if (c == 'v') sendCmd(0x04); // start video
    else if (c == 's') sendCmd(0x05); // stop video
  }
  handleButtons();
  delay(10);
}
