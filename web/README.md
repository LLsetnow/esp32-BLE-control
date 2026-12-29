# BLE Lighting Lab / 蓝牙连接验证台

这是控灯台配套的本地诊断网页，**不是固件移植版，也不是远程控制服务**。网页为志愿者提供两种独立的验证路径，默认深度诊断：不配网、不修改灯光参数、不读取未经授权的硬件数据。

## 快速启动

在项目根目录执行：

```sh
python3 -m http.server 8787 --bind 127.0.0.1 --directory web
```

在桌面 Chrome 或 Edge 打开 <http://localhost:8787>。实际硬件测试需要浏览器提供 Web Bluetooth / Web Serial 支持，并由用户主动选择设备。公开部署时应使用 HTTPS；静态服务即可，无需数据库。生产站点迁移到自有 HTTPS 服务器；本地静态预览不包含上传 API。

## 模式 A：网页直连灯具

1. 打开自己的灯具并开启蓝牙（无需重置或解除原网络）。
2. 点击“选择并连接灯具”，在浏览器授权弹窗选择目标。默认只匹配已知服务，找不到时可改为全部 BLE 设备。
3. 查看 GATT 连接及已授权服务（Mesh Provisioning 1827、Mesh Proxy 1828、USR IOT 0003CDD0、FFF0 等）；记录服务、特征值及各步耗时；自动尝试标准电量只读查询。明确选择 Nanlite PavoTube II 6C 并匹配 UART 服务与特征时，自动进行一次亮度只读查询和验证回包（与当前 C 参考帧逐字节一致）；其他型号不自动发送私有报文。
4. 记录协议候选与连接耗时。服务不可见或超时不是不支持的证明；Mesh 服务不能据此判定品牌，FFF0 单独也不能判定 Feasycom。
5. 导出 JSON，选择是否分享给开发者。此路径只能证明浏览器和灯具的 GATT 连接，不能证明厂商控制指令或 ESP32 固件通过。

## 模式 B：实际 ESP32 固件测试

将刷入控灯固件的 ESP32-S3 通过 USB 连接电脑。先关闭其他串口监视器，避免抢占串口。选择设备后以 115200 baud 连接；默认自动执行 STATE、MESH STATUS、MESH SCAN ON / LIST / OFF；扫描收集约 6 秒，并在结束时请求停止。仍可单项复查。此路径调用原固件调试接口，没有复制或假造固件协议。网页不自动配对、烧录、设置密钥或控制灯光；v0.6.0 可由用户单独主动触发受限控灯验证。固件不支持对应命令时请报告版本/错误。

## 报告与测试范围

