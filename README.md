# ESP32-P4 智能快递分拣系统

基于 ESP32-P4、ESP-DL、LVGL 与 Qt 6 构建的端到端智能快递分拣系统。板端完成图像采集、两级视觉推理、包裹状态跟踪和三路电机调度；桌面上位机负责实时监控、历史统计、远程控制，并可选接入 DeepSeek 进行数据分析。

本项目覆盖嵌入式视觉、实时控制、网络协议、桌面应用和云端大模型接入，适合作为 ESP32-P4 边缘 AI 与软硬件协同开发的参考工程。

## 项目亮点

| 方向 | 实现 |
| --- | --- |
| 边缘 AI | ESP32-P4 本地运行 ESP-DL，采用“面单检测 -> ROI Logo 分类”两级级联方案 |
| 分拣闭环 | 光电传感器、视觉结果和包裹状态机协同，驱动 A/B/C 三段传送带 |
| 板端交互 | 1024×600 LCD + LVGL，展示画面、识别结果、运行指标和设备设置 |
| 桌面上位机 | Qt Quick/QML + C++，支持图像、检测框、遥测、历史记录和远程控制 |
| 双链路通信 | TCP 5000 传输控制/遥测，TCP 5001 传输带元数据的 JPEG 快照 |
| AI 数据分析 | 上位机可选直连 DeepSeek，根据当前数据和本地历史统计回答问题 |
| 工程验证 | 上位机提供协议、历史数据库和 AI 会话服务测试 |

## 系统架构

```mermaid
flowchart LR
    Camera[SC2336 摄像头] --> Vision[ESP-DL 两级视觉]
    Sensor[光电传感器 S1/S2] --> Sorter[包裹状态机]
    Vision --> Sorter
    Sorter --> Motor[三路电机 A/B/C]
    Vision --> UI[LVGL 板端界面]
    Sorter --> UI
    UI --> Ethernet[Ethernet 双 TCP 链路]
    Ethernet <--> Host[Qt 6 上位机]
    Host --> History[(SQLite 历史数据)]
    Host -. 可选 .-> DeepSeek[DeepSeek API]
```

一次包裹的主要处理流程：

1. S1 检测包裹进入视觉区域，调度器建立包裹状态。
2. 一级模型定位面单，二级模型在面单 ROI 内识别极兔、韵达或中通。
3. 多帧结果在视觉窗口内进行置信度加权，形成最终类别。
4. 调度器结合 S2 事件、传送带占用和超时状态决定分流动作。
5. 板端显示识别结果，并向上位机发送遥测、状态和 JPEG 快照。

## 仓库结构

```text
.
├── ESP32P4_Detection/          # ESP-IDF 固件、LVGL UI、ESP-DL 模型和分拣控制
├── esp32_host_no_inference/    # Qt 6 桌面上位机
├── .codegraph/                 # CodeGraph 工程索引（可选开发辅助）
├── CONTRIBUTING.md             # 贡献和验证约定
└── LICENSE                     # MIT License
```

进一步阅读：

- [ESP32-P4 板端说明](ESP32P4_Detection/README.md)
- [Qt 6 上位机与通信协议](esp32_host_no_inference/README.md)
- [视觉模型热切换设计](ESP32P4_Detection/docs/superpowers/specs/2026-07-16-vision-model-hot-switch-design.md)
- [同帧图像与检测结果上传设计](ESP32P4_Detection/docs/superpowers/specs/2026-07-16-same-frame-image-result-upload-design.md)

## 技术栈

| 层级 | 技术 |
| --- | --- |
| MCU / SDK | ESP32-P4、ESP-IDF 5.5.x、FreeRTOS |
| 视觉推理 | ESP-DL、两级检测/分类模型 |
| 板端 UI | LVGL 9.5、GT911 触摸、MIPI DSI LCD |
| 图像采集 | SC2336、MIPI CSI、ISP、JPEG |
| 执行控制 | GPIO、PWM、光电传感器、包裹状态机 |
| 网络 | Ethernet、TCP、自定义二进制协议、JSON 控制协议 |
| 上位机 | Qt 6.5+、Qt Quick/QML、C++17、SQLite |
| 云端分析 | DeepSeek Chat Completions API（可选） |

