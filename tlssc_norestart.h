// ─────────────────────────────────────────────────────────────
// TLSSC 免重启（TLSSC anti-restart） —— norestart3
//
// 基线：上游 P4-CAN Universal v3.35.3 + 本工程重建的「被封车辆 / TLSSC 恢复」。
// 本版把 Kaiser-DMr/p4can-firmware-ban-reboot-fix 的免重启修复（eapnr3 → eapnr5/7）
// 落到本模块上，只替换「补发」这条路的开窗 / 让位 / 收尾规则，
// 开关、NVS 命名空间（tlsscnr）、/api/tlssc-nr/* 契约与页面字段全部保持不变。
//
// 背景
// ----
// 上游 v3.29.3 有两个与 TLSSC 有关的开关：
//   1) 被封车辆（Banned Car）       —— 声明这辆车的 DAS 配置被锁成「封禁」
//   2) TLSSC 恢复（TLSSC Restore）  —— 收到车自己发的 0x331 DAS_autopilotConfig
//                                      就把 byte0 低 6 位改成 0x1B(SELF_DRIVING)，
//                                      原帧照发 + 我们再补一份改过的。
// 上游 3.31 之后整体移除了这两个开关（见上游 CHANGELOG：
// "Fully remove Banned Car/TLSSC Restore state..."），0x331 那条路也没了。
// 因此本文件把这两项**重建**出来，并把免重启补发合并进同一份实现：
// 没有前者，免重启无从谈起。
//
// 要解决的问题
// ------------
// 「读-改-重发」是旁路改写，不是主动造帧。而车机（MCU）只在自己启动时读一次
// DAS 配置并锁存：那一刻总线上要是还没有被改过的 0x331，车机就锁存「封禁」，
// 随即自行重启去重读 —— 用户看到的就是每轮上电黑屏重启一次，挂 P 档时反反复复。
//
// norestart2 为什么会重启（本版修掉的六处）
// ------------------------------------------
//   1) 缓存按 8 字节落盘、补发也按 8 字节发，而原车 0x331 是 6 字节。
//      断电重启后从 NVS 读回的缓存长度永远是 8 —— 总线上出现 DLC 不一致的 0x331。
//   2) 补发窗口在 P4 一上电就开，不管车睡没睡：向休眠总线 10 Hz 连发 60 s，
//      会唤醒 / 拖住整车网络。
//   3) 让位门槛只有 2 s：原车 0x331 间隔大于 2 s 时，总线上变成
//      「真帧 / 10 帧补发 / 真帧」的交替注入，正是车机重启的已知诱因。
//   4) 运行中点开开关会立刻重开窗口，等于向已唤醒的车机连写 0x331。
//   5) 重开窗口没有上限：epoch 变化 / 总线静默恢复 / 0x331 静默 15 s
//      三条触发路径都能无限次重开，任何上电周期都可能长期往总线上写。
//   6) 缓存写 NVS 发生在 CAN 任务里（观察 0x331 时直接落盘），会阻塞 CAN 任务。
//
// 本版的规则（对齐 eapnr5 / eapnr7）
// ----------------------------------
//   1) 缓存固定 6 字节；启动时删除 8 字节旧缓存。
//   2) 开窗只在「车辆刚从休眠或断电醒来」：
//        · CHASSIS 总线安静 ≥ 10 s 之后出现第一帧报文；
//        · P4 断电上电（POWERON / BROWNOUT）视为刚经历过安静；
//        · 软件重启 / OTA / 看门狗 / 运行中切换开关都不开窗。
//   3) 车端出现 0x331 只**让位不结束**窗口；0x331 静默 6 s 才恢复补发，
//      绝不与真帧交替。
//   4) 结束条件：60 s / 600 帧 / 总线再次安静 1 s / 关闭开关，任一即停。
//   5) 窗口结束后，0x331 静默 6 s 且总线 1 s 内有报文（车醒着）→ 有界重开，
//      每个上电周期最多 3 次。不向休眠总线补发。
//   6) 缓存写 NVS 放到 loop()，不在 CAN 任务里阻塞。
//
// 边界与安全
// ----------
//   · 只在「被封车辆」+「TLSSC 恢复」都开着、且车型受支持时才动作。
//   · 只走 CAN B（chassis / VH），与 0x331 的原生路由一致；Model Y L 不缓存不补发。
//   · 过和普通注入一样的闸门：TX 屏障、管理员挂起、USB 被动、epoch。
//   · 没有缓存帧（首次使用）时什么都不发，页面显示「等待首帧」。
//   · 车端 byte0 低 6 位已经是 0x1B 时不再重复发一份。
//   · 所有发送失败只计数，不阻断 CAN 任务，也不影响其它功能。
// ─────────────────────────────────────────────────────────────
#pragma once

#include <Preferences.h>
#include <esp_system.h>

