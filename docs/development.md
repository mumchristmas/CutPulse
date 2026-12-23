# CutPulse 固件开发与发布

## 版本管理

CutPulse 当前运行在 ESP-Mosaico 上，适配 WM-100。应用的版本独立于 Fusion 套件、XrizoHub 插件、WM-100 控制器和 ESP-Iris 的发布周期。外部软件版本只用于记录兼容性。

- 用户升级只看应用版本。唯一入口为根目录 `version.txt`，格式 `主版本.次版本.修订号`。兼容性破坏、向后兼容的功能、修复分别递增对应字段。相同版本发布后不替换内容。
- ESP-IDF 读取该文件生成应用描述符。实板直接显示运行中应用的版本，模拟器和 Iris 打包工具读取相同来源。Git 标签为 `v<版本>`，离线查看器随固件一同打包。
- WMJ1、WME2、WMT1 和 WMB1 是数据格式标识。仅在对应二进制布局变化时调整。历史 WMJ 保持 192 字节帧布局。

产品名为 CutPulse（切脉）。机型、硬件平台与产品名分别标识。用户下载的固件命名为 `cutpulse-mosaico-v<版本>.irisfw`，查看器为 `cutpulse-wmj-viewer-v<版本>.html`。为兼容既有安装，构建工程 ID、USB 标识、NVS 命名空间与 `/nand/wm100` 目录继续沿用原标识。WMJ 文件格式不变。

## 构建环境

把 [CutPulse 仓库](https://github.com/mumchristmas/CutPulse)检出到 [ESP-Mosaico Vibe 工作区](https://github.com/esp-mosaico/esp-mosaico-vibe) 的 `projects/wm100`。工作区和子模块提供 BSP、ESP-Iris 和工具。使用公开的工作区开发环境完成依赖初始化及配对。应用自身不携带凭据。

| 项目 | 已测试基线 |
| --- | --- |
| Vibe 工作区 | `9c647e224a7afd3c61de50a2c947eb2331ea1395` |
| BSP | `92216013548b15d39ee760a7fe7cd3d86a55f2f3` |
| 工具及 ESP-Iris | `6dd96954673960832a04c0d0b315a72cff4a69e6` |
| IDF | ESP32-S31，6.2.0 系列，`7b9cc1ac` |

在已初始化的开发环境、应用目录下运行。使用工作区提供的 ESP-Iris Python 环境构建系统包。

```sh
sh tests/check-discovery.sh
sh tests/check-settings.sh
sh tests/check-history.sh
sh tests/check-motion.sh
idf.py build
sh tests/run-map.sh
cmake --build build --target system-update-bundle
python3 tools/release.py --tag "v$(cat version.txt)"
```

在项目配置完成后用 `python3 tests/screen/run.py management` 验证记录管理。用 `WM_SIM_FIND_MULTI=1 python3 tests/screen/run.py findmultiple` 验证多机选择。部分历史回放测试依赖本地私有样本，样本、日志、设备截图及配对文件均不进仓库。内置演示可由 `python3 tools/demo.py` 重新生成。

## 停转进给与手动移动回归

运行 `sh tests/check-motion.sh` 验证停转 NC 进给、手动 F0 / T0、坐标系、断线与历史回读。安装 Playwright 后运行 `node tests/coordinates.cjs` 检查浏览器回放。两条命令均可追加原始 09 号 T33 标定文件的路径，在本地验证 413 个旧档机械坐标点。实机记录仅用于本地验证。

## 声音页回归

用 `python3 tests/screen/run.py basic` 检查暂停、继续和切页。用 `WM_SIM_BATCH=1 WM_SIM_JOBS="$(mktemp -d)" python3 tests/screen/run.py manual` 模拟一批加工，验证声音页点击不会中断录制。

实板未录制时打开「声音」，运行 `python3 tests/screen/device.py <设备ID> rolling`。该检查只读，要求同一次预览在 9 秒内新增超过 80 帧，且未触发录音或写入频谱存档。点「暂停频谱」后运行同一命令，将最后的参数替换为 `frozen`，帧数应保持不变。麦克风的定时诊断见[采集接口](../components/app_capture/README.md)。

## 发布检查

1. 生成目录 `dist/v<版本>/`，其中含系统更新包、离线 HTML 和 SHA256SUMS。校验工具核对标签、应用描述符、ELF、分区、组件哈希、包内文件以及绝对路径。错误版本会被拒绝。
2. 在没有采集或传输任务时用官方 [ESP-Iris 设备更新流程](https://github.com/esp-mosaico/esp-mosaico-utils/blob/main/mosaico-tools/docs/device-operations.md) 验证系统包。需要同时更新界面资源时使用 system-update。保留 Vibe Mode 和用户数据。单独的应用 bin 不含界面资源。
3. 核对重启前后设备身份、运行中固件的 ELF SHA-256、版本、机床设置和历史记录。验证手动查找真的收到回复，重启能直连，并确认网页服务与采集默认关闭。
4. 在相同提交创建对应 Git 标签并上传三份产物。下载端可执行 `shasum -a 256 --check SHA256SUMS`。发布说明分 Update 和 Fix。

## 重新生成演示

在仓库根目录运行 `python3 tools/demo.py` 生成设备内置数据，再运行 `python3 tools/showcase.py` 生成 [demo.html](demo.html)。演示使用同一组刀位和 96 频带数据，按平面、轮廓、通槽、沉孔、阶梯孔拆成五段。为展示刀位着色，省略了过渡移动、刀具半径补偿和实际加工时序。请勿将示例用作加工程序或选参依据。

装有 Playwright 和 Chromium 的开发机可运行 `node tests/showcase.cjs`。测试会离线打开 HTML，逐点比对设备数据，检查五段 CSV、错误文件和恢复示例。可通过环境变量 `CHROMIUM` 指定浏览器路径。

### 设备外观

[设备展示页](device.html)使用自建外观模型和六张模拟器截图，支持离线查看。模型仅用于展示，尺寸、材料和背面标识经过简化。以下步骤独立于固件构建。建模脚本会新建 Blender 场景，请用单独的 Python 进程运行。

```sh
# Python 3.11, bpy 4.3.0, numpy 1.26.4, rsvg-convert, Node.js
EXPORT=1 STEM=hero WIDTH=1450 SAMPLES=24 python3 tools/device/model.py
STEM=seat LCD=map WIDTH=1300 SAMPLES=20 AX=-.44 AY=-.39 ROLL=5 LENS=122 DIST=217 python3 tools/device/model.py
npm --prefix tools/device install
npm --prefix tools/device run build
```

模型、渲染图和本地工程写入 `evidence/showcase/`。构建脚本把 GLB、截图和 Three.js 一起打包到 `docs/device.html`。在浏览器打开 `tools/device/cover.html` 和 `tools/device/stage.html`，按 2 倍像素比导出 main 元素，即可更新封面和轴承座板配图。
