# AC7925BE 编码模式与码率设置合并显示

2026-12-11。[编码模式控制报告](2026-12-11-ac7925be-codec-mode-controls.md)的界面跟进。适用硬件为 USBPods AC7925BE，网页使用工作区中的 React 19、TypeScript 5.9 和 Vite 7。验证用模拟设备版本为 `AC7925BE-8`、协议版本 3。本次仅修改网页组件，没有构建或刷写固件，未选择新的 UAC、LHDC 或 FFT 构建模式，也未连接实物设备。

## 显示规则

`sdk/apps/USBPods/web/src/components/AudioSection.tsx` 将 LHDC V5 和 LDAC 的重复界面收拢为同一套编码设置分组，每组包含编码模式、目标码率和共有说明，命令编号及保存行为沿用现有协议。

显示依据为 `detail.actual || detail.preference`：

- 已协商编码时，显示实际编码对应的设置，SBC 等没有可调参数的编码不显示这两个编码器的控件。
- 尚未协商时，按保存的编码偏好显示。
- 尚未协商且偏好为自动时，显示所有具备设置能力的受支持编码，供预先配置。
- 改变偏好但当前会话未重新协商时，仍显示实际编码的设置。

后端能力位图为零时隐藏模式控件；旧固件仍可独立显示 LHDC 目标码率。硬件 FFT 选项继续受能力位图控制。LDAC 保留按当前输出或 USB 采样率显示码率，以及采样率对照表。

## 主机验证

从 `sdk/apps/USBPods/web` 运行 `pnpm run build` 和 `pnpm test`，构建通过，4 个测试文件共 17 项通过。仓库根目录运行 `node sdk/apps/USBPods/tools/test_web.mjs`，固件数据夹具与前端解析检查通过。

额外检查脚本和日志位于：

- `tmp/codec-settings-ui/verify.mjs`
- `tmp/codec-settings-ui/verify.log`

复现命令（工作目录为 `sdk/apps/USBPods/web`）：

```powershell
node ../../../../tmp/codec-settings-ui/verify.mjs
```

脚本通过 Vite 加载实际组件，用 React 静态渲染检查 LHDC、LDAC、SBC、未协商时的 LDAC 偏好、未协商时的自动偏好、旧固件仅 LHDC 码率、缺少 LHDC 支持等七种状态。还检查 LDAC 在 44.1 kHz 下显示 909 kbps，以及四个控件分别向控制器提交命令 54、51、52、53，且保存标志为真。

这些是主机渲染与命令分发检查，没有验证浏览器视觉效果或真实硬件的保存、重连及播放行为。