#define TLSS_NR_NS              "tlsscnr"   // 独立命名空间，不碰上游 features 布局
#define TLSS_NR_KEY_ON          "on"        // 免重启补发开关（跨上电保持）
#define TLSS_NR_KEY_BAN         "banned"    // 被封车辆
#define TLSS_NR_KEY_REST        "restore"   // TLSSC 恢复（0x331 读改重发）
#define TLSS_NR_KEY_HEX6        "hex6"      // 缓存的 0x331 载荷：12 字符 hex = 6 字节
#define TLSS_NR_KEY_HEX_LEGACY  "hex"       // norestart2 写的 8 字节缓存，长度错误，启动时删除

static constexpr uint8_t  TLSS_NR_DLC               = 6u;      // 原车 0x331 固定 6 字节
static constexpr uint32_t TLSS_NR_WINDOW_MS         = 60000u;  // 单次补发窗口
static constexpr uint32_t TLSS_NR_PERIOD_MS         = 100u;    // 补发周期 10 Hz
static constexpr uint16_t TLSS_NR_MAX_FRAMES        = 600u;    // 单窗口最多补发帧数
static constexpr uint32_t TLSS_NR_STOCK_QUIET_MS    = 6000u;   // 车端 0x331 静默这么久才恢复补发
static constexpr uint32_t TLSS_NR_REARM_GAP_MS      = 6000u;   // 窗口结束后 0x331 静默这么久 = 车机重启过
static constexpr uint8_t  TLSS_NR_MAX_WINDOWS       = 3u;      // 每个上电周期最多开窗次数（含首次）
static constexpr uint32_t TLSS_NR_BUS_ALIVE_MS      = 1000u;   // 总线 1 s 内有报文才算「车醒着」
static constexpr uint32_t TLSS_NR_SLEEP_MS          = 10000u;  // CHASSIS 安静这么久视为车辆休眠
static constexpr uint32_t TLSS_NR_DEAD_MS           = 1000u;   // 窗口内总线安静这么久就停发
static constexpr uint32_t TLSS_NR_TICK_GAP_MS       = 500u;    // tick 间隔超过它说明任务被暂停过，安静计时作废
static constexpr uint16_t TLSS_NR_ID                = 0x331u;
static constexpr uint8_t  TLSS_NR_SELF_DRIVING_BITS = 0x1Bu;   // byte0 低 6 位

// 开窗原因
enum : uint8_t {
  TLSS_NR_ARM_NONE = 0, TLSS_NR_ARM_POWERON = 1, TLSS_NR_ARM_WAKE = 2, TLSS_NR_ARM_REARM = 3,
};
// 结束原因
enum : uint8_t {
  TLSS_NR_END_NONE = 0, TLSS_NR_END_TIMEOUT = 2, TLSS_NR_END_MAX = 3,
  TLSS_NR_END_DISABLED = 4, TLSS_NR_END_BUS_QUIET = 5,
};

// TX 结果：把「锁忙 / 门未开」与「真发失败」分开，避免页面上出现假失败。
enum TlssNrTxResult : uint8_t {
  TLSS_NR_TX_OK = 0,
  TLSS_NR_TX_BUSY,    // 屏障锁被别的注入短暂占用（让位，非失败）
  TLSS_NR_TX_GATED,   // epoch/屏障/挂起/被动 未放行
  TLSS_NR_TX_FAIL     // 真正入队失败
};

static portMUX_TYPE tlssNrMux = portMUX_INITIALIZER_UNLOCKED;

static volatile bool tlssNrEnabled = true;    // 免重启默认开启
static volatile bool tlssNrBanned = false;    // 被封车辆默认关闭
static volatile bool tlssNrRestore = false;   // TLSSC 恢复默认关闭

// 缓存（固定 6 字节，已补丁）
static uint8_t tlssNrFrame[TLSS_NR_DLC] = {};
static volatile bool tlssNrFrameValid = false;
static volatile bool tlssNrPersisted = false;      // 本轮上电是否已写过 NVS
static volatile bool tlssNrPersistPending = false; // CAN 任务标记，loop() 落盘

// 休眠 / 唤醒检测（只在补发任务里读写）
static bool tlssNrPowerOnBoot = false;
static bool tlssNrAsleep = false;
static uint32_t tlssNrQuietSinceMs = 0;
static uint32_t tlssNrLastTickMs = 0;
static uint32_t tlssNrLastRxCount = 0;
static uint8_t tlssNrResetReason = 0;
static volatile uint32_t tlssNrWakeCount = 0;

// 窗口
static volatile bool tlssNrWindowActive = false;
static volatile bool tlssNrWindowDone = false;
static volatile bool tlssNrBootEligible = false;
static volatile uint8_t tlssNrArmReason = TLSS_NR_ARM_NONE;
static volatile uint8_t tlssNrEndReason = TLSS_NR_END_NONE;
static volatile uint32_t tlssNrArmedMs = 0;      // 窗口起点
static volatile uint16_t tlssNrBurst = 0;        // 本轮已补发帧数
static volatile uint8_t tlssNrWindows = 0;       // 本轮上电开过几次窗
static volatile bool tlssNrStockHold = false;    // 车端正在发，补发让位
static volatile uint32_t tlssNrStockSeqAtEnd = 0;
static volatile uint32_t tlssNrLastBusMs = 0;    // CAN B 最近一次有新报文的时刻

