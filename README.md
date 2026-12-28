# ESP32 BLE 控灯台

在微雪 ESP32-S3-Touch-LCD-4.3（800 × 480）上运行的触控灯光控制台。固件使用 ESP-IDF 和 LVGL，当前实机验证覆盖 Amaran Sidus BLE Mesh 配对与控灯。

- 控灯页提供亮度、色温和独立电源控制。确认支持全彩的灯具可使用 HSI、色轮及绿/洋红偏移。
- 推子台显示已配对灯具，提供独立推子和总控推子。设置页可扫描和配对灯具，并查看节点状态。
- 控灯页顶部显示当前采用的艾蒙拉型号。点击型号可手动指定，也可以切回「自动识别」。

## 艾蒙拉型号与调色范围

固件从配对时的蓝牙名称或导入的灯名识别型号。启动时会用前 5 秒的蓝牙广播尝试补全已配对、名称为空的节点，要求设备地址匹配且广播包含可识别的完整名称。型号表见 [amaran_profile.c](main/amaran_profile.c)。

| 型号和参数来源 | 色温 | 绿 / 洋红偏移 | HSI、色轮 |
| --- | --- | --- | --- |
| [Ace 25c](https://help.amarancreators.com/en/amaran-ace-25c/menu-options)、[Pano 120c](https://help.amarancreators.com/en/amaran-pano-120c/operation-and-controls) | 2300–10000 K | −10 至 +10 | 支持 |
| [150c、300c](https://help.amarancreators.com/en/amaran-150c-300c/light-configuration-settings) | 2500–7500 K | −1.0 至 +1.0 | 支持 |
| [Ace 25x](https://help.amarancreators.com/en/amaran-ace-25x/menu-options)、[COB 60x](https://www.microgamma.com/PDF/aputure/amaran-60x-manualEN.pdf#page=11)、[COB 60x S](https://help.amarancreators.com/en/amaran-60xs/photometrics-technical-specifications) | 2700–6500 K | 隐藏 | 隐藏 |

- 只收到 Mesh 功能列表或 HSI 回包时，固件只能确认部分控制能力。名称为空、出现多个冲突型号或仅有 120c 时，不推断具体型号。未识别时沿用 2700–6500 K，点击「设置型号」即可指定。手动选择优先，单独保存在 NVS 的 `models_v1` 中，解除配对时清除。
- 色温可拖动粗调，也可用加减键逐档调整。每档 100 K，避免设置灯具无法回读的中间值。切换型号、调用场景和发送前都会限制输出范围，超出型号范围的回报不会覆盖当前色温。G/M 保留原场景存储格式，界面换算到灯具的刻度。色条仅用于预览。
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

在灯具机身执行蓝牙重置，然后在控灯台点击「添加蓝牙新灯」扫描与配对。通过串口工具可查看状态或保存板载画面。

```sh
python3 tools/debug_console.py --port "$SERIAL_PORT" --state --output screen.png
```

其他灯具和协议的接入设想见[开发计划](PLAN.md)。