- 自动生成报告采用字段白名单，不自动包含 MAC、蓝牙设备名、节点地址、Mesh 密钥、原始串口日志或原始 GATT 值。
- 型号/故障描述由测试者选择填写，分享前仍请自行核对。报告可经明确同意上传到私有服务器或下载本地备份；不会自动上传。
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
TEST_URL=http://127.0.0.1:8787 node web/tests/identity-browser.cjs
# 若 Playwright 或 Chrome 已由其他工具安装，也可指定 PLAYWRIGHT_PATH / CHROME_BIN。
```

自动检查网页 GATT 连接、UART 候选分类、真实串口协议格式的模拟响应、扫描流程、脱敏下载及移动端布局。实际灯具和 ESP32 硬件结果必须另外验证。

## v0.2.0 深度诊断与型号目录

厂商 → 系列 → 型号三级联动共收录 194 个候选型号。Amaran / Godox 从已发布固件型号表整理，Nanlite / NANLUX 用于标识调查对象，不代表已经实测或支持。报告 schema 2 默认记录深度诊断结果、每个服务的耗时、只读查询是否实际发出、有效的亮度反馈及固件命令时间线；未知原始回包只计数，不导出任意十六进制内容或密钥。测试者必须主动选择自己的设备；网页不连接其他设备、不会自动上传。


## v0.3.0 南光固件同步

以固件提交 `74f0b73` 的 `main/nanlite.c` 和 `main/debug_bridge.c` 为基线，目录中的 46 个 Nanlite/NANLUX 固件候选配置和调查专用型号均有明确的证据状态。PavoTube II 6C 的两种协议与 FS-300B 的公开 Mesh 记录不等于本固件通过实物验收；首代 15C/30C 没有内置蓝牙。

报告 schema 3 保留旧版字段，增添型号证据状态、固件 STATE 的白名单传输类型、已知目录型号与配置范围，以及 SCAN_DEV 的 BLE-UART 承载、网络归类和可恢复标志。未知设备名称、MAC、节点地址、密钥仍然不会自动导出。网站不通过网页重现专有 Mesh 配网鉴权；仅支持原先明确授权的 6C UART 只读查询以及实际固件扫描。没有南光真机测试。


## v0.4.0 私有诊断报告接收

前端仍然只在本地完成蓝牙诊断。测试者可在诊断结束后勾选知情同意，再点击「上传诊断报告」，通过同源 HTTPS POST `/api/reports` 发送报告并得到唯一编号；失败时可下载本地 JSON。报告不会发布到 GitHub，也没有公开读取接口。

服务器实现见 `server/report_server.py`：请求体最大 64 KiB，校验同源、用户同意与 schema 3；服务器独立执行字段白名单和常见联系方式/地址脱敏，只允许明确的只读亮度查询帧，不记录原始日志、密钥或蓝牙地址。自由文本无法保证完全匿名，所以请勿填入个人信息。SQLite 存放于站点根目录之外，只允许服务账户读取。Nginx 对公开提交限流，保留期 90 天（每日清理），最多 10,000 条记录；无外部数据库订阅。

部署模板见 `server/nginx.conf` 和 systemd 单元。服务器管理员通过 SSH 查看报告：
```sh
sudo -u blecontrol python3 /srv/blecontrol/report_server.py list
sudo -u blecontrol python3 /srv/blecontrol/report_server.py export <报告编号>
# 仅在管理员需要时导出全部报告（请勿提交进公有仓库）
sudo -u blecontrol python3 /srv/blecontrol/report_server.py export
```

后端测试：`python3 -m unittest discover -s web/server -v`；静态前端测试：`npm --prefix web test`。

## v0.5.0 型号证据区分

- 用户声明、实际 GATT 传输证据和自动型号识别分开显示。声明型号不会被充当自动识别证据。
- 只读标准 Device Information Service `0x180A` 中的型号 `0x2A24`、厂商 `0x2A29`、固件版本 `0x2A26`；不读序列号、系统 ID、UDI 或任意私有值。未知原始信息只在本地显示，导出和上传仅包含已知型号、受限版本字段和识别状态。
- 用户选择设备后，若存在实验性的 `watchAdvertisements` 接口，短暂监听该设备的广播；只提取已允许的服务 UUID、Sidus 产品码与协议格式线索。浏览器无法访问并核实真实蓝牙地址，因此 Mesh Provisioning 产品码只标为候选，不能等同原生固件的完整校验；普通 Mesh Proxy / SLCK Light 不能证明 ACE 子型号。未知型号或证据冲突明确显示待确认。
- 参考 [Bluetooth SIG DIS](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/DIS_v1.2/out/en/index-en.html) 和 [Web Bluetooth 接口](https://webbluetoothcg.github.io/web-bluetooth/)。具体 Sidus 产品码表与 native C profile 在单元测试中核对。不会上传广播原始值、MAC 后缀、Network ID、设备名或密钥。
- 报告 schema 3 向后兼容：新增 `browser_ble.identity`，私有接收服务同步白名单和版本验证。已配对设备可能只广播代理服务；没有 DIS 或广播监听的浏览器仍可通过 USB 固件诊断。


## v0.6.0 单次控制验证（显式操作）

- 网页直连：仅测试者在连接前明确选择 PavoTube II 6C 且原有 UART 亮度回读成功时，开放「测试一次变暗并恢复」。先新读实际亮度，当前亮度 2–100% 才发送一次降至一半的指令，约 700ms 后恢复。若第一次发送未确认，也尝试恢复；通过真实回读分别标记降亮和恢复是否确认。若断线导致恢复未确认，应使用原控制器恢复。不会向通用 Mesh GATT 服务写入任意控制报文。
- USB 真实固件：需要包含 `MESH TEST LIST` / `MESH TEST PULSE <slot>` 的固件。浏览器列出已配对灯位；只有指定的最近有亮度反馈、在线且原本点亮的连续光灯位才可测试。固件要求总控 100%、未熄灯、未扫描或配网，无 FX 或闪光灯模式。原始输出取本机最近状态；只降低，随后尝试恢复，无配对修改。如控制状态在测试期间被更改，避免用旧值覆盖新状态。回执仅表示发送结果，真实灯光变化需用户目视确认。
- 用户可选择“看到了变化 / 没看到变化”，结果进入脱敏报告 `control_test`；不记录原始写入帧或身份密钥。模拟测试覆盖无自动写入、成功降亮与恢复、模糊发送失败后恢复及明确的固件测试命令。尚需真机确认。请勿直视灯具、不要在拍摄中测试、不要关闭网页或断开设备。


## v0.6.1 诊断保护

- 网页连接前须选择南光 PavoTube II 6C。若识别到其他品牌、型号、Sidus 线索、冲突或无法映射的设备自报型号，会跳过专用 UART 亮度查询和控制测试。仅有通用 UART 服务且缺少身份信息时，仍需用户核对实物。
- 降亮后若回读为原亮度和目标值以外的数值（包括 0），网页会保留当前输出并报告状态变化。若通信失败，仍尽力恢复。请核对实际灯光，无法确认时使用原控制器恢复。
- USB 控灯测试只接受等待期间指定灯位的第一条回执。当前串口协议没有请求编号，同一灯位超时后请先确认灯光并刷新灯位再试。
- 本地导出和服务器分别对备注等自由文本中的常见邮箱、手机号、IPv4、蓝牙地址及长十六进制串进行遮盖。分享前仍需检查内容。
