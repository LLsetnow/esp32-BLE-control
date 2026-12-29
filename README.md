# ESP32 BLE 控灯台

在微雪 ESP32-S3-Touch-LCD-4.3（800 × 480）上运行的触控灯光控制台。固件使用 ESP-IDF 和 LVGL，已用艾蒙拉 Sidus Mesh 和神牛 ML100Bi 验证配对与控灯。

- 控灯页提供亮度、色温和独立电源控制，左侧灯具列表支持上下滑动查看最多 10 台灯具。确认支持全彩的灯具可使用 HSI、色轮及绿/洋红偏移。
- 推子台显示已配对灯具，通道区域支持左右滑动切换灯具，右侧总控推子位置固定；设置页可扫描和配对灯具，节点列表支持上下滑动查看状态。
- 控灯页顶部显示当前采用的艾蒙拉型号。点击型号可手动指定，也可以切回「自动识别」。

## 蓝牙扫描与品牌识别

点击「添加蓝牙新灯」查看附近的设备。扫描时控制板会请求蓝牙扫描响应，退出扫描后恢复常规 Mesh 监听。查看品牌无需重置灯具。

- 艾蒙拉根据品牌、可识别的系列名称或本机保存的完整地址和型号显示。仅匹配 Sidus 广播特征时显示 Sidus Mesh。普通 Mesh 设备、品牌缺失或冲突的设备不会直接进入配对流程。
- 神牛优先按广播厂商数据识别型号。控制板比对完整蓝牙地址，再读取厂商数据偏移 6 的小端型号编码。只有通用名称 `GD_LED` 且缺失编码时，按机身 MAC Code 核对设备，用「设置型号」选择，再点「配对」。不认识的编码不会默认套用 ML100Bi。
- 南光 Nanlite / NANLUX 处于实验阶段。协议识别、配对条件和实机验证范围见下文。
- 串口调试可用 `MESH SCAN ON`、`MESH SCAN LIST`、`MESH SCAN OFF` 查看品牌、型号、广播编码和配对条件，`MESH SLOTS` 查看本机已登记节点。不要公开含设备地址的日志。

### 删除后重新连接神牛灯具

在「添加蓝牙新灯」中核对灯具的 MAC Code，按扫描结果操作。

- **恢复连接** — 灯具还在原 Mesh 网络，且本机原灯位仍保留匹配的地址和型号。点击后控制板仅读取状态，收到有效回复才恢复该灯位。扫描本身不会加回已删除的灯。
- **配对** — 灯具已进入待配网状态，按正常流程配对。
- **请重置蓝牙** 或恢复时未收到回复 — 先确认灯具通电且在附近，重新扫描。若需重新配网，请确认可以解除原网络，再在灯具的蓝牙菜单中执行重置，等待「配对」出现。

串口 `MESH SCAN LIST` 中 `proxy` 表示最近同时观测到 Mesh Proxy 服务和神牛厂商数据时报告的节点地址，`restore=1` 表示可以尝试恢复。灯具回复前不会写入配对记录。

## 神牛常亮灯

[型号表和协议实现](main/godox.c) 包含 89 款灯的 91 个广播编码。控制台最多保存 10 台灯具，各品牌共用名额（旧版 5 台灯位的 NVS 记录 `cfg_v5`、`models_v1`、`scenes_v1` 启动时自动无损迁移至 10 槽位格式）。神牛按节点单独发送 V2 指令，不订阅艾蒙拉群组。灯具必须处于可配网状态才能新配对。已有配对记录可沿用，无需重置。切换已有网络前请确认不再需要原控制器。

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

### 艾蒙拉 FX 灯效

选择已连接并开启的艾蒙拉灯具，点击 FX，再选择闪电、电视、坏灯泡、警车、火焰或呼吸。速度 1 最慢、10 最快，亮度和总推子共同限定峰值。全彩灯的警车效果交替输出红蓝光，双色温灯交替输出冷暖光，定色温灯仅改变亮度。

这些效果由控制板持续计算并发送常规 Sidus 色温或 HSI 指令。控制板需保持运行，切回 CCT、HSI 或色轮可结束特效。关灯、全局熄灯和离线时停止输出，扫描和配网期间暂停。离线选择不会排队补发，重新连接后请再次选择。多灯共享发送时隙，实际帧率取决于灯数和通信负载。

串口 `STATE` 的 `sel_fx` 是效果索引，`sel_fx_speed` 是速度，`sel_fx_frames` 记录本次启动以来该灯位成功提交到 Mesh 的特效帧数。帧数增长只能确认控制板在发指令，实际出光仍需现场核对。

