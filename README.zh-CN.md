# P4can-No-Reboot `v3.29.3-pressp2-nr3` — 免重启修复固件

这是本仓库的第二个 Release，提供的是 **[baicyber/P4can-No-Reboot](https://github.com/baicyber/P4can-No-Reboot) `v3.29.3-pressp2` 的免重启修复版**（`pressp2-nr3`）32 MB 整片线刷包。

> **✅ 已上车验证：修复后车机没有再重启。** 原 `pressp2` 装车会反复重启的问题已解决。
>
> 说明：本 Release 发布的二进制来自 **baicyber/P4can-No-Reboot** 项目，不是本仓库源码编译的产物。

## 这个固件是什么

P4-CAN 是针对特斯拉的 CAN 总线解锁盒，刷在 ESP32-P4（32 MB Flash）上，通过 CAN 总线读-改-重发 `0x331 DAS_autopilotConfig` 帧来实现 TLSSC / 召唤等功能的解锁。

- **基线**：baicyber/P4can-No-Reboot `v3.29.3-pressp2`（2026-12-07 发布）
- **本版**：`v3.29.3-pressp2-nr3` —— 只重写免重启模块 `feifan_eap_norestart.h` 的补发规则，其余（页面、CAN、Web API、Wi-Fi 中继、抓包、分区表）与 `pressp2` 完全一致
- **目标硬件**：ESP32-P4 REV3 / **32 MB Flash** / 分区 `app5M_fat24M_32MB` —— ⚠️ 16 MB 或 REV1 板子刷了会变砖

## 实现的功能

免重启的核心思路：车机（MCU）只在自己启动时读一次 `0x331 DAS_autopilotConfig` 并锁存。如果那一刻总线上没有"已解锁"的 `0x331`，车机就锁存"封禁"，随即自行重启去重读 —— 挂 P 档时就是反复黑屏。这个固件把补丁帧**提前到车机读配置之前**放进总线：

1. **缓存真实帧**：车端发出的 `0x331` 存到 NVS（固定 6 字节）；
2. **改一个字节**：`byte0 = (原值 & 0xC0) | 0x1B`，只把低 6 位写成 TLSSC 解锁值，其余不动；
3. **掐点补发**：车辆从休眠/断电唤醒时开 60 s 窗口（10 Hz、≤600 帧），让车机启动时读到解锁配置；
4. **让位不添乱**：车端开始发 `0x331` 就让位，不与之交替注入；车机静默 6 s（判定重启）才恢复；
5. **有界重开**：窗口结束后如车机又重启，最多再开 2 次窗口（每轮上电共 ≤3 次），休眠总线绝不补发。

沿用 `pressp2` 的其余功能：被封车辆 / TLSSC 恢复读改重发、Wi-Fi 中继（AP+STA + NAPT + DNS）、独立抓包（CSV 导出）、中文/英文仪表盘、三张设置卡片。

## 主要修复了什么

原 `pressp2` 的免重启模块是早期实现，有六处问题导致装车后仍会重启，**前三条是直接诱因**：

| # | 原做法 | 后果 |
|---|---|---|
| 1 | 缓存按 **8 字节**落盘并补发（原车是 6 字节） | 断电重启后从 NVS 读回的永远是 8 字节 DLC，总线上出现长度不一致的 `0x331` |
| 2 | P4 一上电就开 60 s 窗口，不管车睡没睡 | 向休眠总线 10 Hz 连发 60 s，拖住整车网络 |
| 3 | 让位门槛只有 **2 s** | 原车 `0x331` 间隔 >2 s 时变成「真帧 / 补发帧」交替注入 |
| 4 | 运行中点开开关立刻重开窗口 | 等于向已唤醒的车机连写 `0x331` |
| 5 | 窗口 60 s 到期后不再补发 | 车机之后任何一次自行重启都回到封禁循环 |
| 6 | 缓存写 NVS 在 CAN 任务里 | 落盘阻塞收帧 |

本版对应改动：缓存固定 6 字节（新键 `eapHex6`，启动删旧 `eapHex`）、只在车辆唤醒时开窗、车端只让位不结束（静默 6 s 恢复）、有界重开 ≤3 次、NVS 落盘移到 `loop()`、点开关不立刻开窗。

## 参考了什么

免重启的开窗 / 让位 / 收尾规则移植自 **[Kaiser-DMr/p4can-firmware-ban-reboot-fix](https://github.com/Kaiser-DMr/p4can-firmware-ban-reboot-fix)** 的 `eapnr5` / `eapnr7` 实现（只取"免重启补发"这一条路，爆闪与无拨杆手势未移植）。

## 感谢上游

- [baicyber/P4can-No-Reboot](https://github.com/baicyber/P4can-No-Reboot) — 提供固件本体、免重启功能与 rebootfix 行为参考（MIT）
- [Kaiser-DMr/p4can-firmware-ban-reboot-fix](https://github.com/Kaiser-DMr/p4can-firmware-ban-reboot-fix) — 免重启根因分析与 eapnr5/7 修复实现
- [06066060606060/P4can-universal-unlock](https://github.com/06066060606060/P4can-universal-unlock) — 上游 v3.35.3 基线（GPL-3.0）

## 验证

- ✅ **实车验证通过**：上车后车机没有再重启
- 主机端状态机测试 39 项断言全过（休眠不补发、唤醒开窗、让位不结束、静默 6 s 恢复、有界重开、6 字节 DLC、旧缓存清理等）
- 编译自检通过：整片 33,554,432 B、内嵌页面与源码逐字节一致

## 刷写说明

本文件是 **32 MB 整片镜像**（含 bootloader + 分区表），用于首次烧录或救砖：

```bash
esptool.py --chip esp32p4 -p <PORT> -b 460800 write_flash 0x0 P4can-unlock-more-v3.29.3-pressp2-nr3-full.bin
```

- 分区表与 `pressp2` 一致，可从现有固件 OTA 升级（OTA 包见本地升级包），NVS 状态不丢
- 升级后第一次唤醒不会补发（旧 8 字节缓存被清掉），等车端发一次 `0x331` 重建 6 字节缓存
- **【0x331免重启】开关需自行打开** —— 本版未改默认值；需同时打开「被封车辆 + TLSSC 恢复 + 0x331免重启」
- 本包只修 `0x331` 时序这一类原因；USB 供电掉电或车机 300.12 系统引起的重启不在覆盖范围（状态里 `resetReason=15` 即掉电）

## SHA-256

```
8934056294a0ee6360e8bcf6881c389cbb1317193b0758cd18a9  P4can-unlock-more-v3.29.3-pressp2-nr3-full.bin
```
