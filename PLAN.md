# ESP32-S3 多品牌片场控灯台开发计划

## 1. 硬件平台规格
* **主控开发板**：微雪 ESP32-S3-Touch-LCD-4.3
* **核心配置**：ESP32-S3-WROOM-1-N16R8（16MB Flash + 8MB OPI PSRAM）
* **屏幕与触控**：4.3 寸 800×480 IPS RGB565 屏、GT911 电容触控、CH422G 背光控制
* **扩展能力**：板载 TF 卡槽（用于场景配置/日志存储）、预留 I2C/GPIO（后期可扩展 EC11 旋转编码器）

---

## 2. 目标灯具与底层通信协议矩阵

| 设备型号 | 底层通信协议 | 控制难度 | 接入方案 |
| :--- | :--- | :--- | :--- |
| **艾蒙拉 25c/x、Pano 120c、300c** | **Telink 私有 BLE Mesh**（Sidus Mesh，Opcode `0x26`） | ⭐⭐ 较易 | 参考 `wesbos/amaran-BLE-control`，从 `amaran.db` 提取 `NetKey`/`AppKey` 与 Unicast 地址，ESP32 直接加入 Mesh 实现双向控制与状态同步。 |
| **MB100Bi**（常亮灯） | **Telink BLE Mesh**（Proxy `0x1828`）或 **标准 BLE GATT** | ⭐⭐⭐ 中等 | 若为神牛 BLE Mesh 灯，参考 `SegulaLabs/ha-godox-ble-mesh`；若为普通 GATT 协议，通过安卓蓝牙 HCI 日志抓包还原特征值读写指令。 |
| **神牛 AD200 闪光灯** | **神牛 2.4GHz X 无线系统**（无内置蓝牙） | ⭐⭐⭐⭐ 较难 | 需借助带蓝牙的神牛引闪器（如 **X2T / XPro II**）作为中继：ESP32 通过 BLE 控制引闪器，引闪器转 2.4GHz 控制 AD200 功率与造型灯。 |

---

## 3. 软件架构设计

* **开发框架**：**ESP-IDF (v5.3+)**（BLE Mesh 底层控制与内存管理更稳定）
* **双核分工**：
  * **Core 1（UI 线程）**：运行 LVGL，开启 OPI PSRAM 双缓冲防撕裂，驱动 800×480 RGB 屏、GT911 触控与 CH422G 背光。
  * **Core 0（通信线程）**：运行 NimBLE / Bluedroid 蓝牙协议栈与指令队列。**彻底关闭 Wi-Fi**，释放内存并避免 2.4GHz 射频抢占导致蓝牙断连。
* **统一设备抽象层（Fixture Abstraction）**：
  * 统一数据结构：`id`、`brand_type`、`power`、`intensity`、`cct`、`hsi`、`gm`、`flash_power`、`modeling_lamp`。
  * UI 层仅修改抽象层状态并投递事件（拖动滑块做 **50~80ms 发包节流**），底层按品牌路由至 `AmaranDriver`、`GodoxMeshDriver`、`GodoxTriggerDriver`。
* **多品牌 Mesh 共存策略**：
  * 避免直接依赖单网络限制的原生 Mesh 节点模式；统一走 **BLE GATT Proxy 客户端模式**（直连 `0x1828` Proxy 服务，应用层自行用 AES-CCM 封装 Mesh PDU），实现多品牌不同 `NetKey` 灯具的灵活切换与并发控制。

---

## 4. 800×480 UI 页面设计规范

### 视觉与性能基准
* **暗黑防漏光配色**：主背景 `#0D0E12`，卡片底色 `#1A1D24`，选中高亮 `#FF9500`（暖琥珀色），熄灯警告 `#E53935`。
* **防卡顿约束**：禁用半透明高斯模糊、大面积阴影和复杂切页动画；触控按钮高度不小于 `48px`。

