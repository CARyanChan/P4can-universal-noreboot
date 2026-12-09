// ─────────────────────────────────────────────────────────────
// TLSSC 免重启（TLSSC anti-restart）—— 「更多功能」里的一个独立开关
//
// 本版（nr3）把 Kaiser-DMr/p4can-firmware-ban-reboot-fix 的免重启修复
// （eapnr3 → eapnr5/7）落到本模块上，只替换「补发」这条路的
// 开窗 / 让位 / 收尾规则。开关、NVS 命名空间（feifan）、eapNrOn 键、
// feifanEapNrLoad/Set/Observe331/Tick/ConfigJson 接口与页面字段全部不变。
//
// 要解决的问题
// ------------
// TLSSC 恢复（vehicle_logic.h 的 doInjectTlsscRestore）只做一件事：
// 收到车自己发的 0x331 DAS_autopilotConfig → 把 byte0 低 6 位改成
// 0x1B（SELF_DRIVING）→ 原帧照发 + 我们再补一份改过的。
//
// 这是「车发一帧、我们改一帧」的旁路改写，不是主动造帧。而车机（MCU）
// 只在自己启动时读一次 DAS 配置并锁存：如果那一刻总线上还没有被改过的
// 0x331，车机就锁存「封禁」，随即自行重启去重读 —— 挂 P 档时就是反复黑屏。
//
// 上一版（nr2）为什么还会重启
// ----------------------------
//   1) 缓存按 8 字节落盘、补发也按 8 字节发，而原车 0x331 是 6 字节。
//      断电重启后从 NVS 读回的缓存长度永远是 8 —— 总线上出现 DLC 不一致的 0x331。
//   2) P4 一上电就开 60 s 窗口，不管车睡没睡：向休眠总线 10 Hz 连发 60 s，
//      会唤醒 / 拖住整车网络。
//   3) 让位门槛只有 2 s：原车 0x331 间隔大于 2 s 时，总线上变成
//      「真帧 / 10 帧补发 / 真帧」的交替注入，正是车机重启的已知诱因。
//   4) 运行中点开开关会立刻重开窗口（eapNrArmedMs=0 / burst=0 / stockMs=0），
//      等于向已唤醒的车机连写 0x331。
//   5) 窗口 60 s 到期后就没有补发了：车机之后任何一次自行重启都回到封禁循环。
//   6) 缓存写 NVS 发生在 CAN 任务里（观察 0x331 时直接落盘），会阻塞收帧。
//
// 本版的规则（对齐 eapnr5 / eapnr7）
// ----------------------------------
//   1) 缓存固定 6 字节；启动时删除 8 字节旧缓存。
//   2) 开窗只在「车辆刚从休眠或断电醒来」：
//        · CAN B 总线安静 ≥ 10 s 之后出现第一帧报文；
//        · P4 断电上电（POWERON / BROWNOUT）视为刚经历过安静；
//        · 软件重启 / OTA / 看门狗 / 运行中切换开关都不会开窗。
//   3) 车端出现 0x331 只**让位不结束**窗口；0x331 静默 6 s 才恢复补发，
//      绝不与真帧交替。
//   4) 结束条件：60 s / 600 帧 / 总线再次安静 1 s / 关闭开关，任一即停。
//   5) 窗口结束后，0x331 静默 6 s 且总线 1 s 内有报文（车醒着）→ 有界重开，
//      每个上电周期最多 3 次。不向休眠总线补发。
//   6) 缓存写 NVS 放到 loop()，不在 CAN 任务里阻塞。
//
// 边界与安全
// ----------
//   · 只在「被封车辆」+「TLSSC 恢复」都打开时才动作。少了任何一个都
//     直接返回，绝不替用户决定去改 DAS 配置。
//   · 只走 CAN B（chassis / VH），与 0x331 的原生路由一致；Model Y L 不补发。
//   · 过和普通注入一样的闸门：TX 屏障、管理员挂起、USB 被动、epoch。
//   · 没有缓存帧（首次使用）时什么都不发，页面显示「等待首帧」。
//   · 所有发送失败只计数，不阻断 CAN 任务。
// ─────────────────────────────────────────────────────────────
#pragma once

