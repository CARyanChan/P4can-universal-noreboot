# P4can-No-Reboot v1.0.0

一个面向特斯拉的 **CAN 总线解锁固件**，刷在 Waveshare ESP32-P4-WIFI6 3×TWAI 开发板上。它在原车 CAN 总线上读取、改写、重发特定报文，实现**无限距离召唤**与 **TLSSC / 召唤解锁**，并修复了原版固件上车后**车机反复重启**的问题。

> ✅ **已实车验证通过**：2021 款 Model Y 长续航，车机版本 **2026.26.300.12**，手套箱取电，刷入本固件后车机反复重启的问题**已解决**。

> ⚠️ **硬件要求**：仅支持 **32 MB Flash 的 REV3 板子**。16 MB 或 REV1 板子刷入会变砖，需 USB 救砖。

---

## 这个固件做了什么

在原车三条 CAN 总线上做协议级的"读—改—发"，把车机锁存的封禁状态改成解锁状态，同时保留原厂安全机制：

- **无限距离召唤**——解除原厂约 30 米的召唤距离限制（原理见下）
- **TLSSC 恢复 / 被封车辆解锁**——改写 `0x331 DAS_autopilotConfig`，解除 AP 封禁
- **免重启修复**——本版本核心改进，解决车机反复重启（原理见下）
- **SmartShift 自动换挡**——踩住刹车 + 左右打方向盘换挡（legacy 3/Y 走 `0x229`，Highland / 新 Y 走 `0x678`）
- **更多功能页**——蠕行换挡、动力增强、越野、ESP off、服务模式、灯光控制等
- **独立抓包**——CAN 总线抓帧并导出 CSV
- **网页 OTA 升级**——浏览器上传 `.bin`，A/B 分区，失败自动回滚