## 快速开始

### 1. 克隆仓库

```bash
git clone https://github.com/XDL1234/ESP32-P4-Express-Sorting-System.git
cd ESP32-P4-Express-Sorting-System
```

### 2. 构建 ESP32-P4 固件

准备 ESP-IDF 5.5.x 环境后执行：

```bash
cd ESP32P4_Detection
idf.py set-target esp32p4
idf.py build
idf.py -p <串口> flash monitor
```

ESP-IDF Component Manager 会依据 `dependencies.lock` 和 `main/idf_component.yml` 下载依赖。模型与模型分区资源位于 `ESP32P4_Detection/model/`。

> [!WARNING]
> 固件包含电机控制。首次运行前请断开电机负载，检查 GPIO、传感器有效电平、运动方向、急停方式和速度上限，再进行带载测试。

### 3. 构建 Qt 上位机

要求 Qt 6.5+（Quick、QuickDialogs2、Network、Sql、Test）、CMake 3.16+ 和 Ninja。

在 Qt 开发终端中执行：

```bash
cmake -S esp32_host_no_inference -B esp32_host_no_inference/build/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build esp32_host_no_inference/build/release
```

也可以直接使用 Qt Creator 打开 `esp32_host_no_inference/CMakeLists.txt`。若 CMake 无法定位 Qt，请通过 `CMAKE_PREFIX_PATH` 指向本机 Qt 安装目录。

### 4. 配置网络

默认采用板端直连上位机的静态网络：

| 节点/链路 | 默认配置 |
| --- | --- |
| 上位机网卡 | `192.168.10.1/24` |
| ESP32-P4 | `192.168.10.2` |
| 控制与遥测 | TCP `5000` |
| JPEG 图像 | TCP `5001` |

请允许上位机程序访问专用/可信网络，并在防火墙中放行 TCP 5000 和 5001。

### 5. 可选：配置 DeepSeek

上位机的“AI 分析”页面可以配置 DeepSeek 官方接口：

```text
API URL: https://api.deepseek.com/chat/completions
Model:   deepseek-chat
```

API Key 由用户在本机界面配置，不应写入代码或提交到仓库。当前实现只上传回答问题所需的结构化运行数据，不上传 JPEG 图片或 SQLite 数据库文件。

## 测试

上位机测试覆盖通信协议、历史数据库和 AI 会话服务：

```bash
cmake -S esp32_host_no_inference -B esp32_host_no_inference/build/debug -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build esp32_host_no_inference/build/debug
ctest --test-dir esp32_host_no_inference/build/debug --output-on-failure
```

板端验证依赖实际 ESP32-P4、摄像头、显示屏、传感器和电机接线。修改 BSP 或执行机构逻辑后，应至少完成无负载启动、传感器输入、单路电机和完整分拣链路验证。

## 数据与隐私

- DeepSeek API Key 保存在上位机本机设置中，不属于仓库内容。
- 上位机运行时生成的图片、遥测日志和 SQLite 历史数据库不应提交。
- `.codegraph` 是开发辅助索引，不参与固件或上位机运行；源码变化后可重新生成索引。
- `build/`、`managed_components/` 等可重建目录通过 `.gitignore` 排除。

## 贡献与维护

欢迎通过 Issue 报告可复现的问题，或通过 Pull Request 提交小而明确的改进。提交前请阅读 [CONTRIBUTING.md](CONTRIBUTING.md)，并说明所使用的开发板、ESP-IDF/Qt 版本、复现步骤和验证结果。

## 许可证

项目自有代码使用 [MIT License](LICENSE)。第三方组件遵循各自许可证；ESP-IDF Component Manager 下载的依赖不直接收录在本仓库中。