#define FEIFAN_EAP_NR_NS          "feifan"   // 与 feifan_api.h 同一个命名空间
// v3.29.3-nr2 起默认开启。换新 key 让旧版（默认关闭、NVS 里存过 eapNr=0）
// 升级后也拿到「开启」这个新默认；用户之后在页面里关闭仍会正常持久化。
#define FEIFAN_EAP_NR_KEY_ON      "eapNrOn"  // 开关本身（跨上电保持）
#define FEIFAN_EAP_NR_KEY_HEX6    "eapHex6"  // 缓存的 0x331 载荷：12 字符 hex = 6 字节
#define FEIFAN_EAP_NR_KEY_HEX_OLD "eapHex"   // nr2 写的 8 字节缓存，长度错误，启动时删除

#define FEIFAN_EAP_NR_DLC              6u     // 原车 0x331 固定 6 字节
#define FEIFAN_EAP_NR_WINDOW_MS    60000u     // 单次补发窗口
#define FEIFAN_EAP_NR_PERIOD_MS      100u     // 补发周期 = 10 Hz
#define FEIFAN_EAP_NR_MAX_FRAMES     600u     // 单窗口最多补发帧数
#define FEIFAN_EAP_NR_STOCK_QUIET_MS 6000u    // 车端 0x331 静默这么久才恢复补发
#define FEIFAN_EAP_NR_REARM_GAP_MS   6000u    // 窗口结束后 0x331 静默这么久 = 车机重启过
#define FEIFAN_EAP_NR_MAX_WINDOWS       3u    // 每个上电周期最多开窗次数（含首次）
#define FEIFAN_EAP_NR_BUS_ALIVE_MS   1000u    // 总线 1 s 内有报文才算「车醒着」
#define FEIFAN_EAP_NR_SLEEP_MS      10000u    // CAN B 安静这么久视为车辆休眠
#define FEIFAN_EAP_NR_DEAD_MS        1000u    // 窗口内总线安静这么久就停发
#define FEIFAN_EAP_NR_TICK_GAP_MS     500u    // tick 间隔超过它说明 CAN 任务暂停过，安静计时作废

// 开窗原因
enum : uint8_t {
  EAP_NR_ARM_NONE = 0, EAP_NR_ARM_POWERON = 1, EAP_NR_ARM_WAKE = 2, EAP_NR_ARM_REARM = 3,
};
// 结束原因
enum : uint8_t {
  EAP_NR_END_NONE = 0, EAP_NR_END_TIMEOUT = 2, EAP_NR_END_MAX = 3,
  EAP_NR_END_DISABLED = 4, EAP_NR_END_BUS_QUIET = 5,
};

static portMUX_TYPE eapNrMux = portMUX_INITIALIZER_UNLOCKED;

static volatile bool eapNrEnabled = true;       // 开关（NVS 持久化，默认开启）
static uint8_t eapNrFrame[FEIFAN_EAP_NR_DLC] = {};   // 缓存的那条 0x331（已补丁，固定 6 字节）
static volatile uint8_t eapNrFrameLen = 0;
static volatile bool eapNrFrameValid = false;
static volatile bool eapNrPersisted = false;    // 本轮上电是否已写过 NVS
static volatile bool eapNrPersistPending = false;  // CAN 任务标记，loop() 落盘

// 休眠 / 唤醒检测（只在 CAN B 任务里读写）
static bool eapNrPowerOnBoot = false;
static bool eapNrAsleep = false;
static uint32_t eapNrQuietSinceMs = 0;
static uint32_t eapNrLastTickMs = 0;
static uint32_t eapNrLastRxCount = 0;
static uint8_t eapNrResetReason = 0;
static volatile uint32_t eapNrWakeCount = 0;

// 窗口
static volatile bool eapNrWindowActive = false;
static volatile bool eapNrWindowDone = false;
static volatile uint8_t eapNrArmReason = EAP_NR_ARM_NONE;
static volatile uint8_t eapNrEndReason = EAP_NR_END_NONE;
static volatile uint32_t eapNrArmedMs = 0;      // 窗口起点
static volatile uint16_t eapNrBurst = 0;        // 本轮已补发帧数
static volatile uint8_t eapNrWindows = 0;       // 本轮上电开过几次窗
static volatile bool eapNrStockHold = false;    // 车端正在发，补发让位
static volatile uint32_t eapNrLastBusMs = 0;    // CAN B 最近一次有新报文的时刻

