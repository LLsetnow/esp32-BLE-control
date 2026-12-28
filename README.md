# ESP32 BLE 控灯台

在微雪 ESP32-S3-Touch-LCD-4.3（800 × 480）上运行的触控灯光控制台。固件使用 ESP-IDF 和 LVGL，已用艾蒙拉 Sidus Mesh 和神牛 ML100Bi 验证配对与控灯。

- 控灯页提供亮度、色温和独立电源控制，左侧灯具列表支持上下滑动查看最多 10 台灯具。确认支持全彩的灯具可使用 HSI、色轮及绿/洋红偏移。
- 推子台显示已配对灯具，通道区域支持左右滑动切换灯具，右侧总控推子位置固定；设置页可扫描和配对灯具，节点列表支持上下滑动查看状态。
- 控灯页顶部显示当前采用的艾蒙拉型号。点击型号可手动指定，也可以切回「自动识别」。

## 蓝牙扫描与品牌识别

点击「添加蓝牙新灯」查看附近的设备。扫描时控制板会请求蓝牙扫描响应，退出扫描后恢复常规 Mesh 监听。查看品牌无需重置灯具。

- 艾蒙拉根据品牌、可识别的系列名称或本机保存的完整地址和型号显示。仅匹配 Sidus 广播特征时显示 Sidus Mesh。普通 Mesh 设备、品牌缺失或冲突的设备不会直接进入配对流程。
- 神牛优先按广播厂商数据识别型号。控制板比对完整蓝牙地址，再读取厂商数据偏移 6 的小端型号编码。只有通用名称 `GD_LED` 且缺失编码时，按机身 MAC Code 核对设备，用「设置型号」选择，再点「配对」。不认识的编码不会默认套用 ML100Bi。
- 串口调试可用 `MESH SCAN ON`、`MESH SCAN LIST`、`MESH SCAN OFF` 查看品牌、型号、广播编码和配对条件，`MESH SLOTS` 查看本机已登记节点。不要公开含设备地址的日志。

### 删除后重新连接神牛灯具

在「添加蓝牙新灯」中核对灯具的 MAC Code，按扫描结果操作。

- **恢复连接** — 灯具还在原 Mesh 网络，且本机原灯位仍保留匹配的地址和型号。点击后控制板仅读取状态，收到有效回复才恢复该灯位。扫描本身不会加回已删除的灯。
- **配对** — 灯具已进入待配网状态，按正常流程配对。
- **请重置蓝牙** 或恢复时未收到回复 — 先确认灯具通电且在附近，重新扫描。若需重新配网，请确认可以解除原网络，再在灯具的蓝牙菜单中执行重置，等待「配对」出现。

串口 `MESH SCAN LIST` 中 `proxy` 表示最近同时观测到 Mesh Proxy 服务和神牛厂商数据时报告的节点地址，`restore=1` 表示可以尝试恢复。灯具回复前不会写入配对记录。

## 神牛常亮灯

[型号表和协议实现](main/godox.c) 包含 89 款灯的 91 个广播编码。控制台最多保存 10 台灯具，两个品牌共用名额（旧版 5 台灯位的 NVS 记录 `cfg_v5`、`models_v1`、`scenes_v1` 启动时自动无损迁移至 10 槽位格式）。神牛按节点单独发送 V2 指令，不订阅艾蒙拉群组。灯具必须处于可配网状态才能新配对。已有配对记录可沿用，无需重置。切换已有网络前请确认不再需要原控制器。