// 统计
static volatile uint32_t tlssNrStockRx = 0;      // 车端 0x331 帧数
static volatile uint32_t tlssNrStockMs = 0;      // 最近一次车端 0x331 时刻
static volatile uint32_t tlssNrShapeSkip = 0;    // 非 6 字节的 0x331（不缓存不改写）
static volatile uint32_t tlssNrWakeRearms = 0;   // 「车机重启」触发的重开窗次数（页面字段）
static volatile uint32_t tlssNrReplayOk = 0;
static volatile uint32_t tlssNrReplayFail = 0;
static volatile uint32_t tlssNrReplayBusy = 0;
static volatile uint32_t tlssNrReplaySkip = 0;
static volatile uint32_t tlssNrStockYield = 0;   // 因车端在发而让位的周期数
static volatile uint32_t tlssNrEchoOk = 0;       // 读改重发成功
static volatile uint32_t tlssNrEchoFail = 0;
static volatile uint32_t tlssNrEchoAlready = 0;  // 车端已是恢复值，跳过
static volatile uint32_t tlssNrEchoBusy = 0;     // 锁忙 / 队列满（让位，不是失败）
static volatile uint32_t tlssNrEchoGated = 0;    // 发送条件未满足
static volatile uint32_t tlssNrLastReplayMs = 0;
static volatile int16_t tlssNrLastErr = 0;      // esp_err_t 用 int16_t，int8_t 会截断

// ── 车型能力 ─────────────────────────────────────────────────
// 与 v3.29.3 的 vehicleProfileTlsscRestoreSupported() 同义：
// 只有 Standard 3/Y 的 Body+Chassis 拓扑（CAN B = Chassis）支持；
// Model Y L 的 0x331 语义未经确认，明确排除。
static bool tlssNrProfileSupported() {
  return activeCanBIsChassis() && !activeProfileIsYl();
}

// 动作前提：两个开关都开着 + 车型受支持。少一个都直接返回。
static bool tlssNrPrereq() {
  return tlssNrBanned && tlssNrRestore && tlssNrProfileSupported();
}

// ── 从旧固件迁移开关状态 ─────────────────────────────────────
// 3.29.3 / No-Reboot 把这两个开关放在 features/cfg3282 的 byte2(被封) 与
// byte4(恢复)，另有同名标量 banned / tlRestore 兜底。上游 3.35.x 把这两格
// 标成 retired 并写零，所以升级后必须迁一次，否则用户要从头再点一遍。
// 只在 tlsscnr 里还没有这两个键时执行一次。
static void tlssNrMigrateFromLegacy() {
  Preferences probe;
  if (!probe.begin(TLSS_NR_NS, true)) return;
  const bool fresh = !probe.isKey(TLSS_NR_KEY_BAN) && !probe.isKey(TLSS_NR_KEY_REST);
  probe.end();
  if (!fresh) return;

  bool banned = false, restore = false, readAnything = false;
  Preferences f;
  if (f.begin("features", true)) {
    uint8_t bytes[14] = {};
    const size_t len = f.getBytesLength("cfg3282");
    if (len == sizeof(bytes) && f.getBytes("cfg3282", bytes, sizeof(bytes)) == sizeof(bytes)) {
      if (bytes[0] == 1u) {
        banned = bytes[2] != 0u;
        restore = bytes[4] != 0u;
        readAnything = true;
      }
    } else if (f.isKey("banned") || f.isKey("tlRestore")) {
      banned = f.getBool("banned", false);
      restore = f.getBool("tlRestore", false);
      readAnything = true;
    }
    f.end();
  }
  if (!readAnything) return;
  // 迁移只搬运状态，不激活任何新东西：免重启仍是用户自己原来的选择（默认开）。
  Preferences p;
  if (!p.begin(TLSS_NR_NS, false)) return;
  (void)p.putBool(TLSS_NR_KEY_BAN, banned);
  (void)p.putBool(TLSS_NR_KEY_REST, restore);
  p.end();
}

static int8_t tlssNrNib(char c) {
  if (c >= '0' && c <= '9') return (int8_t)(c - '0');
  if (c >= 'a' && c <= 'f') return (int8_t)(c - 'a' + 10);
  if (c >= 'A' && c <= 'F') return (int8_t)(c - 'A' + 10);
  return -1;
}

