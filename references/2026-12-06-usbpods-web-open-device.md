# USBPods 网页无法打开设备

## 环境与现象

- 日期：2026-12-06
- 目标硬件：AC7925BE USBPods，USB VID/PID `3654:7926`
- 网页：`sdk/apps/USBPods/web/index.html`、`app.js`、`protocol.mjs`
- 浏览器：Google Chrome `158.0.8127.108`
- 复现方式：从文件资源管理器直接打开 `index.html`，点击“连接配置设备”。

用户控制台记录显示浏览器从 `file:///.../web/app.js` 加载模块失败，原因是页面来源为 `null`，触发 CORS 限制。`app.js` 未执行，因此它没有给连接按钮注册 WebHID/WebUSB 点击处理器，设备选择器不会弹出。

## 修复

网页增加启动提示，并在 `file:` 地址下说明如何启动本地 HTTP 服务。连接按钮初始禁用，只有模块成功初始化后才按浏览器支持的接口启用。模块导入失败时，页面状态区显示加载错误。

在仓库根目录运行：

```powershell
python -m http.server 8765 --bind 127.0.0.1 --directory sdk/apps/USBPods/web
```

然后打开 `http://localhost:8765/` 并点击 WebHID 连接按钮。

## 验证

- Node.js 执行页面启动脚本的 `file:` 分支，确认状态区显示本地服务地址，两种连接按钮的初始状态均为禁用。
- PowerShell `Invoke-WebRequest` 确认 `GET /`、`GET /app.js`、`GET /protocol.mjs` 均返回 HTTP 200，两个 JavaScript 资源的 MIME 类型为 `text/javascript`。本地日志见 `tmp/usbpods-web-open/server.stderr.log`。
- `node sdk/apps/USBPods/tools/test_web.mjs` 通过。
- Windows HID 探测读到固件版本 `AC7925BE-2`、capability platform 3 和 UAC1 播放状态。日志见 `tmp/usbpods-web-open/hid-read.log`。

## 证据边界

根因来自用户提供的 Chrome CORS 错误。HTTP 静态资源和前端协议单测已验证。浏览器设备授权选择器仍需在 `http://localhost:8765/` 页面上由用户点击确认后实测。
