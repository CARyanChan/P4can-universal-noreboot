# P4can-universal-noreboot

**P4-CAN Universal Unlock `v3.35.3-norestart3`** —— 以下游 v3.35.3 为基线，把 No-Reboot 的免重启功能移植回来，外加 Wi-Fi 中继和独立抓包页。

> **`norestart3` 修掉了 `norestart2` 残留的车机重启问题。** 见 [更新日志](CHANGELOG.md) 与 [免重启原理](#免重启的原理)。固件可从 `norestart2` 直接 OTA 升级——分区布局与全部 NVS 设置都不变。

> English: [README.md](README.md)

## 这是什么

这不是单一项目的 fork，而是**两个仓库各取所长的合并**：

| 来源 | 取了什么 |
| --- | --- |
| [06066060606060/P4can-universal-unlock](https://github.com/06066060606060/P4can-universal-unlock) tag `3.35.3` | 上游 v3.35.3 全部代码作为基线：灯光整页、CAN GPIO 设置、SmartShift、电池预热（Beta）、R79 注入修复、FSD 可视化、服务模式、zh-CN 仪表盘、三控制器 TWAI 驱动，以及上游全部修复 |
| [baicyber/P4can-No-Reboot](https://github.com/baicyber/P4can-No-Reboot) `v3.29.3` + rebootfix | **TLSSC 免重启**功能（及其依赖的「被封车辆 + TLSSC 恢复」），以及上游没有的 **Wi-Fi 中继**和**独立抓包**页 |

上游自 v3.31 起**删除了** Banned Car / TLSSC Restore 代码和专用 `0x331` 路径——而免重启恰恰建立在这两者之上。因此它们被重建为独立模块（`tlssc_norestart.h`），使用单独的 NVS 命名空间 `tlsscnr`，完全不动上游 `features` 的 blob 布局。

## 本次合并做了什么

**从 No-Reboot 原样拷贝（逐字节一致）：**
- `p4_uplink.h` —— Wi-Fi 中继（AP+STA + NAPT + DNS 同步）
- `feifan_capture.h` —— 独立抓包环缓冲（PSRAM 优先，1.6 万行）

**从零重写（新代码，行为对齐原版）：**
- `tlssc_norestart.h`（约 460 行）—— 被封车辆 + TLSSC 恢复 + 免重启补发。上游 3.31 已删除对应实现，No-Reboot 的 rebootfix 成品是闭源 bin，所以按**有据可查的行为**重新实现：3.29.3 开源部分（补丁公式、窗口参数、NVS 布局——逐字节一致）+ rebootfix README / PR #15 的语义。
- `web_api.h` 新增 —— `/api/tlssc-nr/*`、`/api/wifi/uplink`、`/api/capture/*` 处理器（新增 294 行，删除 0 行）
- 两套仪表盘 —— 注入三张设置卡片（各新增 337 行，删除 0 行）

**接线胶水（极小，纯增量）：**
- `can_runtime.h` —— 一个 `case 0x331` 观察点 + 三处抓包观察点（上游 CAN B 分发表**没有** `0x331` 分支，不存在遮蔽）
- `p4_network.h` —— 中继开启时以 `WIFI_AP_STA` 启动 Wi-Fi
- `P4can-universal-noreboot.ino` —— 配置加载、补发任务、中继 loop 推进、版本号

完整细节见 [MERGE.md](MERGE.md)（中文）/ [MERGE_EN.md](MERGE_EN.md)（英文）。

## 免重启的原理

「被封禁车辆」的车机会**在上电启动那一刻只读一次** `0x331 DAS_autopilotConfig` 并锁存。上游原本只做「车发一帧 → 我们改一帧」的旁路改写——车机启动瞬间总线上没有改过的帧，车机就锁存「封禁」，每轮上电都得人工重启车机。免重启模块把补丁**提前到车机读配置之前**：

1. **缓存真实帧——严格 6 字节。** 车端每发一帧 `0x331` 就存下来（只存最新一条，NVS 键 `hex6`，在 `loop()` 里落盘，不阻塞 CAN 任务）。`norestart2` 存的是 8 字节，而原车帧是 6 字节——断电重启后会补发出长度错误的帧；旧缓存键启动时会被删除。
2. **只改一个字节。** `byte0 = (原值 & 0xC0) | 0x1B`——高 2 位标志原样保留，低 6 位强制写成 TLSSC 解锁值。改动面最小，帧里其他内容一律不碰。
3. **只在车辆唤醒时补发。** 车辆从休眠/断电转为唤醒时（通过实时总线判定：硬件冷启动，或 epoch 变化 / 总线静默后恢复）开一个 60 秒窗口（10 Hz、最多 600 帧、6 字节 DLC）。P4 自己**软件重启**（OTA、看门狗、应用重启）或运行中切开关**不开窗**——车可能一直醒着，补发没有意义。
4. **让位但不结束。** 车端自己的 `0x331` 出现时让位，但窗口不结束；只有车端 `0x331` 静默满 6 秒才恢复补发——这样原车帧间隔几秒时，总线上不会再出现「真帧 / 补发帧」交替注入（这是已知的重启诱因）。
5. **有界重开。** 窗口结束（超时 / 600 帧）后，如果 `0x331` 静默 ≥6 秒且总线仍活，再开一个窗口——覆盖「车没断、车机单独重启」的场景。重开次数每轮上电**最多 3 次**（状态里的 `wakeRearms`）；总线休眠期间一个窗口都不开。发送走全固件共享的 TX 屏障互斥锁，锁忙单独计为「让位」，不算失败。

效果：车机醒来第一时间读到的就是「TLSSC 可用」的配置，一致性校验通过，召唤解锁即刻生效，**全程不需要重启车机**。功能仅在「被封车辆」+「TLSSC 恢复」两个开关同时打开时动作；没有缓存帧时什么都不发。

**从 `norestart2` 升级：** 刷完第一次唤醒不会补发（旧的 8 字节缓存被清掉）。让车端发一次 `0x331`，即重建 6 字节缓存；之后每次唤醒都会自动补发。

## 固件

预编译固件在 [Releases](../../releases) 页（`-ota.bin` 网页升级用，`-full.bin` 首刷/救砖用，分 `en` 英文和 `zh` 中文两个变体）。SHA-256 见发布说明和 `manifest.json`。

- 编译目标：ESP32-P4（rev 3.x / postv3）、**32MB flash**、分区 `app5M_fat24M_32MB`——与现有 No-Reboot 固件布局相同，**可以互相 OTA 升级**，NVS 配置不丢。
- ⚠️ **仅限 32MB 板子**，16MB 板刷了会砖。
- 编译：`arduino-cli` + esp32 core **3.3.12**（3.3.13 改了 TWAI HAL 符号名，编不过）。`tools/build_local.sh` 一键编译两个变体。

## 上车前自检清单

1. 设置页版本号必须是 `v3.35.3-norestart3`；
2. 三张新卡片在位：TLSSC 免重启 / Wi-Fi 中继 / 抓包；
3. 打开「被封车辆 + TLSSC 恢复」，等 `cacheValid=true`、`cacheLen=6`（`cacheHex` byte0 呈 `xx1B` 形式）；
4. `replayFail` 和 `echoFail` 必须恒为 **0**；`replayBusy > 0` 属正常让位；`armReason`/`endReason` 显示开窗/结束原因；`windows` ≤ `maxWindows`（3）；
5. 休眠唤醒一轮后 `windows` 应 +1，补发覆盖窗口期，车机**不重启**；
6. 封闭场地测试；公共道路勿用影响灯光/驾驶的功能。

## 许可证

GPL-3.0-or-later，跟随上游项目声明（见 [LICENSE](LICENSE)）。两个逐字节拷贝的 No-Reboot 模块为 MIT（其仓库许可证），文件头保留原始声明。上游原 README 保留在 [docs/README-upstream-v3.35.3.md](docs/README-upstream-v3.35.3.md)。

## 致谢

- [06066060606060/P4can-universal-unlock](https://github.com/06066060606060/P4can-universal-unlock) —— 上游基线（GPL-3.0）
- [baicyber/P4can-No-Reboot](https://github.com/baicyber/P4can-No-Reboot) —— 免重启思路、rebootfix 行为规范、Wi-Fi 中继与抓包模块（MIT）
- [kl79613/P4Can-automatic-shifting](https://github.com/kl79613/P4Can-automatic-shifting) —— SmartShift（经上游引入）