## Web 蓝牙诊断

[打开 BLE Lighting Lab](https://blecontrol.akai.ink/)：提供网页 BLE 直连和 USB 真实固件深度诊断、厂商 / 系列 / 型号三级目录、脱敏 JSON 导出。详细用法和测试见 [web/README.md](web/README.md)。不自动配对、控灯或烧录；可显式执行一次降亮度并恢复的测试，详见 Web 文档。诊断结果不代表真机控制通过。

## 南光 Nanlite / NANLUX 实验性适配

**尚未用南光实物验证。** [型号表](main/nanlite.c) 的 46 个候选配置用于名称匹配、亮度、色温和颜色控件限幅。选择型号不会强制切换蓝牙协议。通用配置只提供亮度和熄灯。熄灯使用亮度 0，恢复时使用控制台保存的亮度，无法据此判断物理电源状态。暂不提供南光 FX。

| 机型或系列 | 公开资料与验证范围 |
| --- | --- |
| PavoTube II 6C | [UART 抓包](https://gist.github.com/vmedea/434694c11092261fcac401b7a4b9a741)和 [Mesh 协议记录](https://github.com/thebabush/nanparty/blob/main/PROTOCOL.md)均存在。两个实现都需要按具体固件验证。 |
| FS-300B | [公开 Mesh 实现](https://github.com/nicholasmullikin/nanlite)给出单参数命令。需验证本控制台直接通过 Mesh 广播承载收发的兼容性。 |
| PavoTube II 15C / 30C、6CP / 6XR、X 系列 | [第二代灯棒](https://nanliteus.com/blogs/learn/the-nanlite-pavotube-ii-15c-and-30c-all-the-updates-you-wanted-and-more)和[短灯棒](https://nanliteus.com/blogs/learn/whats-the-difference-between-the-pavotube-ii-6c-6cp-6xr)均按候选型号列出，逐台确认协议。 |
| Evoke、FC、vela、PavoSlim、其他候选 | 仅提供控制配置。部分范围参考 [Evoke 150C](https://cdn-aliyun.nanlux.com/release/1768959941117-906101-1133883637016734-Evoke150C_DMXCharts_EN_V1.2_20260114.pdf#page=5)、[FC-500C](https://nanliteus.com/blogs/learn/color-unleashed-the-new-fc-500c-led-spotlight-fc-powercontroller)、[vela 300c](https://cdn-aliyun.nanlite.com/release/1795146896760-329747-1124121241512490-Nanlite_vela300c_UserManual_EN_V1.0_20260915.pdf#page=6)、[PavoSlim](https://nanliteus.com/blogs/learn/the-nanlite-family-expands-with-pavoslim-240c-240b-and-60cl)的公开产品资料。蓝牙命令和参数量程均待逐型号确认。 |
| 首代 PavoTube 15C / 30C | [厂商说明](https://nanliteus.com/blogs/learn/pavotube-x-vs-pavotube-c-what-is-the-difference)确认没有内置蓝牙。固件排除这两个直连名称，未实现外置发射盒。 |

### 发现与连接

1. 在「添加蓝牙新灯」核对名称、MAC 和配对方式。普通 Mesh 广播、共享串口服务和 `0xFFF0` 单独出现都不足以确认品牌。设备只广播 NanGuang 或 `..NL` 等通用名称时，按机身型号选择配置。
2. 检测到南光品牌和有效 PB-ADV / PB-GATT 待配网广播时使用 Mesh。配网后检查主元素的厂商模型 `0x1111:0x1111`，确认后才写入应用密钥并绑定。控制台使用自己的独立随机 AppKey，在本地索引 1 和灯端索引 0 绑定，不导入厂商 App 的密钥。仅支持标准配网、Mesh 广播承载及 `0xC1` 厂商命令。依赖专有 GATT Proxy 认证或固定密钥的固件可能无法控制。
3. 南光 UART 服务 `0003cdd0` 或 `..NL` 前缀用于识别直连候选。保存后关闭扫描，控制台才开始连接，检查 `cdd1` 通知和 `cdd2` 写入特征并订阅。收到校验通过的参数回复后才显示在线。每 12 秒轮询，45 秒无回复则断开重试。10 个共享灯位中最多 3 个 UART 灯位。
4. Mesh 先查询完整状态。有效的 21 或 24 字节报告启用千分制亮度、高字节饱和度和显式模式切换。单参数格式使用百分制亮度和低字节饱和度。此区分依据公开资料推断，实机可能不同。完整状态格式的 G/M 量程尚未确认，暂时隐藏。单参数读取不会改变当前选中的模式。
5. 南光传输类型、型号和地址绑定单独存入 `nanlite_v1`，原有 `cfg_v6`、`models_v2` 和场景记录布局保持不变。启动后只查询，不自动恢复输出。未验证混合品牌并发、掉电恢复和真实射频时序。

### 串口检查

- `MESH SCAN LIST` 显示品牌、承载和可配对状态。`MESH PAIR <序号>` 使用列表中的实际承载。Mesh 配对会更改灯具的入网状态，只应在确认目标后进行。
- `MESH TEST LIST` 返回符合单次降亮度测试条件的已配对灯位，`MESH TEST PULSE <slot>` 仅对最近有亮度反馈、在线且已点亮的指定连续光灯具执行一次降亮并恢复。回执不是物理确认，绝不自动配对。
- `MESH SLOTS`、`STATE` 显示当前传输类型。`MESH POLL` 请求状态。`MESH NANLITE MODEL <灯位> <型号或 generic>` 修改已保存的控制配置。
- `MESH NANLITE <空灯位> uart <公共 MAC> [型号]` 和 `MESH NANLITE <空灯位> mesh <单播地址> [型号]` 仅登记地址。后者需要灯具已经绑定本控制台网络和应用密钥。重复地址、已占用灯位和无效型号会被拒绝。日志中含地址，请先脱敏。

## 灯具状态

控灯页、设置页和推子台将在线灯具（含已关闭的灯具）排在前面，组内保持原有顺序。推子台将下线灯具排在灯具通道的最右侧，总控位置固定。排序不改变场景和配对关系。

下线通道保留最后的推子位置，数值、推子和加减键灰显。拖动、点按、长按和电源操作均禁用，总控调光也会跳过下线灯具。灯具恢复响应后自动恢复操作。在线但已关闭的灯具仍可调节。

- **在线** 表示灯具已响应且电源开启。控灯卡片保留亮度和色温、色相或特效参数，亮度为 0% 也可处于开启状态。
- **已关闭** 表示灯具已响应，电源关闭。
- **下线** 表示本次启动后尚未收到该灯的有效 Mesh 状态，或距上次有效状态已满 45 秒。下线灯具在列表底部灰显，收到回复后自动回到在线组。

## 连续调光和全局熄灯

- 单灯推子保存原始亮度。比如单灯设置 80%、总控 50% 时，实际发送 40%。灯具回报的 40% 不会再次参与缩放。总控回到 100% 后，单灯继续跟随有效亮度反馈。
- 同一台灯的连续亮度、色温和颜色调整共用 60 毫秒的发送间隔，保留最后一次设置。不同灯位和总控分别合并。电源、模式、场景和全局熄灯指令单独排队，发送前重新核对灯位和当前状态。
- 全局熄灯期间仍更新在线时间和信号强度，保留原先的开关与调光设置。手动改变控制台设置后，单次测试需要重新收到有效亮度反馈。

## 微调

横向滑块左减右加，推子台的每个通道和总控在推子下方各有一对按钮。按下立即调一档，按住约 350 毫秒后开始连调，重复间隔设为 90 毫秒（实际速度受界面刷新影响），松手或到达上下限时停止。

| 控制项 | 单次步长 |
| --- | --- |
| 亮度、饱和度、造型灯、推子、总控、屏幕背光 | 1 个百分点 |
| 色温 | 100 K |
| 色相 | 1° |
| G/M | 1 档，150c 和 300c 显示为 0.1 |
| 特效速度、闪光功率 | 1 档 |

## 固件模块与并发约定

- `ui_console.c` 管理页面切换、顶栏和刷新时机。控制、推子、场景、设置和扫描界面分别在 `ui_control.c`、`ui_mixer.c`、`ui_scenes.c`、`ui_settings.c` 和 `ui_scan.c`。页面负责清理自己的控件引用和定时器。通用组件、渐变和滚动逻辑集中在 `ui_widgets.c`、`ui_gradients.c` 和 `ui_scroll.c`。
- `amaran_mesh.c` 负责初始化和轮询。扫描、配网、恢复、收包、发包和持久化分别由 `mesh_scan.c`、`mesh_pairing.c`、`mesh_restore.c`、`mesh_receive.c`、`mesh_send.c` 和 `mesh_storage.c` 处理。其他模块从 `amaran_mesh.h` 调用公开接口。
- 启动后，只有持有 LVGL 锁的代码可以修改灯具模型。BLE 回调复制数据入队，界面每 20 ms 按顺序合并最多 32 条反馈。按收到回包时的时间判断本地编辑保护期。换绑会使旧回包失效，南光 UART 还会核对设备 MAC。队列满时淘汰最早的回包，串口 `STATE` 的 `feedback_drops` 统计本次启动以来的淘汰次数。
- BLE 发送和 USB 诊断通过 `fixture_state.h` 获取副本。亮度、总控和熄灯状态在同一次加锁期间读取。释放锁后再发送指令、等待或写串口。跨延时发送前重新核对目标和状态。

## 场景渐变

在「场景」底部选择即时、0.5、1、2、3、5 或 10 秒，再单击场景。时长在本次开机内通用，重启后恢复即时。原场景和长按 1.2 秒保存的操作保持不变。

- 亮度用总推子缩放后的实际输出计算，色温按目标灯具的范围处理。关灯渐暗后再关闭，开灯从零亮度开始。模式、色相等其他参数直接切换。闪光灯不参与连续调光。
- 界面每 100 ms 按实际经过时间计算一帧。蓝牙发送繁忙时合并中间帧。手动调节、熄灯、保存或换绑会中止渐变，点选新场景会从当前值重新过渡。实际平滑度取决于灯具响应和蓝牙负载。

## 蓝牙 OTA 升级

仅适用于本项目 16 MB ESP32-S3 控制板。控灯与升级分开运行，升级期间暂停 Mesh 和 UART 控灯。不会启动 Wi-Fi。

### 首次迁移

旧版单应用分区需通过 USB 进行一次迁移。先将下面的备份保存到仅自己可读的位置，其中包含配对数据。先核对旧表与硬件，确认设备为本项目原有布局，且新增的启动记录区可用。已有本地 sdkconfig 时需启用 CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE，或按下方构建说明重新生成配置。检查无误后执行下方完整烧录步骤，不要擦除整块 Flash。

```sh
umask 077
mkdir -p debug_captures
python -m esptool --chip esp32s3 -p "$SERIAL_PORT" read-flash 0 0x1000000 debug_captures/pre-ota.bin
```

旧应用区拆为两个 3 MiB 槽位，起始地址分别为 0x20000 和 0x320000。启动记录占用 0xf20000 起的 8 KiB。NVS、PHY 和 SPIFFS 位置与大小不变。完整 USB 烧录会重置 OTA 启动记录并启动第一个槽位。后续无线升级只写非运行槽，不能用于更换分区表或引导程序。

### 日常升级

1. 仅使用可信来源构建的应用。先验证镜像，再在「设置」长按「蓝牙升级」。控制板会重启，显示本次连接使用的 LC-XXXX 名称。
2. 在支持 BLE 的电脑上用下列命令查找和发送镜像。将 LC-XXXX 替换为屏幕上的名称。只检查文件时无需蓝牙或 Bleak。
3. 传输完成后，对照电脑和板上两行 ESP 镜像 SHA-256，确认完全相同后在板上长按确认安装。摘要用于比对文件，不能验证发布者身份。升级服务未启用蓝牙配对，请在可信环境使用。切勿确认来源不明的上传。
4. 新固件启动时检查触控、显示和蓝牙初始化，检查通过才标记为有效。首次启动未确认即重启时，引导程序会回退。串口 `OTA STATUS` 可查看当前版本、槽位和模式。

```sh
python3 tools/ble_ota.py --check build/esp32_ble_light_console.bin
uv run --with bleak python tools/ble_ota.py --scan
uv run --with bleak python tools/ble_ota.py --device LC-XXXX build/esp32_ble_light_console.bin
```

单次会话最多 20 分钟。90 秒无操作、接收中断、镜像无效或取消都会返回原应用。中断后需重新完整发送。升级模式下串口仅允许查询、截图和 `OTA CANCEL` 退出，无法通过串口确认安装。

## 本地检查

在项目根目录执行 `tests/check.sh`，需要 C11 编译器、Python 3、Node.js 22 和 npm。该脚本覆盖固件主机测试、串口截图、网页诊断和报告接收服务。向 `staging` 或 `main` 提交 PR 时，GitHub Actions 还会运行带内存和未定义行为检查的主机测试。ESP-IDF 构建、[浏览器模拟测试](web/README.md)和实机验证需单独执行。

只检查固件逻辑时可使用以下命令，覆盖各品牌识别、协议向量、绑定记录、GATT 回调模拟、微调边界、在线排序、连续发送、总控回报和恢复重试。第二条命令需要编译器支持 AddressSanitizer 和 UndefinedBehaviorSanitizer。

```sh
tests/run_host.sh
CFLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" tests/run_host.sh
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
