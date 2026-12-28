# BLE Lighting Lab / 蓝牙连接验证台

这是控灯台配套的本地诊断网页，**不是固件移植版，也不是远程控制服务**。网页为志愿者提供两种独立的验证路径，默认不配网、不发送灯光控制命令、不读取未经授权的硬件数据。

## 快速启动

在项目根目录执行：

```sh
python3 -m http.server 8787 --bind 127.0.0.1 --directory web
```

在桌面 Chrome 或 Edge 打开 <http://localhost:8787>。实际硬件测试需要浏览器提供 Web Bluetooth / Web Serial 支持，并由用户主动选择设备。公开部署时应使用 HTTPS；静态服务即可，无需数据库。当前没有部署或公开上传服务。

## 模式 A：网页直连灯具

1. 打开自己的灯具并开启蓝牙（无需重置或解除原网络）。
2. 点击“选择并连接灯具”，在浏览器授权弹窗选择目标。默认只匹配已知服务，找不到时可改为全部 BLE 设备。
3. 查看 GATT 连接及已授权服务（Mesh Provisioning 1827、Mesh Proxy 1828、USR IOT 0003CDD0、FFF0 等）；只读取服务和特征值的结构，不读取特征值内容。
4. 记录协议候选与连接耗时。服务不可见或超时不是不支持的证明；Mesh 服务不能据此判定品牌，FFF0 单独也不能判定 Feasycom。
5. 导出 JSON，选择是否分享给开发者。此路径只能证明浏览器和灯具的 GATT 连接，不能证明厂商控制指令或 ESP32 固件通过。

## 模式 B：实际 ESP32 固件测试

将刷入控灯固件的 ESP32-S3 通过 USB 连接电脑。先关闭其他串口监视器，避免抢占串口。选择设备后以 115200 baud 连接；按需执行 STATE、MESH STATUS、MESH SCAN ON / LIST / OFF。扫描默认收集约 6 秒，并在结束时请求停止。此路径调用原固件调试接口，没有复制或假造固件协议。网页不自动配对、烧录、设置密钥或控制灯光。固件不支持对应命令时请报告版本/错误。

## 报告与测试范围

- 自动生成报告采用字段白名单，不自动包含 MAC、蓝牙设备名、节点地址、Mesh 密钥、原始串口日志或原始 GATT 值。
- 型号/故障描述由测试者选择填写，分享前仍请自行核对。报告本地下载，不自动上传。
- 网页的 source_base_commit 为开发基线，不表示连接到的开发板固件版本；后者由测试者填写。
- 两个模式的测试结果独立。连接成功、扫描有灯具、协议候选、实际用厂商指令控灯成功是不同阶段。尚未提供厂商控制命令、Mesh 配网、远程房间或 WASM 协议移植；新增控灯测试时，应从原生 C 核心编译 WASM，并在 CI 中做逐字节报文一致性与实际固件验证。
- 本站的公开资料只用来识别服务候选；同型号固件/硬件版本仍可能不同。

```sh
cd web
npm test
```

参考：[Web Bluetooth](https://developer.chrome.com/docs/capabilities/bluetooth)、[Web Serial](https://developer.chrome.com/docs/capabilities/serial/)、[Nanlite UART](https://gist.github.com/vmedea/434694c11092261fcac401b7a4b9a741)、[Nanlite Mesh](https://github.com/nicholasmullikin/nanlite)。实际 ESP32 命令与格式以 `main/debug_bridge.c` 为准。

可选的浏览器交互冒烟测试（需要 Playwright 和 Chromium；用本地模拟设备，不访问真实硬件）。先启动上面的服务，再执行：

```sh
node web/tests/browser-smoke.cjs
# 若 Playwright 或 Chrome 已由其他工具安装，也可指定 PLAYWRIGHT_PATH / CHROME_BIN。
```

自动检查网页 GATT 连接、UART 候选分类、真实串口协议格式的模拟响应、扫描流程、脱敏下载及移动端布局。实际灯具和 ESP32 硬件结果必须另外验证。