// 统计
static volatile uint32_t eapNrStockRx = 0;      // 收到的车端 0x331 帧数
static volatile uint32_t eapNrStockMs = 0;      // 最近一次车端 0x331 的时刻
static volatile uint32_t eapNrShapeSkip = 0;    // 非 6 字节的 0x331（不缓存）
static volatile uint32_t eapNrReplayOk = 0;
static volatile uint32_t eapNrReplayFail = 0;
static volatile uint32_t eapNrReplayBusy = 0;   // TX 屏障锁被别的注入占用（让位，非真失败）
static volatile uint32_t eapNrReplaySkip = 0;   // 因门控/缺数据跳过的周期数
static volatile uint32_t eapNrStockYield = 0;   // 因车端在发而让位的周期数
static volatile uint32_t eapNrLastReplayMs = 0;
static volatile int16_t eapNrLastErr = 0;       // esp_err_t 高字节非零（如 TIMEOUT=0x107），int8_t 会截断

// 动作前提：两个开关都开着 + CAN B 是 Chassis + 不是 Model Y L。
static bool feifanEapNrPrereq() {
  return bannedCar && tlsscRestoreEnabled && activeCanBIsChassis() && !activeProfileIsYl();
}

// ── NVS ───────────────────────────────────────────────────────
static int8_t feifanEapNrNib(char c) {
  if (c >= '0' && c <= '9') return (int8_t)(c - '0');
  if (c >= 'a' && c <= 'f') return (int8_t)(c - 'a' + 10);
  if (c >= 'A' && c <= 'F') return (int8_t)(c - 'A' + 10);
  return -1;
}

static void feifanEapNrLoad() {
  const esp_reset_reason_t rr = esp_reset_reason();
  eapNrResetReason = (uint8_t)rr;
  eapNrPowerOnBoot = (rr == ESP_RST_POWERON || rr == ESP_RST_BROWNOUT);
  // 断电上电 = 刚经历过安静，第一帧车端报文即视为唤醒。
  // 软件重启 / OTA / 看门狗不算：车可能一直醒着，不能补发。
  eapNrAsleep = eapNrPowerOnBoot;

  Preferences p;
  if (!p.begin(FEIFAN_EAP_NR_NS, true)) return;
  eapNrEnabled = p.getBool(FEIFAN_EAP_NR_KEY_ON, true);
  const String hex = p.getString(FEIFAN_EAP_NR_KEY_HEX6, "");
  const bool legacy = p.isKey(FEIFAN_EAP_NR_KEY_HEX_OLD);
  p.end();

  // nr2 的 8 字节缓存长度与原车不符，直接删掉：升级后第一次唤醒不补发，
  // 等车端发一次 0x331 重新建立 6 字节缓存。
  if (legacy) {
    Preferences w;
    if (w.begin(FEIFAN_EAP_NR_NS, false)) { w.remove(FEIFAN_EAP_NR_KEY_HEX_OLD); w.end(); }
  }

  if (hex.length() != (size_t)(FEIFAN_EAP_NR_DLC * 2)) return;
  uint8_t buf[FEIFAN_EAP_NR_DLC] = {};
  for (uint8_t i = 0; i < FEIFAN_EAP_NR_DLC; i++) {
    const int8_t a = feifanEapNrNib(hex[i * 2]), b = feifanEapNrNib(hex[i * 2 + 1]);
    if (a < 0 || b < 0) return;
    buf[i] = (uint8_t)((a << 4) | b);
  }
  if ((buf[0] & 0x3FU) != 0x1BU) return;
  memcpy(eapNrFrame, buf, sizeof(buf));
  eapNrFrameLen = FEIFAN_EAP_NR_DLC;
  eapNrFrameValid = true;
  eapNrPersisted = true;   // 已从 NVS 读回，本轮不必再写同一条
}

