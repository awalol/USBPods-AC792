# AC792 SDK 编译与开发流程常见问题

本页整理自仓库根目录 `README.md` 原有的编译错误和常见问题条目，便于在不混入 README 调查结论的情况下查找处理方式。以下为通用操作说明，本次整理没有逐项重新复现。

## 编译错误

| 现象 | 处理方式 |
| --- | --- |
| `clang: command not found` | 安装杰理交叉编译工具链，并确认工具链目录已加入 `PATH`。Linux 工具链安装说明见 [杰理开发环境文档](https://doc.zh-jieli.com/Tools/zh-cn/dev_tools/dev_env/index.html)。 |
| `Too many open files` | Linux 链接阶段可先执行 `ulimit -n 8096`，再重试构建。 |
| `cannot find -lxxx` | 检查链接参数所需的预编译库是否存在于 `sdk/cpu/wl83/liba/` 或 `sdk/lib/`。 |
| `undefined reference to ...` | 检查应用是否启用了对应模块，以及 `sdk/apps/common/config/` 下的配置是否包含该功能。 |

## Windows 下找不到 `make`

在 Windows 上通过 `sdk/make_prompt.bat` 打开 SDK 预配置的命令行环境，再运行构建命令。

## 并行构建

可用 `-j` 指定并行任务数，例如在 `sdk/` 目录执行：

```bash
make ac792n_wifi_camera -j4
```

## 新建工程和调试

创建产品工程时，可从 `sdk/apps/` 中选择接近的方案工程作为起点，并按目标芯片调整 `board/wl83/` 下的板级配置。芯片型号选择可参考 `doc/硬件资料/AC792N系列芯片选型表`。

串口日志等级和输出通道由 `sdk/apps/common/config/log_config/` 配置。测量时序时，可使用未占用的 GPIO 输出调试波形。