// ── NVS ─────────────────────────────────────────────────────
static void tlssNrLoad() {
  tlssNrMigrateFromLegacy();

  const esp_reset_reason_t rr = esp_reset_reason();
  tlssNrResetReason = (uint8_t)rr;
  tlssNrPowerOnBoot = (rr == ESP_RST_POWERON || rr == ESP_RST_BROWNOUT);
  // 断电上电 = 刚经历过安静，第一帧车端报文即视为唤醒。
  // 软件重启 / OTA / 看门狗不算：车可能一直醒着，不能补发。
  tlssNrAsleep = tlssNrPowerOnBoot;

  Preferences p;
  if (!p.begin(TLSS_NR_NS, true)) return;
  tlssNrEnabled = p.getBool(TLSS_NR_KEY_ON, true);
  tlssNrBanned = p.getBool(TLSS_NR_KEY_BAN, false);
  tlssNrRestore = p.getBool(TLSS_NR_KEY_REST, false);
  const String hex = p.getString(TLSS_NR_KEY_HEX6, "");
  const bool legacy = p.isKey(TLSS_NR_KEY_HEX_LEGACY);
  p.end();

  // norestart2 的 8 字节缓存长度与原车不符，直接删掉，升级后第一次唤醒不补发，
  // 等车端发一次 0x331 重新建立 6 字节缓存。
  if (legacy) {
    Preferences w;
    if (w.begin(TLSS_NR_NS, false)) { w.remove(TLSS_NR_KEY_HEX_LEGACY); w.end(); }
  }

  if (hex.length() != (size_t)(TLSS_NR_DLC * 2)) return;
  uint8_t buf[TLSS_NR_DLC] = {};
  for (uint8_t i = 0; i < TLSS_NR_DLC; i++) {
    const int8_t a = tlssNrNib(hex[i * 2]), b = tlssNrNib(hex[i * 2 + 1]);
    if (a < 0 || b < 0) return;
    buf[i] = (uint8_t)((a << 4) | b);
  }
  if ((buf[0] & 0x3FU) != TLSS_NR_SELF_DRIVING_BITS) return;
  memcpy(tlssNrFrame, buf, sizeof(buf));
  tlssNrFrameValid = true;
  tlssNrPersisted = true;   // 已从 NVS 读回，本轮不必再写同一条
}

// loop() 调用：把 CAN 任务标记的新缓存写进 NVS，每个上电周期最多一次
// （0x331 的计数器每帧都变，逐帧落盘会把 flash 写废）。
static void tlssNrService() {
  if (!tlssNrPersistPending || tlssNrPersisted) return;
  if (!tlssNrEnabled) return;
  uint8_t buf[TLSS_NR_DLC];
  portENTER_CRITICAL(&tlssNrMux);
  memcpy(buf, tlssNrFrame, sizeof(buf));
  tlssNrPersistPending = false;
  portEXIT_CRITICAL(&tlssNrMux);
  char hex[TLSS_NR_DLC * 2 + 1];
  for (uint8_t i = 0; i < TLSS_NR_DLC; i++) snprintf(hex + i * 2, 3, "%02X", buf[i]);
  hex[TLSS_NR_DLC * 2] = '\0';
  Preferences p;
  if (!p.begin(TLSS_NR_NS, false)) return;
  const size_t n = p.putString(TLSS_NR_KEY_HEX6, hex);
  p.end();
  if (n > 0) tlssNrPersisted = true;
}

static bool tlssNrPersistFlag(const char *key, bool value) {
  Preferences p;
  if (!p.begin(TLSS_NR_NS, false)) return false;
  const size_t n = p.putBool(key, value);
  p.end();
  return n > 0;
}

// ── 发送：单次持锁读 epoch → 判 TX 屏障 → 入队 ────────────────
// 与 canTxTwaiTransmitWithMaskTagged() 同构，但把结果细分成四种，
// 让「让位」不被误记成「失败」。
static TlssNrTxResult tlssNrTransmit(const twai_message_t &msg) {
  if (canTxAdministrativeHold) return TLSS_NR_TX_GATED;
  if (!canTxBarrierMutex || xSemaphoreTake(canTxBarrierMutex, 0) != pdTRUE)
    return TLSS_NR_TX_BUSY;

  esp_err_t err = ESP_ERR_INVALID_STATE;
  // epoch 在锁内读取：任何一帧入队都不会与 epoch 失效交叉。
  const uint32_t epoch = canTxBarrierState.epoch;
  if (!canTxAdministrativeHold && twaiReady && epoch != 0u &&
      canTxBarrierAllowsMaskedPure(canTxBarrierState, epoch, CAN_TX_FRESH_BOTH))
    err = p4CanSendB(&msg, 0, CAN_TX_TRACE_SOURCE_TLSSC);

  xSemaphoreGive(canTxBarrierMutex);
  canBTraceRecordTx(&msg, err, CAN_TX_TRACE_SOURCE_TLSSC);
  tlssNrLastErr = (int16_t)err;

  if (err == ESP_OK) return TLSS_NR_TX_OK;
  if (err == ESP_ERR_TIMEOUT) return TLSS_NR_TX_BUSY;      // 队列满/锁节奏
  if (err == ESP_ERR_INVALID_STATE) return TLSS_NR_TX_GATED;
  return TLSS_NR_TX_FAIL;
}

