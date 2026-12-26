# ESP32 BLE 控灯台

在微雪 ESP32-S3-Touch-LCD-4.3（800 × 480）上运行的触控灯光控制台。固件使用 ESP-IDF 和 LVGL，当前实机验证覆盖 Amaran Sidus BLE Mesh 配对与控灯。

- 控灯页提供亮度、色温和独立电源控制。确认支持全彩的灯具可使用 HSI、色轮及绿/洋红偏移。
- 推子台显示已配对灯具，提供独立推子和总控推子。设置页可扫描和配对灯具，并查看节点状态。
- 灯具类型由可识别的名称、Mesh 模型或实际 HSI 回包确认。信息不足时显示「类型待确认」。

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