// loop() 调用：把 CAN 任务标记的新缓存写进 NVS，每个上电周期最多一次
// （0x331 的计数器每帧都变，逐帧落盘会把 flash 写废）。
static void feifanEapNrService() {
  if (!eapNrPersistPending || eapNrPersisted) return;
  if (!eapNrEnabled) return;
  uint8_t buf[FEIFAN_EAP_NR_DLC];
  portENTER_CRITICAL(&eapNrMux);
  memcpy(buf, eapNrFrame, sizeof(buf));
  eapNrPersistPending = false;
  portEXIT_CRITICAL(&eapNrMux);
  char hex[FEIFAN_EAP_NR_DLC * 2 + 1];
  for (uint8_t i = 0; i < FEIFAN_EAP_NR_DLC; i++) snprintf(hex + i * 2, 3, "%02X", buf[i]);
  hex[FEIFAN_EAP_NR_DLC * 2] = '\0';
  Preferences p;
  if (!p.begin(FEIFAN_EAP_NR_NS, false)) return;
  const size_t n = p.putString(FEIFAN_EAP_NR_KEY_HEX6, hex);
  p.end();
  if (n > 0) eapNrPersisted = true;
}

// ── 窗口开关 ───────────────────────────────────────────────────
static void feifanEapNrArm(uint8_t reason, uint32_t now) {
  eapNrArmReason = reason;
  if (eapNrWindows < 0xFFu) eapNrWindows++;
  eapNrStockHold = false;
  eapNrWindowDone = false;
  eapNrEndReason = EAP_NR_END_NONE;
  eapNrBurst = 0;
  eapNrLastReplayMs = 0;
  eapNrArmedMs = now ? now : 1u;
  eapNrWindowActive = true;
}

static void feifanEapNrEnd(uint8_t reason) {
  if (!eapNrWindowActive) return;
  eapNrWindowActive = false;
  eapNrWindowDone = true;
  eapNrEndReason = reason;
  eapNrStockHold = false;
}

// ── 开关写入：落 NVS，重启后仍然是用户选的状态 ────────────────
// 这是「更多功能」里唯一一个跨上电保持的项 —— 它的全部意义就是
// 「以后每轮上电都不用人再点一次」，所以必须持久化。
//
// 打开开关**不会**立刻开窗：向已唤醒的车机连写 0x331 正是重启的诱因
// （nr2 在这里把 armedMs/burst/stockMs 清零，等于立刻重开 60 s 窗口）。
// 补发只在下一次车辆唤醒、或车机重启被检测到时进行。
static bool feifanEapNrSet(bool on, const char *&note) {
  note = "applied";
  Preferences p;
  if (!p.begin(FEIFAN_EAP_NR_NS, false)) {
    note = "nvs-open-failed";
    return false;
  }
  const size_t n = p.putBool(FEIFAN_EAP_NR_KEY_ON, on);
  p.end();
  if (n == 0) {
    note = "nvs-write-failed";
    return false;
  }
  eapNrEnabled = on;
  if (!on) feifanEapNrEnd(EAP_NR_END_DISABLED);   // 关闭立刻收手
  if (on && eapNrFrameValid && !eapNrPersisted) eapNrPersistPending = true;
  return true;
}

