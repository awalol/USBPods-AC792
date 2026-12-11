# AC7925BE 编码默认值与首选编码设置显示

2026-12-11。这是[编码模式控制报告](2026-12-11-ac7925be-codec-mode-controls.md)及[设置合并显示报告](2026-12-11-ac7925be-codec-settings-display.md)的跟进，替代后者“实际编码优先”的显示规则。适用目标为 `ac792n_USBPods`，硬件为 AC7925BE；固件版本仍为 `AC7925BE-8`，协议版本 3。网页主机验证使用演示设备，并未连接实物硬件或耳机。

## 默认值和已有配置

`sdk/apps/USBPods/settings.c` 的新建／恢复默认配置将 LHDC 目标码率设为 400 kbps。启用 `LDAC=1 LDAC_HW_FFT=1` 时，LDAC 默认模式设为硬件 FFT 优化；不含 LDAC 硬件后端的构建仍默认软件编码。LDAC 的 HQ 档位和 LHDC 的默认硬件 FFT 选择保持原有行为。网页默认标注及演示数据同步调整，软件后端专用固件将软件编码标为默认。

不更改设置版本或 VM 布局。已有 v4／v5 配置保留用户已保存的 LDAC 模式和 LHDC 码率，包括软件模式或 256 kbps；不以新的出厂默认覆盖这些选择。v1 初始化新增字段、v2 补充 LHDC 码率、v2／v3 补充 LDAC 模式时使用新默认值。切换至软件后端专用固件时仍按原规则清除不支持的硬件模式位。

## 界面显示规则

`sdk/apps/USBPods/web/src/components/AudioSection.tsx` 改用 `detail.preference || detail.actual`：

- 指定首选 LDAC／LHDC 时，显示该编码的模式与码率，无需等待耳机连接；即使耳机正在使用另一种编码也优先显示已选编码。
- 指定首选 SBC 时，隐藏 LDAC／LHDC 设置。
- 首选为自动时，跟随实际协商编码；尚未协商则显示所有受支持且具有设置能力的编码。

固件能力检查继续保留，不能通过选择不受支持的编码发送无效命令。未发布 LHDC 模式能力的旧固件仍可显示原有码率控件。显示已选编码的设置不表示当前耳机已切换编码，已有协商结果和待重连提示仍独立显示。

## 主机验证

从仓库根目录运行以下脚本，全部通过：

```powershell
python sdk/apps/USBPods/tools/test_ldac_settings.py
python sdk/apps/USBPods/tools/test_protocol.py
node sdk/apps/USBPods/tools/test_web.mjs
pnpm --dir sdk/apps/USBPods/web test
pnpm --dir sdk/apps/USBPods/web run build
```

设置脚本编译并运行 LDAC／LHDC 硬件 FFT 开关的四种组合，验证空 VM 默认值、v4 迁移、已有软件／256 kbps 选择保留、v5 读回、设备槽保留、恢复默认和 CRC。协议测试同步检查 v1／v2／v3 迁移后的新默认值，后续用户主动设置的 256 kbps 和模式仍按原协议读回。

网页 5 个测试文件共 31 项通过，包含新增的 14 项组件测试，覆盖连接前选择、偏好与实际编码不同、自动偏好、SBC、软件专用能力、默认标注、旧 LHDC 码率控制及不受支持的编码。生产构建通过，工具输出 Vite `7.3.8`、Vitest `3.2.7`。主机日志为 `tmp/codec-defaults-preference/` 下的 `settings.log`、`protocol.log`、`web-fixtures.log`、`web-tests.log` 和 `web-build.log`。

## 固件构建与验证边界

Windows 杰理 pi32v2 工具链的 `ac792n_USBPods` 构建和链接通过：

```powershell
sdk/tools/utils/make.exe -C sdk UAC=2 LHDC=1 LDAC=1 LHDC_HW_FFT=1 LDAC_HW_FFT=1 -j8
```

日志为 `tmp/codec-defaults-preference/build-uac2.log`，共享输出为 `sdk/cpu/wl83/tools/sdk.elf` 等原有路径。本轮没有刷机、设备控制或真实耳机播放验证；不能将主机迁移／渲染测试或成功链接视为硬件 FFT 播放与重连的板端结果。