| 示例型号 | 色温 | 绿 / 洋红偏移 | HSI 和色轮 |
| --- | --- | --- | --- |
| [ML100Bi](https://godox.com/product-a/LED/ML100Bi.html)、ML60IIBi、SL60IIBi、LA200Bi | 2800–6500 K | 无 | 无 |
| [ML100R](https://www.godox.com/product-e/LED/ML100R.html)、LA200R、MS60R | 1800–10000 K | ±100 | 支持 |
| TL60、TL120、TL180 | 2700–6500 K | 无 | 支持 |
| TP2R、TP4R、TP8R | 2000–10000 K | ±50 | 支持 |
| SL300R（005D / 00A3） | 2500–10000 K / 1800–10000 K | ±50 / ±100 | 支持 |

- 双色温与全彩共用开关、亮度和色温控制。全彩支持 HSI、色轮，按型号开放绿洋红微调。暂未接入神牛 FX、分区和闪光灯引闪。
- 神牛开关使用 `FE`，色温和亮度同帧使用 `F0`，HSI 使用 `F1`。灯具用 `A0` / `A1` 分别回报缓存。在线状态仍取决于灯具回包。
- 原有配网与场景数据格式保留。槽位的 `slot_kind` 值 0–2 沿用艾蒙拉定义，3 兼容早期 ML100Bi，神牛新记录使用广播编码加 3。旧版 ML100Bi 手动确认仅在没有型号广播时作为备选。重新扫描会取消尚未配对的临时选型。
- **实机验证**覆盖 ML100Bi（0066）的配网、绑定、开关、亮度、2800–6500 K、推子、状态读取、删除后恢复连接和控制板重启。其余型号依据[公开型号资料](https://github.com/binary-person/ha-godox-mesh/blob/11002dd7e6474a132f2260f3e4abd2574878f327/docs/consolidated/models/models.md)和[神牛协议资料](https://github.com/SegulaLabs/ha-godox-ble-mesh/blob/main/docs/HOW-THIS-WORKS.md)实现并经过主机测试。各型号回报能力仍需实机验证。参见[第三方许可](THIRD_PARTY_NOTICES.md)。

### 神牛灯具的开关显示

- 控制板重启后会先等灯具回复，再显示「上次开启」「上次关闭」或「开关待确认」。启动时只查询状态，不重发开关指令。没有记录时，控灯页右上角「开灯」会实际发送开灯指令。
- 如果通过机身按键、其他控制器或断电重启改变了开关状态，请在控灯页点「手动确认开关」，按实际情况选择「灯已开启」或「灯已关闭」。这个操作只更新控制板记录，不调节灯光。
- 测试的 ML100Bi（0066）在发送开灯、关灯指令后，标准 Generic OnOff Get 均返回 01，蓝牙广播和神牛 A0–A6 回包也没有开关差异。亮度为 0 和非零都不能证明电源状态。神牛 FE 无独立执行确认，蓝牙丢包可能导致记录与实际不符。
- 每个灯位用独立的 NVS 记录保存在线时成功提交的开关命令或手动确认结果，校验完整 MAC、节点地址和型号。解除配对或重新配网时清除旧记录。调节亮度、色温及轮询不写开关记录。串口 STATE 的 `gd_power_source` 对神牛灯具取 0（待确认）、1（上次记录）、2（本次本地操作）。

## 艾蒙拉型号与调色范围

固件通过多种信号识别艾蒙拉（Sidus Mesh）灯具类型与调色范围，完整型号表见 [amaran_profile.c](main/amaran_profile.c)（覆盖 45 款艾蒙拉型号，含 5 位 Sidus 产品码映射，参见[第三方许可](THIRD_PARTY_NOTICES.md)）：

- **未入网（蓝牙重置后扫描）**：优先解析配网 Device UUID / `0x1827` 服务数据中的严格 `<5位产品码>-<6位MAC后六位>` 前缀（如 `400U5` = Ace 25c、`400T5` = Ace 25x、`400X5` = Pano 120c），即使灯具不广播完整蓝牙名称或仅广播 `SLCK Light`，也能在扫描列表直接识别准确型号与色温范围并在配对成功后自动写入。同时兼容蓝牙名称与导入灯名识别。
- **已入网灯具（Mesh Proxy `0x1828`）**：对比 `0x1828` 服务数据中的 8 字节 Network ID 与控制板当前 Mesh 网络，并从 `0xFF` 厂商广播解析节点单播地址。
  - 若属于当前控制板 Mesh 网络，扫描时通过只读 Telink `CMD_VERSION`（`0x26` 命令 `0x00`）查询灯具硬件上报的光学类型（全彩 / 双色温 / 定色温）与色温上下限，直接显示实际能力并提供「恢复连接」入口；未手动指定型号时也按实测硬件范围控制色温和 G/M。
  - 若属于其他 Mesh 网络，扫描列表显示「请重置蓝牙」，不再停留在「待确认」。
  - 删除艾蒙拉灯具时，保留与 MAC 绑定的型号记录作为识别提示（重新配网其他设备时自动覆盖）。

| 型号和参数来源 | 色温 | 绿 / 洋红偏移 | HSI、色轮 |
| --- | --- | --- | --- |
| [Ace 25c](https://help.amarancreators.com/en/amaran-ace-25c/menu-options)、[Pano 120c](https://help.amarancreators.com/en/amaran-pano-120c/operation-and-controls)、Pano 60c、Ray 系列 | 2300–10000 K | −10 至 +10 | 支持 |
| [150c、300c](https://help.amarancreators.com/en/amaran-150c-300c/light-configuration-settings)、200c、P60c、F21c/F22c、T2c/T4c | 2500–7500 K | −1.0 至 +1.0 | 支持 |
| PT1c / PT2c / PT4c | 2700–10000 K | −1.0 至 +1.0 | 支持 |
| [Ace 25x](https://help.amarancreators.com/en/amaran-ace-25x/menu-options)、[COB 60x](https://www.microgamma.com/PDF/aputure/amaran-60x-manualEN.pdf#page=11)、[COB 60x S](https://help.amarancreators.com/en/amaran-60xs/photometrics-technical-specifications)、100x–300x、Verge、Halo 系列 | 2700–6500 K | 隐藏 | 隐藏 |
| COB 60d / 60d S / 100d / 200d 系列（定色温） | 5600 K | 隐藏 | 隐藏 |

- **实机验证**覆盖 Ace 25c（`0x0006`：`CMD_VERSION` 实测回报全彩 `2300–10000 K`）与 Ace 25x（`0x0004`：`CMD_VERSION` 实测回报双色温 `2700–6500 K`）的已入网能力识别、扫描列表恢复连接、控灯页色温范围自适应及重启持久化；未入网 UUID 识别与 45 款产品码查表已通过主机单测。
- 手动选择型号优先，单独保存在 NVS 的 `models_v2` 中（自动迁移旧版 `models_v1`）。色温可拖动粗调或加减键逐档 100 K 调整；定色温灯具自动隐藏色温滑块。
- 串口 `STATE` 返回当前灯的 `model`、`manual`、`min_k`、`max_k`。空型号表示待确认，`manual=1` 表示手动指定。

## 灯具状态

控灯页、设置页和推子台将在线灯具（含已关闭的灯具）排在前面，组内保持原有顺序。推子台将下线灯具排在灯具通道的最右侧，总控位置固定。排序不改变场景和配对关系。

下线通道保留最后的推子位置，数值、推子和加减键灰显。拖动、点按、长按和电源操作均禁用，总控调光也会跳过下线灯具。灯具恢复响应后自动恢复操作。在线但已关闭的灯具仍可调节。

- **在线** 表示灯具已响应且电源开启。控灯卡片保留亮度和色温、色相或特效参数，亮度为 0% 也可处于开启状态。
- **已关闭** 表示灯具已响应，电源关闭。
- **下线** 表示本次启动后尚未收到该灯的有效 Mesh 状态，或距上次有效状态已满 45 秒。下线灯具在列表底部灰显，收到回复后自动回到在线组。

## 微调

横向滑块左减右加，推子台的每个通道和总控在推子下方各有一对按钮。按下立即调一档，按住约 350 毫秒后开始连调，重复间隔设为 90 毫秒（实际速度受界面刷新影响），松手或到达上下限时停止。

| 控制项 | 单次步长 |
| --- | --- |
| 亮度、饱和度、造型灯、推子、总控、屏幕背光 | 1 个百分点 |
| 色温 | 100 K |
| 色相 | 1° |
| G/M | 1 档，150c 和 300c 显示为 0.1 |
| 特效速度、闪光功率 | 1 档 |

在项目根目录运行型号识别、微调边界、在线状态、排序和 Telink 编解码测试。

```sh
cc -std=c11 -Wall -Wextra -Werror -Imain tests/test_fixture_identity.c main/fixture_identity.c main/godox.c main/amaran_profile.c -o /tmp/test_fixture_identity
/tmp/test_fixture_identity
cc -std=c11 -Wall -Wextra -Werror -Imain tests/test_godox.c main/fixture_identity.c main/godox.c main/amaran_profile.c -o /tmp/test_godox
/tmp/test_godox
cc -std=c11 -Wall -Wextra -Werror -Imain tests/test_amaran.c main/amaran_profile.c main/amaran_telink.c -o /tmp/test_amaran
/tmp/test_amaran
cc -std=c11 -Wall -Wextra -Werror -Imain tests/test_slider_steps.c main/amaran_profile.c -o /tmp/test_slider_steps
/tmp/test_slider_steps
cc -std=c11 -Wall -Wextra -Werror -Imain tests/test_fixture_status.c -o /tmp/test_fixture_status
/tmp/test_fixture_status
```

## 屏幕刷新与操作反馈

800×480 屏幕使用 20 MHz 像素时钟，每行 820 个时钟、每帧 500 行，扫描频率约 48.8 Hz。LVGL 每 10 毫秒轮询触控，按需刷新。在复用前一块帧缓冲区前等待硬件完成读取。切灯和切换调光模式只重建右侧面板。

导航下划线、灯具选中状态、加减键、滑块、推子和提示条使用局部过渡。拖动时直接跟随触点，动画只修改画面，不发送额外蓝牙指令。

用串口工具采样，测量期间可在板上拖动滑块。静止画面的 UI 帧率可以为零。串口 `STATE` 中的 `vsync`、`frames`、`flips` 和 `reads` 分别记录屏幕扫描、缓冲区读取完成、界面提交和触控轮询的累计次数。`timeouts` 记录等待换帧超时的次数。

```sh
python3 tools/debug_console.py --port "$SERIAL_PORT" --refresh 5
```

已有 `sdkconfig` 的工程请核对 `CONFIG_COMPILER_OPTIMIZATION_PERF=y` 和 `CONFIG_LV_USE_CLIB_STRING=y`，确保使用与本次验证相同的性能配置。

## 构建与烧录

实机固件使用 ESP-IDF v6.1.1 和 LVGL 9.6.0 验证。激活 ESP-IDF 工具环境，接入开发板，并将 `SERIAL_PORT` 设为开发板的 USB 串口。

```sh
idf.py set-target esp32s3
idf.py build
idf.py -p "$SERIAL_PORT" flash monitor
```

如需重新配对已入网的艾蒙拉灯具，可在灯具机身执行蓝牙重置，然后在控灯台点击「添加蓝牙新灯」扫描与配对。通过串口工具可查看状态或保存板载画面。

```sh
python3 tools/debug_console.py --port "$SERIAL_PORT" --state --output screen.png
```

其他灯具和协议的接入设想见[开发计划](PLAN.md)。