固件基于 [baicyber/P4can-No-Reboot](https://github.com/baicyber/P4can-No-Reboot) `v3.29.3-pressp2`，v1.0.0 是它的免重启修复版。除免重启模块外，其余功能（页面、CAN、Web API、抓包、分区表）与上游一致。

---

## 优化与修复：免重启

### 为什么原版会重启车机

车机（中控屏）只在**自己启动那一刻**读一次 `0x331 DAS_autopilotConfig` 并锁存配置。如果那一刻总线上没有被改过的 `0x331`，车机就锁存"封禁"，然后自行重启去重读——挂 P 档时就表现为反复黑屏重启。

原版的免重启模块（`feifan_eap_norestart.h`）是早期实现，有六处问题让重启更频繁，**前三条是直接诱因**：

| # | 原做法 | 后果 |
|---|---|---|
| 1 | 缓存按 **8 字节**落盘并补发（原车帧是 6 字节） | 断电重启后从 NVS 读回的永远是 8 字节 DLC，总线上出现长度不一致的 `0x331` |
| 2 | P4 一上电就开 60 s 窗口，不管车睡没睡 | 向休眠总线 10 Hz 连发 60 s，拖住整车网络 |
| 3 | 让位门槛只有 **2 s** | 原车 `0x331` 间隔 >2 s 时变成「真帧 / 补发帧」交替注入 |
| 4 | 运行中点开开关立刻重开窗口 | 等于向已唤醒车机连写 `0x331` |
| 5 | 窗口 60 s 到期后不再补发 | 车机之后任何一次自行重启都回到封禁循环 |
| 6 | 缓存写 NVS 在 CAN 任务里 | 落盘阻塞收帧 |

### v1.0.0 怎么修

把补丁帧**提前到车机读配置之前**放进总线，并重写补发的开窗 / 让位 / 收尾规则：

1. **缓存真实帧，严格 6 字节**——车端发出的 `0x331` 存到 NVS（新键 `eapHex6`），启动时删掉旧的 8 字节 `eapHex`；落盘移到 `loop()`，不阻塞 CAN 任务
2. **改一个字节**——`byte0 = (原值 & 0xC0) | 0x1B`，只把低 6 位写成 TLSSC 解锁值，其余不动
3. **只在车辆唤醒时开窗**——检测到车辆从休眠/断电醒来时开 60 s 窗口（10 Hz、≤600 帧），让车机启动时读到解锁配置；P4 自己软件重启（OTA / 看门狗 / 应用重启）或运行中切开关都不开窗
4. **让位但不结束**——车端开始发 `0x331` 就让位（`stockHold`），窗口保持；只有车端 `0x331` 静默满 6 s（判定车机重启）才恢复补发，绝不与真帧交替注入
5. **有界重开**——窗口结束后若 `0x331` 静默 ≥6 s 且总线仍活（车机又重启），再开一个窗口，每轮上电最多 3 次（`wakeRearms`）；总线休眠期间绝不补发

---

## 原理二：无限距离召唤

原厂召唤把手机上传的 GPS 当作"我在这里"，车只据此算距离，所以走约 30 米就停。这个固件让车"以为手机一直在车旁边"：

1. **坐标替换**——把 `0x3DB UI_phoneLocationStatus`（车认知里的手机位置）在转发前换成 `0x309 UI_locationStatus`（车自己的 GPS）。两帧字段布局相同：纬度 `0|28`、经度 `28|29`，有符号 1e-6 小端，只改这两段；byte7 的精度位和 `0x3DC` 目标点保持不动
2. **10 Hz 心跳**——持续重发改写后的坐标帧，车就始终认为手机紧贴车身，不再因距离超限停车
3. **安全门控**——只有在最近 5 s 内收到过真实 `0x3DB`、且车自身坐标新鲜时才发送，同样走共享 TX 屏障
4. **不绕过 deadman**——松开按键仍然停车，原厂安全机制保留
5. **状态可查**——开关存于 NVS `sruOn`，状态在 `GET /api/feifan/status` 的 `sru` 块；诊断字段 `goalM`（车到目标距离，到达时接近 0）、`stockM`（原厂手机距离）、`hb`（心跳数）、`modified`（改写帧数）

> Model Y L（Party + VH 接线）不支持召唤解锁，状态报 `unsupported`。

---

## 怎么使用

### 1. 刷机

仓库 `firmware/` 下是 **32 MB 整片镜像**（含 bootloader + 分区表），用于首次烧录或救砖：

```bash
esptool.py --chip esp32p4 -p <PORT> -b 460800 write_flash 0x0 firmware/P4can-unlock-noreboot-v1.0.0-full.bin
```

也可在设置页用网页 OTA 上传 `.bin` 升级（A/B 分区，失败自动回滚）。

### 2. 接线

| 物理总线 | 控制器 | TX | RX |
|---|---|---|---|
| CAN 1 BODY | TWAI 0 | GPIO20 | GPIO21 |
| CAN 2 CHASSIS | TWAI 1 | GPIO22 | GPIO23 |
| CAN 3 PARTY | TWAI 2 | GPIO26 | GPIO27 |

### 3. 打开开关

连上 P4 的设置页，同时打开：

- **【0x331免重启】**（NVS `eapNr`）
- **被封车辆**（banned car）
- **TLSSC 恢复**
- 需要无限召唤时再打开召唤解锁（NVS `sruOn`）

刷机后 NVS 被清空，开关默认关闭，需手动打开。打开后等车端发一次 `0x331` 重建 6 字节缓存（`cacheValid=true`）——**第一次唤醒不会补发**，属正常。

### 4. 看状态

状态在 `GET /api/feifan/status`：免重启块含 `stockHold` / `armReason` / `endReason` / `windows` / `maxWindows` / `wakeRearms`；召唤块含 `goalM` / `stockM` / `hb` / `modified`。`replayFail` 和 `echoFail` 应恒为 0。

---

## 编译源码

Arduino-ESP32 3.3.12 + `ESP32P4 Dev Module`，post-v3 硅，32 MB Flash，`app5M_fat24M_32MB`，PSRAM 开启，Hardware CDC/JTAG + CDC on boot：

```text
esp32:esp32:esp32p4:ChipVariant=postv3,FlashSize=32M,PartitionScheme=app5M_fat24M_32MB,PSRAM=enabled,USBMode=hwcdc,CDCOnBoot=cdc,FlashMode=qio
```

---

## 验证

- ✅ **实车验证通过**：2021 款 Model Y 长续航，车机 2026.26.300.12，手套箱取电，车机反复重启问题解决
- 主机端状态机测试 39 项断言全过（休眠不补发、唤醒开窗、让位不结束、静默 6 s 恢复、有界重开、6 字节 DLC、旧缓存清理等）
- 编译自检通过：整片 33,554,432 B，内嵌页面与源码逐字节一致

> 本版只修 `0x331` 时序这一类重启原因；USB 供电掉电或车机系统本身引起的重启不在覆盖范围（状态里 `resetReason=15` 即掉电）。

---

## 参考与致谢

- 免重启的开窗 / 让位 / 收尾规则移植自 [Kaiser-DMr/p4can-firmware-ban-reboot-fix](https://github.com/Kaiser-DMr/p4can-firmware-ban-reboot-fix) 的 `eapnr5` / `eapnr7`
- 固件本体、免重启功能与 rebootfix 行为参考来自 [baicyber/P4can-No-Reboot](https://github.com/baicyber/P4can-No-Reboot)（MIT）
- 上游基线来自 [06066060606060/P4can-universal-unlock](https://github.com/06066060606060/P4can-universal-unlock)（GPL-3.0）
