# P4can-No-Reboot v1.2.1

一个面向特斯拉的 **CAN 总线解锁固件**，刷在 Waveshare ESP32-P4-WIFI6 3×TWAI 开发板上。它在原车 CAN 总线上读取、改写、重发特定报文，实现**无限距离召唤**与 **TLSSC / 召唤解锁**，并修复了原版固件上车后**车机反复重启**的问题。

> ✅ **已实车验证通过**：2021 款 Model Y 长续航，车机版本 **2026.26.300.12**，手套箱取电，刷入本固件后车机反复重启的问题**已解决**（v1.2.0 实测）。

> ⚠️ **硬件要求**：仅支持 **32 MB Flash 的 REV3 板子**。16 MB 或 REV1 板子刷入会变砖，需 USB 救砖。

---

## v1.2.1 更新：修复「灯光功能」模块点不动、提示未连接

**这一版只修灯光功能页的脚本缺陷，固件功能逻辑（CAN、Web API、抓包、免重启、召唤）一行未改。**

有用户反馈：21 款 Model Y（车机 300.12）进入「灯光功能」后所有开关都点不动，点开就提示「未连接」。排查后确认**问题在前端页面，与 CAN 逻辑无关**：

- **根因**——写开关用的 `updateLighting` 函数定义在一个 IIFE 内部，但没有挂到 `window`；而四个控件的事件绑定写在另一个 script 块里，裸调用在全局作用域找不到它，点开关只抛 `ReferenceError`，**请求根本没发出去**。
- **「未连接」的来源**——全局轮询的面板分支里没有灯光面板，面板一打开轮询就提前返回；而灯光自己的请求从不刷新顶栏心跳，4.2 秒后顶栏被判为离线（中文显示「未连接」）。所以是**先掉线、再点不动**。
- **顺带修掉三个隐藏问题**——灯光 2 秒轮询的选择器写错、从未执行过；写请求不校验状态码，固件返回 409/503 时界面仍显示「已保存」（假成功）；拉取失败时状态行永远停在 `Loading…`，看不到任何原因。

修好后的行为：点击开关能真正写入固件；状态行实时显示爆闪 / AP 远光 / 后雾灯与 TX 计数；车型未配置时明确提示「车型未配置 · 请先到设置页选择车型」，而不是静默禁用。

### 更新包

| 文件 | 用途 |
|---|---|
| `firmware/P4can-unlock-noreboot-v1.2.1-full.bin` | 32 MB 整片镜像（bootloader + 分区表 + app），首次烧录 / 救砖 |
| `firmware/P4can-unlock-noreboot-v1.2.1-ota.bin` | 仅 app 分区，**设置 → 固件更新** 网页 OTA 上传，保留 NVS 配置 |

> 只修界面建议走 OTA 包；整片线刷会清空 NVS，需要重新选车型并重开开关。

---

## v1.2.0 更新：简洁布局新界面（首页磁贴 + 设置页方卡 + 免重启状态胶囊）

**这一版只换界面布局与信息层级，固件功能逻辑（CAN、Web API、抓包、免重启、召唤）一行未改。** 页面源码为 `dashboard_source.html`，另附 `ui-preview.html`——同一份页面加上本地模拟数据，双击即可在电脑上预览新界面。

<table>
  <tr>
    <td align="center"><b>首页</b><br><img src="assets/screenshots/ui-home-v1.2.0.png" width="260" alt="v1.2.0 首页"></td>
    <td align="center"><b>设置页</b><br><img src="assets/screenshots/ui-settings-v1.2.0.png" width="260" alt="v1.2.0 设置页"></td>
  </tr>
</table>

> 截图取自 `ui-preview.html` 的无头浏览器渲染，**页面数据为模拟值**，不是实机截图。

### 界面变化

- **顶栏新增「断电免重启」状态胶囊**——不用进设置页就能看到免重启当前处于哪种状态：等待固件 / 未连接 / 已关闭 / 缺前提 / 待首帧 / 工作中（工作中为绿色，异常为橙色）
- **设置页按使用频率重排**——「常用功能在前，高级工具在后」，分为 **常用功能 / 车辆与配件 / 维护与更新 / 高级** 四个分区
- **方形快捷卡**——油门响应、灯光功能改为设置页顶部的方形入口卡（图标 + 标题 + 一句话说明 + 箭头）
- **底部导航精简为四项**——首页 / 设置 / 实验 / 更多；原先独立的「设备」页取消，S3XY 按键列表内嵌到设置页，首页 S3XY 指标点击直接打开无线面板
- **免重启开关提升为一级入口**——从「更多功能」页移到设置页常用功能，默认开启（与固件 NVS 默认一致）
- **首页去掉 Off-Highway ALC 快捷磁贴**，首页更紧凑
- **中英词典补全**——新增布局相关的全部文案与 AP 状态词条
- **开源链接指向本仓库**

### 更新包

| 文件 | 用途 |
|---|---|
| `firmware/P4can-unlock-noreboot-v1.2.0-full.bin` | 32 MB 整片镜像（bootloader + 分区表 + app），首次烧录 / 救砖 |
| `firmware/P4can-unlock-noreboot-v1.2.0-ota.bin` | 仅 app 分区，**设置 → 固件更新** 网页 OTA 上传，保留 NVS 配置 |

> 只换界面建议走 OTA 包；整片线刷会清空 NVS，需要重新选车型并重开开关。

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

