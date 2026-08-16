# ESP32-P4 边缘视觉分拣固件

本目录是智能快递分拣系统的 ESP32-P4 板端工程，使用 ESP-IDF、ESP-DL 和 LVGL 实现图像采集、两级视觉识别、包裹状态管理、三路电机控制、本地显示及以太网上报。

完整项目总览和上位机构建入口请返回[仓库根 README](../README.md)。

## 功能概览

- SC2336 MIPI CSI 摄像头采集与 ISP 处理；
- 一级面单检测、面单 ROI 裁剪和二级 Logo 分类；
- 支持极兔、韵达、中通三类包裹；
- S1/S2 光电传感器事件去抖和包裹状态跟踪；
- A/B/C 三路传送带 PWM 调度、交接延时和超时保护；
- 1024×600 LVGL 本地界面与 GT911 触摸；
- TCP 控制/遥测链路和 JPEG 图像链路；
- 可选屏幕 UVC 输出、系统资源监控与 JTAG 诊断。

## 软件架构

```text
main/system_init.c
  ├─ components/bsp/             LCD、触摸、摄像头、电机和传感器
  ├─ components/vision/          图像采集、ESP-DL 推理和结果发布
  ├─ components/Sorter_app/      包裹状态机与三路电机调度
  ├─ components/Ethernet_app/    控制、遥测和 JPEG 双 TCP 链路
  ├─ components/UI/              LVGL 页面、事件和生成资源
  ├─ components/system_monitor/  CPU、任务、内存与帧率监控
  └─ components/screen_uvc/      可选屏幕 UVC 输出
```

启动顺序由 `main/system_init.c` 统一编排。业务模块通过明确的状态/事件接口交互，视觉推理和电机安全控制均在板端完成，不依赖云端服务。

## 视觉与分拣流程

1. S1 触发后创建包裹对象并打开视觉窗口。
2. 一级模型定位面单区域，抑制包裹外观和传送带背景干扰。
3. 二级模型在面单 ROI 内识别快递公司，并将检测框映射回原图。
4. 视觉窗口内进行多帧置信度加权，形成包裹最终类别。
5. 调度器结合后续传感器事件和传送带占用状态执行分流。
6. 识别结果、运行指标和一次性 JPEG 快照通过以太网上报。

模型文件位于 `model/`：

| 文件 | 用途 |
| --- | --- |
| `waybill.espdl` | 一级面单检测模型 |
| `logo.espdl` | 二级快递 Logo 识别模型 |
| `*.bin` | 模型测试样本与模型分区资源 |

## 硬件环境

当前工程面向以下硬件组合：

| 模块 | 说明 |
| --- | --- |
| 主控 | ESP32-P4，项目配置使用 32 MB PSRAM |
| 显示 | 1024×600 MIPI DSI LCD |
| 触摸 | GT911 |
| 摄像头 | SC2336 MIPI CSI |
| 传感器 | 两路光电传感器 S1/S2 |
| 执行机构 | 三路直流电机及 PWM 驱动 |
| 网络 | 以太网直连 Qt 上位机 |

具体 GPIO、传感器有效电平、速度和超时参数以 `components/bsp/` 及 `components/bsp/include/sorter_debug_config.h` 为准。

## 环境要求

- ESP-IDF 5.5.x；
- ESP32-P4 工具链；
- Python 和 CMake（随 ESP-IDF 安装）；
- 对应开发板、摄像头、LCD、触摸与电机硬件。

依赖版本记录在 `dependencies.lock` 和 `main/idf_component.yml`。`managed_components/` 不纳入版本控制，由 ESP-IDF Component Manager 自动恢复。

## 构建与烧录

在已激活 ESP-IDF 环境的终端中执行：

```bash
cd ESP32P4_Detection
idf.py set-target esp32p4
idf.py build
idf.py -p <串口> flash monitor
```

常用清理命令：

```bash
idf.py fullclean
```

> [!WARNING]
> 工程包含电机自动控制逻辑。首次烧录或修改 BSP、传感器、电机调度代码后，应先断开机械负载进行验证。确认急停方式、PWM 方向、默认速度、传感器有效电平和超时保护正确后再带载运行。

## 网络协议

默认网络配置：

| 项目 | 默认值 |
| --- | --- |
| ESP32-P4 地址 | `192.168.10.2` |
| 上位机地址 | `192.168.10.1/24` |
| 控制/遥测端口 | TCP `5000` |
| 图像端口 | TCP `5001` |

图像链路使用固定 40 字节公共头，支持 V1 纯 JPEG 和 V2“图像元数据 + 检测框 + JPEG”。详细字段定义和上位机解析逻辑见[上位机 README](../esp32_host_no_inference/README.md)。

## 配置位置

| 配置 | 位置 |
| --- | --- |
| IDF 默认配置 | `sdkconfig.defaults` |
| Flash 分区 | `partitions.csv` |
| 组件依赖 | `main/idf_component.yml`、`dependencies.lock` |
| 模型 | `model/` |
| 分拣默认参数 | `components/bsp/include/sorter_debug_config.h` |
| 系统初始化 | `main/system_init.c` |
| UI 生成源码 | `components/UI/generated/` |

## 设计文档

- [视觉模型热切换](docs/superpowers/specs/2026-07-16-vision-model-hot-switch-design.md)
- [同帧图像与检测结果上传](docs/superpowers/specs/2026-07-16-same-frame-image-result-upload-design.md)
- [Qt 上位机 V2 图像显示](docs/superpowers/specs/2026-07-16-qt-host-v2-image-result-display-design.md)
- [ISP 参数控制](docs/superpowers/specs/2026-07-16-isp-settings-control-design.md)

## 调试与验证

- 构建检查：`idf.py build`；
- 串口或 RTT：确认初始化顺序、模型加载、传感器事件和调度状态；
- 无负载验证：分别检查传感器和每一路电机；
- 联调验证：检查上位机 TCP 连接、遥测、V2 JPEG 与控制回传；
- 完整链路：使用三类真实包裹验证识别、交接和分流。

`.codegraph/` 和 JTAG agentic 脚本属于可选开发辅助，不参与正常固件启动。

## 许可证

项目自有代码使用仓库根目录的 [MIT License](../LICENSE)。通过 ESP-IDF Component Manager 下载的第三方组件遵循各自许可证。
