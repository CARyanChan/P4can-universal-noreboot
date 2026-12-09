// 主机端状态机测试（feifan_eap_norestart.h · nr3）
//
//   cd firmware/P4can-unlock-more/tests
//   c++ -std=c++17 -w -I. test_feifan_eap_norestart_host.cpp -o /tmp/t && /tmp/t
//
// 覆盖：休眠不补发 / 唤醒开窗 / 车端只让位不结束 / 静默 6 s 恢复 / 有界重开 /
// 休眠不重开 / 6 字节 DLC / 旧 8 字节缓存清理 / 点开关不补开窗 / YL 拦截。
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <map>

// ---- stubs ----
typedef int esp_err_t;
enum { ESP_OK = 0, ESP_ERR_INVALID_STATE = 0x103, ESP_ERR_TIMEOUT = 0x107 };
typedef int esp_reset_reason_t;
enum { ESP_RST_POWERON = 1, ESP_RST_SW = 3, ESP_RST_BROWNOUT = 15 };
static esp_reset_reason_t g_rr = ESP_RST_POWERON;
esp_reset_reason_t esp_reset_reason() { return g_rr; }

static uint32_t g_ms = 1000;
uint32_t millis() { return g_ms; }

typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(x)
#define portEXIT_CRITICAL(x)
#define __ATOMIC_RELAXED 0

struct String : std::string {
  String() {}
  String(const char *s) : std::string(s) {}
  String(const std::string &s) : std::string(s) {}
  String(unsigned long v) : std::string(std::to_string(v)) {}
  String(unsigned v) : std::string(std::to_string(v)) {}
  String(int v) : std::string(std::to_string(v)) {}
  String &operator+=(const char *s) { append(s); return *this; }
  String &operator+=(const String &s) { append(s); return *this; }
};

static std::map<std::string, std::string> nvs;   // "ns/key" -> value
static std::map<std::string, bool> nvsb;         // "ns/key" -> bool
struct Preferences {
  std::string ns;
  bool begin(const char *n, bool) { ns = n; return true; }
  void end() {}
  std::string k(const char *key) { return ns + "/" + key; }
  bool getBool(const char *key, bool d) { return nvsb.count(k(key)) ? nvsb[k(key)] : d; }
  String getString(const char *key, const char *d) {
    return nvs.count(k(key)) ? String(nvs[k(key)]) : String(d);
  }
  bool isKey(const char *key) { return nvs.count(k(key)) || nvsb.count(k(key)); }
  size_t remove(const char *key) {
    const size_t had = nvs.count(k(key)) + nvsb.count(k(key));
    nvs.erase(k(key)); nvsb.erase(k(key));
    return had;
  }
  size_t putString(const char *key, const char *v) { nvs[k(key)] = v; return strlen(v); }
  size_t putBool(const char *key, bool v) { nvsb[k(key)] = v; return 1; }
};

struct twai_message_t {
  bool extd = false, rtr = false;
  uint32_t flags = 0;
  uint32_t identifier = 0;
  uint8_t data_length_code = 0;
  uint8_t data[8] = {};
};
enum P4CanBus : uint8_t { P4_BODY = 0, P4_CHASSIS = 1, P4_PARTY = 2, P4_CAN_COUNT = 3 };
static bool p4CanOnline[3] = {true, true, true};
static void *p4CanHandles[3] = {(void *)1, (void *)1, (void *)1};
static volatile uint32_t p4CanRxCount[3] = {};
static bool twaiReady = true, canTxAdministrativeHold = false;
bool canUsbPassive() { return false; }
uint8_t p4CanBusB() { return P4_CHASSIS; }
static bool g_isYl = false;
bool activeProfileIsYl() { return g_isYl; }
bool activeCanBIsChassis() { return true; }
// 「被封车辆」+「TLSSC 恢复」两个开关（真实固件里来自 features 配置）
static bool bannedCar = true, tlsscRestoreEnabled = true;
uint32_t canTxEpochSnapshot() { return 7; }
static int g_sent = 0;
static uint8_t g_lastDlc = 0;
esp_err_t canTxTwaiTransmit(const twai_message_t *m, uint32_t) {
  g_sent++;
  g_lastDlc = m->data_length_code;
  return ESP_OK;
}

#include "../feifan_eap_norestart.h"