// ── 车端 0x331 观察（CAN B 分发表调用）─────────────────────
// 三件事：①记录「车确实在自己发」；②缓存补丁后的 6 字节载荷（只标记落盘，
// 不在 CAN 任务里写 NVS）；③开关都开着时读-改-重发一份。
static void tlsscNrObserve331(const twai_message_t &f) {
  if (!tlssNrProfileSupported()) return;   // YL / 非 Chassis 拓扑：不缓存也不补发
  if (f.extd || f.rtr || f.identifier != TLSS_NR_ID) return;
  if (f.data_length_code < 1u) return;

  const uint32_t now = (uint32_t)millis();
  tlssNrStockRx++;
  tlssNrStockMs = now ? now : 1u;
  // 车端 DAS 已经在发配置：补发先让位（不结束窗口）。
  // 旧实现一旦车端开口就把窗口关掉，之后同一上电周期内车机再重启就再也没有补发，
  // 车机读到「封禁」配置又重启一次 —— 这正是挂 P 档反复黑屏重启的来源。
  tlssNrStockHold = true;

  if (f.data_length_code != TLSS_NR_DLC) {
    // 形状不对（不是 6 字节）：不缓存、不改写、不补发。
    tlssNrShapeSkip++;
    return;
  }

  uint8_t patched[TLSS_NR_DLC];
  memcpy(patched, f.data, TLSS_NR_DLC);
  patched[0] = (uint8_t)((patched[0] & 0xC0U) | TLSS_NR_SELF_DRIVING_BITS);

  portENTER_CRITICAL(&tlssNrMux);
  const bool changed = !tlssNrFrameValid || memcmp(tlssNrFrame, patched, TLSS_NR_DLC) != 0;
  if (changed) {
    memcpy(tlssNrFrame, patched, TLSS_NR_DLC);
    tlssNrFrameValid = true;
    if (!tlssNrPersisted) tlssNrPersistPending = true;   // 交给 loop() 落盘
  }
  portEXIT_CRITICAL(&tlssNrMux);

  // 读-改-重发：只在两个开关都开着、且车型受支持时动作。
  if (!tlssNrBanned || !tlssNrRestore) return;
  if (canUsbPassive()) { tlssNrEchoGated++; return; }
  // 车端 byte0 低 6 位已经是 0x1B：不再重复发一份，总线上的 0x331 不翻倍。
  if (patched[0] == f.data[0]) { tlssNrEchoAlready++; return; }
  if (!twaiNonSummonAdmissionOpen()) { tlssNrEchoGated++; return; }

  twai_message_t out = f;
  out.flags = 0;
  memcpy(out.data, patched, TLSS_NR_DLC);
  out.data_length_code = TLSS_NR_DLC;
  const TlssNrTxResult r = tlssNrTransmit(out);
  if (r == TLSS_NR_TX_OK) tlssNrEchoOk++;
  else if (r == TLSS_NR_TX_FAIL) tlssNrEchoFail++;
  else if (r == TLSS_NR_TX_BUSY) tlssNrEchoBusy++;
  else tlssNrEchoGated++;
}

// ── 窗口开关 ─────────────────────────────────────────────────
static void tlssNrArm(uint8_t reason, uint32_t now) {
  tlssNrArmReason = reason;
  if (tlssNrWindows < 0xFFu) tlssNrWindows++;
  if (reason == TLSS_NR_ARM_REARM && tlssNrWakeRearms != 0xFFFFFFFFu) tlssNrWakeRearms++;
  tlssNrStockHold = false;
  tlssNrBootEligible = true;
  tlssNrWindowDone = false;
  tlssNrEndReason = TLSS_NR_END_NONE;
  tlssNrBurst = 0;
  tlssNrLastReplayMs = 0;
  tlssNrArmedMs = now ? now : 1u;
  tlssNrWindowActive = true;
}

static void tlssNrEnd(uint8_t reason) {
  if (!tlssNrWindowActive) return;
  tlssNrWindowActive = false;
  tlssNrWindowDone = true;
  tlssNrEndReason = reason;
  tlssNrStockHold = false;
  // 记下「窗口结束时车端已经发过多少帧」，诊断用。
  tlssNrStockSeqAtEnd = tlssNrStockRx;
}