// ── 车端 0x331 观察：记录「车确实在自己发」，并缓存补丁后的载荷 ──
// 由 can_runtime.h 的 CAN B 分发表调用（紧跟在 doInjectTlsscRestore 之后）。
// 注意：开关关着也要缓存（只写 RAM）。否则用户第一次打开时会因为「还没有
// 缓存帧」而白等一轮上电；关着时缓存不发任何帧，没有副作用。
static void feifanEapNrObserve331(const twai_message_t &f) {
  if (f.extd || f.rtr || f.identifier != 0x331u) return;
  if (f.data_length_code < 1u) return;

  const uint32_t now = (uint32_t)millis();
  eapNrStockRx++;
  eapNrStockMs = now ? now : 1u;
  // 车端 DAS 已经在发配置：补发先让位（不结束窗口）。
  // 窗口若在这里被关掉，之后同一上电周期内车机再重启就再也没有补发，
  // 车机读到「封禁」配置又重启一次 —— 这正是挂 P 档反复黑屏重启的来源。
  eapNrStockHold = true;

  // 只缓存我们真正要用的形状：6 字节，byte0 高 2 位保留、低 6 位强制 SELF_DRIVING。
  if (f.data_length_code != FEIFAN_EAP_NR_DLC) {
    eapNrShapeSkip++;   // 形状不对：不缓存、不补发
    return;
  }
  uint8_t patched[FEIFAN_EAP_NR_DLC];
  memcpy(patched, f.data, FEIFAN_EAP_NR_DLC);
  patched[0] = (uint8_t)((patched[0] & 0xC0U) | 0x1BU);

  portENTER_CRITICAL(&eapNrMux);
  const bool changed = !eapNrFrameValid || memcmp(eapNrFrame, patched, FEIFAN_EAP_NR_DLC) != 0;
  if (changed) {
    memcpy(eapNrFrame, patched, FEIFAN_EAP_NR_DLC);
    eapNrFrameLen = FEIFAN_EAP_NR_DLC;
    eapNrFrameValid = true;
    if (!eapNrPersisted) eapNrPersistPending = true;   // 交给 loop() 落盘
  }
  portEXIT_CRITICAL(&eapNrMux);
}

// ── 休眠 / 唤醒检测 ───────────────────────────────────────────
// 返回本 tick CAN B 是否有新报文。
static bool feifanEapNrTrackBus(uint32_t now) {
  const uint8_t bus = p4CanBusB();
  if (!p4CanOnline[bus] || !p4CanHandles[bus]) {
    eapNrLastTickMs = 0;
    eapNrQuietSinceMs = 0;
    return false;
  }
  const uint32_t cnt = __atomic_load_n(&p4CanRxCount[bus], __ATOMIC_RELAXED);
  // CAN 任务刚恢复或首次运行：之前没在看总线，安静计时从现在重来。
  if (eapNrLastTickMs == 0 || (uint32_t)(now - eapNrLastTickMs) > FEIFAN_EAP_NR_TICK_GAP_MS) {
    eapNrLastRxCount = cnt;
    eapNrQuietSinceMs = now ? now : 1u;
    eapNrLastTickMs = now ? now : 1u;
    return false;
  }
  eapNrLastTickMs = now ? now : 1u;

  if (cnt != eapNrLastRxCount) {
    eapNrLastRxCount = cnt;
    eapNrQuietSinceMs = 0;
    eapNrLastBusMs = now ? now : 1u;
    if (eapNrAsleep) {
      eapNrAsleep = false;
      eapNrWakeCount++;
      // 同一批报文里车端 0x331 已经先到：DAS 已在发配置，不需要补。
      const bool stockSeen = eapNrStockMs && (uint32_t)(now - eapNrStockMs) < FEIFAN_EAP_NR_SLEEP_MS;
      if (eapNrEnabled && feifanEapNrPrereq() && !stockSeen)
        feifanEapNrArm(eapNrWakeCount == 1u && eapNrPowerOnBoot ? EAP_NR_ARM_POWERON
                                                                : EAP_NR_ARM_WAKE, now);
    }
    return true;
  }
  if (eapNrQuietSinceMs == 0) eapNrQuietSinceMs = now ? now : 1u;
  const uint32_t quiet = (uint32_t)(now - eapNrQuietSinceMs);
  if (eapNrWindowActive && quiet >= FEIFAN_EAP_NR_DEAD_MS) feifanEapNrEnd(EAP_NR_END_BUS_QUIET);
  if (!eapNrAsleep && quiet >= FEIFAN_EAP_NR_SLEEP_MS) eapNrAsleep = true;
  return false;
}