// ---- helpers ----
static void resetAll() {   // 模拟一次全新上电的静态量
  eapNrEnabled = true;
  memset(eapNrFrame, 0, sizeof(eapNrFrame));
  eapNrFrameLen = 0;
  eapNrFrameValid = eapNrPersisted = eapNrPersistPending = false;
  eapNrPowerOnBoot = eapNrAsleep = false;
  eapNrQuietSinceMs = eapNrLastTickMs = eapNrLastRxCount = 0;
  eapNrWakeCount = 0; eapNrResetReason = 0;
  eapNrWindowActive = eapNrWindowDone = false;
  eapNrArmReason = EAP_NR_ARM_NONE; eapNrEndReason = EAP_NR_END_NONE;
  eapNrArmedMs = 0; eapNrBurst = 0; eapNrWindows = 0;
  eapNrStockHold = false; eapNrLastBusMs = 0;
  eapNrStockRx = eapNrStockMs = eapNrShapeSkip = 0;
  eapNrReplayOk = eapNrReplayFail = eapNrReplayBusy = eapNrReplaySkip = 0;
  eapNrStockYield = 0;
  eapNrLastReplayMs = 0; eapNrLastErr = 0;
  g_sent = 0; g_lastDlc = 0; g_ms = 1000;
  p4CanRxCount[P4_CHASSIS] = 0;
  g_isYl = false;
  twaiReady = true; canTxAdministrativeHold = false;
  bannedCar = true; tlsscRestoreEnabled = true;
}

// 模拟一次上电：写好 NVS（开关默认开）+ 指定缓存，再跑 feifanEapNrLoad()。
static void boot(const char *hex6, esp_reset_reason_t rr = ESP_RST_POWERON) {
  resetAll();
  nvs.clear(); nvsb.clear();
  nvsb["feifan/eapNrOn"] = true;
  if (hex6) nvs["feifan/eapHex6"] = hex6;
  g_rr = rr;
  feifanEapNrLoad();
}

static void rxOther() { p4CanRxCount[P4_CHASSIS]++; }
static void rx331(uint8_t dlc = 6, uint8_t d0 = 0x09) {
  p4CanRxCount[P4_CHASSIS]++;
  twai_message_t f;
  f.identifier = 0x331;
  f.data_length_code = dlc;
  uint8_t d[8] = {d0, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
  memcpy(f.data, d, 8);
  feifanEapNrObserve331(f);
}
static void run(uint32_t ms, bool traffic, bool with331 = false, uint32_t period331 = 100) {
  for (uint32_t t = 0; t < ms; t += 10) {
    g_ms += 10;
    if (traffic) {
      rxOther();
      if (with331 && (t % period331) == 0) rx331();
    }
    feifanEapNrTick();
  }
}
static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { printf("  FAIL: %s\n", msg); fails++; } else printf("  ok: %s\n", msg); } while (0)