// ── 休眠 / 唤醒检测 ───────────────────────────────────────────
// 返回本 tick CAN B 是否有新报文。
static bool tlssNrTrackBus(uint32_t now) {
  const uint8_t bus = p4CanBusB();
  if (!p4CanOnline[bus] || !p4CanHandles[bus]) {
    tlssNrLastTickMs = 0;
    tlssNrQuietSinceMs = 0;
    return false;
  }
  const uint32_t cnt = __atomic_load_n(&p4CanRxCount[bus], __ATOMIC_RELAXED);
  // 任务刚恢复或首次运行：之前没在看总线，安静计时从现在重来。
  if (tlssNrLastTickMs == 0 || (uint32_t)(now - tlssNrLastTickMs) > TLSS_NR_TICK_GAP_MS) {
    tlssNrLastRxCount = cnt;
    tlssNrQuietSinceMs = now ? now : 1u;
    tlssNrLastTickMs = now ? now : 1u;
    return false;
  }
  tlssNrLastTickMs = now ? now : 1u;

  if (cnt != tlssNrLastRxCount) {
    tlssNrLastRxCount = cnt;
    tlssNrQuietSinceMs = 0;
    tlssNrLastBusMs = now ? now : 1u;
    if (tlssNrAsleep) {
      tlssNrAsleep = false;
      tlssNrWakeCount++;
      // 同一批报文里车端 0x331 已经先到：DAS 已在发配置，不需要补。
      const bool stockSeen = tlssNrStockMs && (uint32_t)(now - tlssNrStockMs) < TLSS_NR_SLEEP_MS;
      if (tlssNrEnabled && tlssNrPrereq() && !stockSeen)
        tlssNrArm(tlssNrWakeCount == 1u && tlssNrPowerOnBoot ? TLSS_NR_ARM_POWERON
                                                            : TLSS_NR_ARM_WAKE, now);
    }
    return true;
  }
  if (tlssNrQuietSinceMs == 0) tlssNrQuietSinceMs = now ? now : 1u;
  const uint32_t quiet = (uint32_t)(now - tlssNrQuietSinceMs);
  if (tlssNrWindowActive && quiet >= TLSS_NR_DEAD_MS) tlssNrEnd(TLSS_NR_END_BUS_QUIET);
  if (!tlssNrAsleep && quiet >= TLSS_NR_SLEEP_MS) tlssNrAsleep = true;
  return false;
}

// 窗口结束后，若 0x331 长时间静默（车机又重启了），有界地重开一次窗口。
// 上限 TLSS_NR_MAX_WINDOWS：任何上电周期都不会无限期往总线上写 0x331。
static void tlssNrMaybeRearm(uint32_t now) {
  if (!tlssNrEnabled || !tlssNrPrereq()) return;
  if (!tlssNrFrameValid) return;
  if (tlssNrWindows >= TLSS_NR_MAX_WINDOWS) return;
  // 车端 0x331 至少要见过一次（否则没有可补发的形状）。
  if (tlssNrStockRx == 0u) return;
  // 总线必须是活的：车辆休眠时安静，不能往睡着的总线补发。
  if (tlssNrLastBusMs == 0u || (uint32_t)(now - tlssNrLastBusMs) > TLSS_NR_BUS_ALIVE_MS) return;
  // 0x331 静默够久 = 车机重启过 / 正在重启，这时补发正好赶在它读配置之前。
  if (tlssNrStockMs == 0u || (uint32_t)(now - tlssNrStockMs) < TLSS_NR_REARM_GAP_MS) return;
  tlssNrArm(TLSS_NR_ARM_REARM, now);
}

// ── 周期补发（独立任务，100 ms 一次）─────────────────────────
static void tlsscNrTick() {
  const uint32_t now = (uint32_t)millis();
  tlssNrTrackBus(now);

  if (!tlssNrWindowActive) {
    tlssNrMaybeRearm(now);
    return;
  }
  if (!tlssNrEnabled || !tlssNrPrereq()) { tlssNrEnd(TLSS_NR_END_DISABLED); return; }
  if ((uint32_t)(now - tlssNrArmedMs) > TLSS_NR_WINDOW_MS) { tlssNrEnd(TLSS_NR_END_TIMEOUT); return; }
  if (tlssNrBurst >= TLSS_NR_MAX_FRAMES) { tlssNrEnd(TLSS_NR_END_MAX); return; }
  if (!tlssNrFrameValid) { tlssNrReplaySkip++; return; }

  // 车端在发就让位：只在 0x331 静默够久时才补发，绝不和真帧交替注入。
  // （norestart2 只在「2 秒内有帧」时让位，原车帧间隔大于 2 秒就会变成交替发。）
  if (tlssNrStockMs && (uint32_t)(now - tlssNrStockMs) < TLSS_NR_STOCK_QUIET_MS) {
    tlssNrStockHold = true;
    tlssNrStockYield++;
    return;
  }
  tlssNrStockHold = false;
  if (!twaiReady || canTxAdministrativeHold || canUsbPassive()) return;
  if (tlssNrLastReplayMs && (uint32_t)(now - tlssNrLastReplayMs) < TLSS_NR_PERIOD_MS) return;
  if (!twaiNonSummonAdmissionOpen()) { tlssNrReplaySkip++; return; }
  // 上面几条检查之间车端帧可能刚到，发送前再确认一次。
  if (tlssNrStockMs && (uint32_t)(now - tlssNrStockMs) < TLSS_NR_STOCK_QUIET_MS) {
    tlssNrStockHold = true;
    tlssNrStockYield++;
    return;
  }

  twai_message_t out = {};
  out.identifier = TLSS_NR_ID;
  out.extd = 0;
  out.rtr = 0;
  out.flags = 0;
  out.data_length_code = TLSS_NR_DLC;
  portENTER_CRITICAL(&tlssNrMux);
  memcpy(out.data, tlssNrFrame, TLSS_NR_DLC);
  portEXIT_CRITICAL(&tlssNrMux);

  const TlssNrTxResult r = tlssNrTransmit(out);
  if (r == TLSS_NR_TX_BUSY) {
    // 屏障锁被别的注入占用（灯光 5 ms 任务 / AP / 维护）：
    // 让位，不推进节流时间戳、不计 burst，下个周期自然重试。
    tlssNrReplayBusy++;
    return;
  }
  if (r == TLSS_NR_TX_GATED) { tlssNrReplaySkip++; return; }

  tlssNrLastReplayMs = now ? now : 1u;
  tlssNrBurst++;
  if (r == TLSS_NR_TX_OK) tlssNrReplayOk++;
  else tlssNrReplayFail++;
}