// 窗口结束后，若 0x331 长时间静默（车机又重启了），有界地重开一次窗口。
// 上限 FEIFAN_EAP_NR_MAX_WINDOWS：任何上电周期都不会无限期往总线上写 0x331。
static void feifanEapNrMaybeRearm(uint32_t now) {
  if (!eapNrEnabled || !feifanEapNrPrereq()) return;
  if (!eapNrFrameValid) return;
  if (eapNrWindows >= FEIFAN_EAP_NR_MAX_WINDOWS) return;
  // 车端 0x331 至少要见过一次（否则没有可补发的形状）。
  if (eapNrStockRx == 0u) return;
  // 总线必须是活的：车辆休眠时安静，不能往睡着的总线补发。
  if (eapNrLastBusMs == 0u || (uint32_t)(now - eapNrLastBusMs) > FEIFAN_EAP_NR_BUS_ALIVE_MS) return;
  // 0x331 静默够久 = 车机重启过 / 正在重启，这时补发正好赶在它读配置之前。
  if (eapNrStockMs == 0u || (uint32_t)(now - eapNrStockMs) < FEIFAN_EAP_NR_REARM_GAP_MS) return;
  feifanEapNrArm(EAP_NR_ARM_REARM, now);
}

// ── 周期性补发：由 CAN B 任务的 service 段调用 ─────────────────
static void feifanEapNrTick() {
  const uint32_t now = (uint32_t)millis();
  feifanEapNrTrackBus(now);

  if (!eapNrWindowActive) {
    feifanEapNrMaybeRearm(now);
    return;
  }
  if (!eapNrEnabled || !feifanEapNrPrereq()) { feifanEapNrEnd(EAP_NR_END_DISABLED); return; }
  if ((uint32_t)(now - eapNrArmedMs) > FEIFAN_EAP_NR_WINDOW_MS) { feifanEapNrEnd(EAP_NR_END_TIMEOUT); return; }
  if (eapNrBurst >= FEIFAN_EAP_NR_MAX_FRAMES) { feifanEapNrEnd(EAP_NR_END_MAX); return; }
  if (!eapNrFrameValid) { eapNrReplaySkip++; return; }
  if (!twaiReady || canTxAdministrativeHold || canUsbPassive()) return;

  // 车端在发就让位：只在 0x331 静默够久时才补发，绝不和真帧交替注入。
  // （nr2 只在「2 秒内有帧」时让位，原车帧间隔大于 2 秒就会变成交替发。）
  if (eapNrStockMs && (uint32_t)(now - eapNrStockMs) < FEIFAN_EAP_NR_STOCK_QUIET_MS) {
    eapNrStockHold = true;
    eapNrStockYield++;
    return;
  }
  eapNrStockHold = false;
  if (eapNrLastReplayMs && (uint32_t)(now - eapNrLastReplayMs) < FEIFAN_EAP_NR_PERIOD_MS)
    return;

  twai_message_t out = {};
  out.identifier = 0x331;
  out.extd = 0;
  out.rtr = 0;
  out.data_length_code = FEIFAN_EAP_NR_DLC;
  portENTER_CRITICAL(&eapNrMux);
  memcpy(out.data, eapNrFrame, FEIFAN_EAP_NR_DLC);
  portEXIT_CRITICAL(&eapNrMux);

  const uint32_t epoch = canTxEpochSnapshot();
  const esp_err_t err = canTxTwaiTransmit(&out, epoch);
  eapNrLastErr = (int16_t)err;
  if (err == ESP_ERR_TIMEOUT) {
    // TX 屏障锁被别的注入短暂占用（爆闪/AP/维护等），本周期让位。
    // 这不是「帧发不出去」：不推进节流时间戳、不计入 burst，下一个
    // 100 ms 周期自然重试。旧版把它当失败上报，页面上就出现「失败 1」。
    eapNrReplayBusy++;
    return;
  }
  eapNrLastReplayMs = now ? now : 1u;
  eapNrBurst++;
  if (err == ESP_OK) eapNrReplayOk++;
  else eapNrReplayFail++;
}

static const char *feifanEapNrArmName(uint8_t r) {
  switch (r) {
    case EAP_NR_ARM_POWERON: return "poweron";
    case EAP_NR_ARM_WAKE: return "wake";
    case EAP_NR_ARM_REARM: return "rearm";
    default: return "none";
  }
}
static const char *feifanEapNrEndName(uint8_t r) {
  switch (r) {
    case EAP_NR_END_TIMEOUT: return "timeout";
    case EAP_NR_END_MAX: return "max-frames";
    case EAP_NR_END_DISABLED: return "disabled";
    case EAP_NR_END_BUS_QUIET: return "bus-quiet";
    default: return "";
  }
}