int main() {
  // A: 冷上电 + 缓存 + 400 ms 后车端 0x331
  puts("A: 冷上电 + 缓存 + 400ms 后车端 0x331");
  boot("1B2233445566", ESP_RST_POWERON);
  run(300, false); CHECK(g_sent == 0, "总线休眠时不发");
  run(400, true);
  int s1 = g_sent; CHECK(s1 >= 3 && s1 <= 5, "唤醒后 10Hz 补发"); CHECK(g_lastDlc == 6, "DLC=6");
  run(500, true, true);
  CHECK(eapNrWindowActive && eapNrStockHold, "车端 0x331 后窗口保持，补发让位");
  int s2 = g_sent; run(5000, true, true, 3000);
  CHECK(g_sent == s2, "原车帧间隔 3s：让位，不交替注入");
  run(7000, true, false);
  CHECK(g_sent > s2 && !eapNrStockHold, "0x331 静默 6s 后恢复补发");

  // B: 车醒着时 P4 软件重启（App 重启 / OTA）
  puts("B: 车醒着时 P4 软件重启");
  boot("1B2233445566", ESP_RST_SW);
  run(3000, true, false); CHECK(g_sent == 0, "不补发");

  // C: P4 常电，车辆休眠 20 s 后唤醒
  puts("C: P4 常电，车辆休眠 20s 后唤醒");
  run(20000, false); CHECK(eapNrAsleep, "检测到休眠");
  run(300, true);
  CHECK(eapNrWindowActive && eapNrArmReason == EAP_NR_ARM_WAKE && g_sent > 0, "唤醒后开窗补发");
  const int sc = g_sent; run(200, true, true);
  CHECK(g_sent == sc && eapNrStockHold, "车端 0x331 后让位（窗口不结束）");

  // D: 唤醒后车端一直不发 0x331
  puts("D: 唤醒后车端一直不发 0x331");
  boot("1B2233445566", ESP_RST_POWERON);
  run(70000, true);
  CHECK(eapNrEndReason == EAP_NR_END_TIMEOUT || eapNrEndReason == EAP_NR_END_MAX, "60s/600 帧后停止");
  CHECK(g_sent <= 600, "不超过 600 帧");

  // E: 窗口内总线又安静
  puts("E: 窗口内总线又安静（车只醒了一下）");
  boot("1B2233445566", ESP_RST_POWERON);
  run(500, true); int s3 = g_sent; run(3000, false);
  CHECK(eapNrEndReason == EAP_NR_END_BUS_QUIET, "总线安静 1s 结束");
  CHECK(g_sent - s3 <= 11, "安静期间最多多发 ~1s");

  // F: 运行中才打开 TLSSC 恢复
  puts("F: 运行中才打开 TLSSC 恢复");
  boot("1B2233445566", ESP_RST_POWERON);
  tlsscRestoreEnabled = false;
  run(2000, true); tlsscRestoreEnabled = true; run(3000, true);
  CHECK(g_sent == 0, "不补发");

  // G: nr2 的 8 字节缓存被删除；无缓存不发；抓到 6 字节新缓存并在 loop 落盘
  puts("G: 旧版 8 字节缓存");
  boot(nullptr, ESP_RST_POWERON);
  nvs["feifan/eapHex"] = "1B22334455667788"; feifanEapNrLoad();
  CHECK(!nvs.count("feifan/eapHex") && !eapNrFrameValid, "旧缓存删除、不加载");
  run(2000, true); CHECK(g_sent == 0, "无缓存不发");
  run(200, true, true); feifanEapNrService();
  CHECK(nvs.count("feifan/eapHex6") && nvs["feifan/eapHex6"].size() == 12, "抓到 6 字节新缓存并在 loop 落盘");

  // H: 其它 ID / RTR / 扩展帧忽略
  puts("H: 非 0x331 / RTR / 扩展帧");
  boot(nullptr, ESP_RST_SW);
  twai_message_t f; f.identifier = 0x332; f.data_length_code = 6; feifanEapNrObserve331(f);
  f.identifier = 0x331; f.rtr = true; feifanEapNrObserve331(f);
  f.rtr = false; f.extd = true; feifanEapNrObserve331(f);
  CHECK(!eapNrFrameValid && eapNrStockRx == 0, "不缓存、不计数");

  // I: 冷上电，唤醒第一批就有车端 0x331
  puts("I: 冷上电，唤醒第一批就有车端 0x331");
  boot("1B2233445566", ESP_RST_POWERON);
  run(300, false); rx331(); run(500, true, true);
  CHECK(g_sent == 0, "不补发");

  // J: 关闭补发开关
  puts("J: 关闭补发开关");
  boot("1B2233445566", ESP_RST_POWERON);
  run(300, true); const char *n = "applied"; feifanEapNrSet(false, n);
  int s4 = g_sent; run(2000, true);
  CHECK(g_sent == s4 && eapNrEndReason == EAP_NR_END_DISABLED, "立即停止");
  feifanEapNrSet(true, n); run(2000, true);
  CHECK(g_sent == s4, "重新打开不补开窗");

  // K: Model Y L
  puts("K: Model Y L");
  boot("1B2233445566", ESP_RST_POWERON);
  g_isYl = true;
  run(3000, true); CHECK(g_sent == 0 && !eapNrWindowActive, "YL 不开窗、不补发");
  g_isYl = false;

  // L: 窗口到期后车机重启 → 有界重开
  puts("L: 窗口到期后车机重启");
  boot("1B2233445566", ESP_RST_POWERON);
  run(300, false);
  run(400, true);
  CHECK(eapNrWindows == 1, "首次开窗");
  int sA = g_sent; run(1000, true, true, 200);
  CHECK(g_sent == sA && eapNrStockHold, "车端在发，补发让位");
  run(62000, true, true, 200);
  CHECK(eapNrEndReason == EAP_NR_END_TIMEOUT && !eapNrWindowActive, "60 s 到期结束");
  int s5 = g_sent; run(7000, true, false);
  CHECK(eapNrWindows == 2 && eapNrWindowActive && g_sent > s5, "静默 6s 后重开窗口并补发");

  // M: 重开次数有上限
  puts("M: 重开次数上限");
  for (int k = 0; k < 4; k++) run(63000, true, false);
  CHECK(eapNrWindows <= FEIFAN_EAP_NR_MAX_WINDOWS, "不超过 FEIFAN_EAP_NR_MAX_WINDOWS 次");

  // N: 车辆休眠不得重开
  puts("N: 车辆休眠不重开");
  boot("1B2233445566", ESP_RST_POWERON);
  run(300, true); run(62000, true);
  CHECK(!eapNrWindowActive, "窗口到期");
  const int w = eapNrWindows; const int s6 = g_sent;
  run(30000, false);
  CHECK(eapNrWindows == w && g_sent == s6, "休眠期间不重开、不发");

  // O: 非 6 字节的 0x331
  puts("O: 非 6 字节 0x331");
  boot(nullptr, ESP_RST_SW);
  rx331(8, 0x09);
  CHECK(!eapNrFrameValid && eapNrShapeSkip == 1, "不缓存");

  // P: 运行中点开开关不立刻开窗
  puts("P: 运行中点开开关");
  boot("1B2233445566", ESP_RST_POWERON);
  bannedCar = false; tlsscRestoreEnabled = false;
  run(1500, true); CHECK(g_sent == 0, "开关都关着：不发");
  bannedCar = true; tlsscRestoreEnabled = true;
  run(3000, true); CHECK(g_sent == 0 && !eapNrWindowActive, "点开开关不立刻开窗");

  printf("\n%s (%d failures)\n", fails ? "FAILED" : "ALL PASSED", fails);
  return fails;
}