固件基于 [baicyber/P4can-No-Reboot](https://github.com/baicyber/P4can-No-Reboot) `v3.29.3-pressp2`，v1.0.0 是它的免重启修复版，v1.1.0 换了界面并修了页面脚本错误，v1.2.0 再次调整界面布局。除界面层外，其余功能（CAN、Web API、抓包、分区表、免重启逻辑）与 v1.0.0 一致。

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
esptool.py --chip esp32p4 -p <PORT> -b 460800 write_flash 0x0 firmware/P4can-unlock-noreboot-v1.2.1-full.bin
```

也可在设置页用网页 OTA 上传 `firmware/P4can-unlock-noreboot-v1.2.1-ota.bin` 升级（A/B 分区，失败自动回滚）。

> [!IMPORTANT]
> **整片线刷会清空 NVS**，刷完需要重新选择车型并重新打开【0x331免重启】等开关。只升级界面或 app 时，建议用 OTA 包走网页升级，只写 app 分区，配置会保留。

### 1.1 版本与校验

| 文件 | 大小 | SHA-256 |
|---|---|---|
| `P4can-unlock-noreboot-v1.2.1-full.bin` | 33,554,432 B | `50296652e8cc5bd158034bb6483a4ab983b4f51bcf71984b83acda90224534fa` |
| `P4can-unlock-noreboot-v1.2.1-ota.bin` | 1,543,200 B | `89cb85e034650cbd9c1f43860f54dc16ac833800c2a6ffc9a109f6305dd17be8` |
| `P4can-unlock-noreboot-v1.2.0-full.bin` | 33,554,432 B | `c5546be8c092cdeb145ff16e8efd67b6fb045dd35dd9ee34c5e0655b15e93d98` |
| `P4can-unlock-noreboot-v1.2.0-ota.bin` | 1,541,344 B | `e09c23313f06aba56cccac052e81ffc49c6458e1277225addbda6efe9d19acea` |
| `P4can-unlock-noreboot-v1.1.0-full.bin` | 33,554,432 B | `e6916d899cdea49f8a5016dbfa7c0d01b13dbac7f8db10eba53e35ab1bca0545` |
| `P4can-unlock-noreboot-v1.0.0-full.bin` | 33,554,432 B | `8934056294a0ee6360e8bcf6881c389cbb1317193b0758cd598ab60759cd18a9` |

内嵌页面（v1.2.1）：613,448 B，SHA-256 `c43f51b16623a148e9f38ada573f6cfc1e9290569fb2e9d735afa1758ab4dc92`；v1.2.0 为 609,352 B，SHA-256 `d53b6fb9eaa912ca2b2608c83a91584afe88252055ddfc2a0b5c7352a5ae5978`；v1.1.0 为 603,132 B，SHA-256 `38ac7d94176e846656ff502d0cd2a12273d5285d64e2ba3a0c393343c97a46cf`。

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
- **v1.1.0 页面实测**：板子下发页面与构建产物逐字节一致；无头浏览器加载 0 个脚本错误；车型正确显示、右上角保持"已连接"；轮询、重连探测、车型渲染、Wi-Fi / CAN GPIO / SmartShift 渲染等函数全部可用
- **v1.2.0 构建校验**：Arduino-ESP32 3.3.12 编译通过，app 1,541,344 B（占 app 分区 32%）；整片镜像 33,554,432 B，bootloader / 分区表 / otadata 与 v1.1.0 镜像**逐字节一致**，仅 app 分区不同；`index_html.h` 解压结果与 `dashboard_source.html` 逐字节一致
- **v1.2.0 页面校验**：页面内全部脚本块语法检查通过、DOM ID 无重复；仪表盘 JS 测试 3 组断言全过；`ui-preview.html` 无头浏览器渲染首页与设置页 0 个脚本错误
- **v1.2.1 构建校验**：Arduino-ESP32 3.3.12 编译通过，app 1,543,200 B（占 app 分区 32%）；整片镜像 33,554,432 B，bootloader / 分区表 / otadata / FAT 区与 v1.2.0 镜像**逐字节一致**，仅 app 分区不同；`index_html.h` 解压结果与 `dashboard_source.html` 逐字节一致；`tools/verify_p4_crypto.py` 确认 NimBLE 的 7 个 ECC 符号全部绑定到包内自带的 TinyCrypt 对象
- **v1.2.1 灯光模块仿真校验**：Node vm 端到端跑通——点击 AP 远光 / 远光爆闪 / 动态刹车灯均真正发出 `POST /api/lighting/update` 且固件侧状态改变；固件返回 409 `stalk-required` 时给出可读原因并正确禁用开关；灯光请求正常刷新顶栏心跳
- ⚠️ **v1.2.0 尚未实车验证**：本版只做了主机端构建与页面渲染校验，未刷入实车
- ⚠️ **v1.2.1 尚未实车验证**：灯光模块修复只做了主机端构建与仿真校验，需用户刷机后反馈确认

> 本版只修 `0x331` 时序这一类重启原因；USB 供电掉电或车机系统本身引起的重启不在覆盖范围（状态里 `resetReason=15` 即掉电）。

---

## 参考与致谢

- 免重启的开窗 / 让位 / 收尾规则移植自 [Kaiser-DMr/p4can-firmware-ban-reboot-fix](https://github.com/Kaiser-DMr/p4can-firmware-ban-reboot-fix) 的 `eapnr5` / `eapnr7`
- 固件本体、免重启功能与 rebootfix 行为参考来自 [baicyber/P4can-No-Reboot](https://github.com/baicyber/P4can-No-Reboot)（MIT）
- 上游基线来自 [06066060606060/P4can-universal-unlock](https://github.com/06066060606060/P4can-universal-unlock)（GPL-3.0）