static String feifanEapNrConfigJson() {
  uint8_t buf[FEIFAN_EAP_NR_DLC];
  portENTER_CRITICAL(&eapNrMux);
  memcpy(buf, eapNrFrame, sizeof(buf));
  const bool valid = eapNrFrameValid;
  portEXIT_CRITICAL(&eapNrMux);

  String j = "{";
  j += "\"version\":3";
  j += ",\"enabled\":"; j += eapNrEnabled ? "true" : "false";
  j += ",\"prereq\":";  // 页面据此提示「还要开哪两个开关」
  j += (bannedCar && tlsscRestoreEnabled) ? "true" : "false";
  j += ",\"banned\":"; j += bannedCar ? "true" : "false";
  j += ",\"restore\":"; j += tlsscRestoreEnabled ? "true" : "false";
  j += ",\"cacheValid\":"; j += valid ? "true" : "false";
  j += ",\"cacheLen\":"; j += String((unsigned)(valid ? FEIFAN_EAP_NR_DLC : 0u));
  j += ",\"cacheHex\":\"";
  if (valid) {
    for (uint8_t i = 0; i < FEIFAN_EAP_NR_DLC; i++) {
      char b[3];
      snprintf(b, sizeof(b), "%02X", buf[i]);
      j += b;
    }
  }
  j += "\",\"persisted\":"; j += eapNrPersisted ? "true" : "false";
  j += ",\"stockRx\":"; j += String((unsigned long)eapNrStockRx);
  j += ",\"stockMs\":"; j += String((unsigned long)eapNrStockMs);
  j += ",\"shapeSkip\":"; j += String((unsigned long)eapNrShapeSkip);
  j += ",\"replayOk\":"; j += String((unsigned long)eapNrReplayOk);
  j += ",\"replayFail\":"; j += String((unsigned long)eapNrReplayFail);
  j += ",\"replayBusy\":"; j += String((unsigned long)eapNrReplayBusy);
  j += ",\"replaySkip\":"; j += String((unsigned long)eapNrReplaySkip);
  j += ",\"stockYield\":"; j += String((unsigned long)eapNrStockYield);
  j += ",\"burst\":"; j += String((unsigned)eapNrBurst);
  j += ",\"windows\":"; j += String((unsigned)eapNrWindows);
  j += ",\"wakeCount\":"; j += String((unsigned long)eapNrWakeCount);
  j += ",\"windowActive\":"; j += eapNrWindowActive ? "true" : "false";
  j += ",\"windowDone\":"; j += eapNrWindowDone ? "true" : "false";
  j += ",\"stockHold\":"; j += eapNrStockHold ? "true" : "false";
  j += ",\"asleep\":"; j += eapNrAsleep ? "true" : "false";
  j += ",\"powerOnBoot\":"; j += eapNrPowerOnBoot ? "true" : "false";
  j += ",\"resetReason\":"; j += String((unsigned)eapNrResetReason);
  j += ",\"armReason\":\""; j += feifanEapNrArmName(eapNrArmReason);
  j += "\",\"endReason\":\""; j += feifanEapNrEndName(eapNrEndReason);
  j += "\",\"lastMs\":"; j += String((unsigned long)eapNrLastReplayMs);
  j += ",\"lastErr\":"; j += String((int)eapNrLastErr);
  j += ",\"lastErrName\":\"";
  // 0x107 = ESP_ERR_TIMEOUT（锁忙，已单列 busy）；0x103 = INVALID_STATE；
  // 0x10B = ESP_FAIL。页面直接显示名字，不再只给一个截断的数字。
  switch ((uint16_t)eapNrLastErr) {
    case 0: j += "OK"; break;
    case 0x107: j += "TX-busy"; break;
    case 0x103: j += "gate-closed"; break;
    case 0x10B: j += "send-failed"; break;
    default: j += "other"; break;
  }
  j += "\",\"maxWindows\":"; j += String((unsigned)FEIFAN_EAP_NR_MAX_WINDOWS);
  j += ",\"epoch\":\""; j += canTxEpochSnapshot() ? "live" : "boot";
  j += "\"}";
  return j;
}