static void tlsscNrTask(void *) {
  for (;;) {
    tlsscNrTick();
    vTaskDelay(pdMS_TO_TICKS(TLSS_NR_PERIOD_MS));
  }
}

// ── 开关写入 ─────────────────────────────────────────────────
// 打开开关**不会**立刻开窗：向已唤醒的车机连写 0x331 正是重启的诱因。
// 补发只在下一次车辆唤醒（或车机重启被检测到）时进行。
static bool tlssNrSet(const char *key, bool value, const char *&note) {
  note = "applied";
  if (!key) { note = "bad-key"; return false; }
  const bool isOn = strcmp(key, "on") == 0;
  const bool isBan = strcmp(key, "banned") == 0;
  const bool isRes = strcmp(key, "restore") == 0;
  if (!isOn && !isBan && !isRes) { note = "bad-key"; return false; }
  // YL / 非 Chassis 拓扑上没有 0x331 的已验证路径，直接拒绝，避免写出
  // 「开着但永远不生效」的状态。
  if ((isBan || isRes) && !tlssNrProfileSupported()) {
    note = "profile-unsupported";
    return false;
  }

  const char *nvsKey = isOn ? TLSS_NR_KEY_ON : (isBan ? TLSS_NR_KEY_BAN : TLSS_NR_KEY_REST);
  if (!tlssNrPersistFlag(nvsKey, value)) { note = "nvs-write-failed"; return false; }

  if (isOn) tlssNrEnabled = value;
  else if (isBan) tlssNrBanned = value;
  else tlssNrRestore = value;

  if (isOn && !value) tlssNrEnd(TLSS_NR_END_DISABLED);   // 关闭立刻收手
  if (isOn && value && tlssNrFrameValid && !tlssNrPersisted) tlssNrPersistPending = true;
  return true;
}

static bool tlssNrClearCache(const char *&note) {
  note = "cleared";
  Preferences p;
  if (!p.begin(TLSS_NR_NS, false)) { note = "nvs-open-failed"; return false; }
  const size_t n = p.remove(TLSS_NR_KEY_HEX6);
  p.end();
  portENTER_CRITICAL(&tlssNrMux);
  memset(tlssNrFrame, 0, sizeof(tlssNrFrame));
  tlssNrFrameValid = false;
  tlssNrPersisted = false;
  tlssNrPersistPending = false;
  portEXIT_CRITICAL(&tlssNrMux);
  tlssNrBurst = 0;
  tlssNrEnd(TLSS_NR_END_DISABLED);
  if (n == 0) { note = "nothing-to-clear"; return true; }
  return true;
}

static const char *tlssNrArmName(uint8_t r) {
  switch (r) {
    case TLSS_NR_ARM_POWERON: return "poweron";
    case TLSS_NR_ARM_WAKE: return "wake";
    case TLSS_NR_ARM_REARM: return "rearm";
    default: return "none";
  }
}
static const char *tlssNrEndName(uint8_t r) {
  switch (r) {
    case TLSS_NR_END_TIMEOUT: return "timeout";
    case TLSS_NR_END_MAX: return "max-frames";
    case TLSS_NR_END_DISABLED: return "disabled";
    case TLSS_NR_END_BUS_QUIET: return "bus-quiet";
    default: return "";
  }
}