### 页面结构
1. **控灯主界面（800×480 分栏）**
   * **顶部状态栏（`800 × 44 px`）**：左侧 Tab（控灯 / 推子台 / 场景 / 设置）；右侧蓝牙连接数、`M:XX%` 总控徽章、电量、全局 `BLACKOUT` 红色熄灯键。
   * **左侧灯具栏（`240 × 436 px`）**：纵向滚动卡片（`224 × 84 px`），含 `6px` 灯光状态色条、协议角标、实时参数及 `48 × 48 px` 独立电源开关。
   * **右侧动态控制区（`560 × 436 px`）**：
     * **CCT 模式**：亮度粗滑块 + 2700K~6500K 渐变色温滑块 + 快捷色温胶囊 + G/M 偏移（双色温灯自动隐藏 HSI 与 G/M）。
     * **HSI 模式**：用 Hue / Sat / Int 三条粗滑块替代圆形色盘，底部配 6 个常用色纸预设。
     * **AD200 闪光灯模式**：`M / TTL / Multi` 模式栏 + 分组选择（A~D）+ 超大功率显示与 `1/3` 档 `+/-` 大按钮 + 造型灯控制 + `TEST` 引闪测试键。
2. **多灯推子台（Mixer View）**
   * 左侧并排 5 路纵向触控推子（4 路常亮灯 + 1 路 AD200）。
   * 最右侧独立 **总控 MASTER 推子**（暖琥珀色高亮边框 + 竖向分隔线）：等比缩放所有常亮灯实际输出亮度，底部带 `100% 复位` 按钮；`AD200` 标注为 `闪光独立` 不受总推子衰减。
3. **场景预设页（Scenes View）**
   * `3 × 2` 大卡片网格；单击一键应用多灯参数（含总推子比例），长按 1.2 秒覆盖保存当前布光状态。
4. **系统设置页（Settings View）**
   * 蓝牙节点扫描与重连、屏幕亮度调节、自动息屏时间、NVS/TF 卡配置导入导出。

---

## 5. 分阶段实施路线

- [ ] **阶段 1：基础框架与 LVGL UI 落地**
  - 基于微雪官方 ESP-IDF 例程点亮 800×480 屏幕，配置 OPI PSRAM、GT911 与 CH422G。
  - 实现 4 个核心页面，先用串口打印模拟 60ms 节流发包。
- [ ] **阶段 2：打通艾蒙拉（25c/x、Pano 120c、300c）控制**
  - 使用 `wesbos/amaran-BLE-control` 脚本从 `amaran.db` 提取 `NetKey`、`AppKey` 及灯具地址。
  - 剥离 `esp32-firmware/` 中的 Wi-Fi/MQTT，将 `telink.c` 及状态监听补丁移植到 ESP32-S3 工程。
- [ ] **阶段 3：抓包并接入 MB100Bi**
  - 安卓端开启蓝牙 HCI 日志抓取官方 App 控灯包，Wireshark 分析后用 nRF Connect 验证指令，再写入 ESP32 驱动层。
- [ ] **阶段 4：接入神牛 AD200 闪光灯中继**
  - 抓取 Godox Flash App 与 X2T/XPro II 引闪器的 BLE GATT 通信包（功率、造型灯、引闪），实现引闪器客户端驱动。
- [ ] **阶段 5：片场实用化与外壳**
  - 接入 NVS / TF 卡实现断电保存场景预设；3D 打印外壳，视需求通过预留引脚扩展 EC11 物理旋钮。

---

## 6. 核心参考开源项目与文档

### 艾蒙拉（Amaran / Sidus Mesh）
* **wesbos/amaran-BLE-control**：https://github.com/wesbos/amaran-BLE-control
  * 重点文件：`esp32-firmware/`（ESP-IDF v5.3+ 固件）、`telink.c`（私有 Opcode `0x26`）、`src/setup.ts`（`amaran.db` 密钥提取）、`esp32-firmware/patches/0001-amaran-net-recv-status-snoop.patch`（状态监听补丁）。

### 神牛（Godox BLE Mesh）
* **SegulaLabs/ha-godox-ble-mesh**：https://github.com/SegulaLabs/ha-godox-ble-mesh
  * 重点文件：`docs/HOW-THIS-WORKS.md`（协议帧格式与加密逻辑）、Vendor Opcode `0x0211F0`（Company ID `0211`）控制指令及 `GodoxLight.db` 密钥导出思路。

### Telink 与 ESP-IDF 底层参考
* **Telink 官方 BLE Mesh SDK**：https://github.com/telink-semi/tl_ble_mesh/releases
* **Telink SIG Mesh 库参考**：https://github.com/thanhtunguet/TelinkBleMeshLib
* **ESP-IDF 官方 ESP-BLE-MESH 文档**：https://docs.espressif.com/projects/esp-idf/en/v5.0/esp32/api-guides/esp-ble-mesh/ble-mesh-index.html