// ── 状态 JSON ────────────────────────────────────────────────
static String tlsscNrStatusJson() {
  const uint32_t now = (uint32_t)millis();
  const bool profileOk = tlssNrProfileSupported();
  const bool prereq = tlssNrPrereq();

  uint8_t buf[TLSS_NR_DLC];
  portENTER_CRITICAL(&tlssNrMux);
  memcpy(buf, tlssNrFrame, sizeof(buf));
  const bool valid = tlssNrFrameValid;
  portEXIT_CRITICAL(&tlssNrMux);

  String j = "{";
  j += "\"version\":3";
  j += ",\"enabled\":"; j += tlssNrEnabled ? "true" : "false";
  j += ",\"banned\":";  j += tlssNrBanned ? "true" : "false";
  j += ",\"restore\":"; j += tlssNrRestore ? "true" : "false";
  j += ",\"profileOk\":"; j += profileOk ? "true" : "false";
  j += ",\"prereq\":";  j += prereq ? "true" : "false";
  j += ",\"cacheValid\":"; j += valid ? "true" : "false";
  j += ",\"cacheLen\":"; j += String(valid ? (unsigned)TLSS_NR_DLC : 0u);
  j += ",\"cacheHex\":\"";
  if (valid) for (uint8_t i = 0; i < TLSS_NR_DLC; i++) {
    char b[3];
    snprintf(b, sizeof(b), "%02X", buf[i]);
    j += b;
  }
  j += "\",\"persisted\":"; j += tlssNrPersisted ? "true" : "false";
  j += ",\"stockRx\":";   j += String((unsigned long)tlssNrStockRx);
  j += ",\"stockMs\":";   j += String((unsigned long)tlssNrStockMs);
  j += ",\"shapeSkip\":"; j += String((unsigned long)tlssNrShapeSkip);
  j += ",\"replayOk\":";    j += String((unsigned long)tlssNrReplayOk);
  j += ",\"replayFail\":";  j += String((unsigned long)tlssNrReplayFail);
  j += ",\"replayBusy\":";  j += String((unsigned long)tlssNrReplayBusy);
  j += ",\"replaySkip\":";  j += String((unsigned long)tlssNrReplaySkip);
  j += ",\"stockYield\":";  j += String((unsigned long)tlssNrStockYield);
  j += ",\"echoOk\":";      j += String((unsigned long)tlssNrEchoOk);
  j += ",\"echoFail\":";    j += String((unsigned long)tlssNrEchoFail);
  j += ",\"echoAlready\":"; j += String((unsigned long)tlssNrEchoAlready);
  j += ",\"echoBusy\":";    j += String((unsigned long)tlssNrEchoBusy);
  j += ",\"echoGated\":";   j += String((unsigned long)tlssNrEchoGated);
  j += ",\"burst\":";       j += String((unsigned)tlssNrBurst);
  j += ",\"windows\":";     j += String((unsigned)tlssNrWindows);
  j += ",\"wakeRearms\":";  j += String((unsigned long)tlssNrWakeRearms);
  j += ",\"wakeCount\":";   j += String((unsigned long)tlssNrWakeCount);
  j += ",\"windowActive\":"; j += tlssNrWindowActive ? "true" : "false";
  j += ",\"windowDone\":";   j += tlssNrWindowDone ? "true" : "false";
  j += ",\"bootEligible\":"; j += tlssNrBootEligible ? "true" : "false";
  j += ",\"stockHold\":";    j += tlssNrStockHold ? "true" : "false";
  j += ",\"asleep\":";       j += tlssNrAsleep ? "true" : "false";
  j += ",\"powerOnBoot\":";  j += tlssNrPowerOnBoot ? "true" : "false";
  j += ",\"resetReason\":";  j += String((unsigned)tlssNrResetReason);
  j += ",\"armReason\":\"";  j += tlssNrArmName(tlssNrArmReason);
  j += "\",\"endReason\":\""; j += tlssNrEndName(tlssNrEndReason);
  j += "\",\"lastMs\":";      j += String((unsigned long)tlssNrLastReplayMs);
  j += ",\"lastErr\":";     j += String((int)tlssNrLastErr);
  j += ",\"lastErrName\":\"";
  switch ((uint16_t)tlssNrLastErr) {
    case 0:     j += "OK"; break;
    case 0x107: j += "TX-busy"; break;
    case 0x103: j += "gate-closed"; break;
    case 0x10B: j += "send-failed"; break;
    default:    j += "other"; break;
  }
  j += "\"";
  // 窗口剩余秒数：页面据此显示「补发中 12s / 已结束」。
  uint32_t left = 0;
  if (tlssNrWindowActive && (uint32_t)(now - tlssNrArmedMs) <= TLSS_NR_WINDOW_MS)
    left = (TLSS_NR_WINDOW_MS - (uint32_t)(now - tlssNrArmedMs)) / 1000u;
  j += ",\"windowLeft\":"; j += String((unsigned long)left);
  j += ",\"windowMs\":";   j += String((unsigned long)TLSS_NR_WINDOW_MS);
  j += ",\"maxFrames\":";  j += String((unsigned)TLSS_NR_MAX_FRAMES);
  j += ",\"maxWindows\":"; j += String((unsigned)TLSS_NR_MAX_WINDOWS);
  j += ",\"epoch\":\"";    j += canTxEpochSnapshot() ? "live" : "boot";
  j += "\"}";
  return j;
}
