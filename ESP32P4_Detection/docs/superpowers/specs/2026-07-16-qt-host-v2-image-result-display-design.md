# Qt 上位机 V2 图像结果显示设计

日期：2026-07-16

## 目标

修改 `E:\Esp-Qt`，使其保持现有 V1 控制、指标和仿真消息处理，同时接收固件图像端口发送的 V2 ImageResult 事务。上位机必须把 JPEG、主分类和全部检测框作为同一帧数据更新，并在当前预览及历史记录中按原图坐标正确叠加检测框。

## 协议兼容范围

公共头固定为 40 字节、小端序：

```text
magic        uint32  0x32505345
version      uint16
packet_type  uint16
header_size  uint32  40
seq          uint32
timestamp_ms uint64
payload_len  uint32
width        uint16
height       uint16
pixel_format uint16
reserved     uint16
reserved2    uint32
```

版本规则不是全局升级：

- `type=0x01` 图像事务允许 `version=2`；
- 其他控制、指标、检测 JSON 和仿真消息继续要求 `version=1`；
- 未知版本或版本与消息类型不匹配时，从 magic 重新同步，不把异常长度用于分包。

图像 V2 payload：

```text
[32B ImageMetaV2]
[box_count × 16B ImageBoxV2]
[jpeg_len B JPEG]
```

`ImageMetaV2`：

```text
frame_id                  uint32
capture_timestamp_us      uint64
jpeg_len                  uint32
box_count                 uint16
primary_class_id          uint16
primary_confidence_x1000  uint16
infer_time_ms             uint16
source_width              uint16
source_height             uint16
meta_size                 uint16
box_size                  uint16
```

`ImageBoxV2`：

```text
stage       uint8
category    uint8
score_x1000 uint16
x1          uint16
y1          uint16
x2          uint16
y2          uint16
flags       uint16
reserved    uint16
```

## 接收与校验

`HostNetworkWorker` 继续维护控制和图像两个独立 TCP 字节流缓冲。解析公共头时保存 `version`，按 `type` 验证允许的版本。只有收齐 `40 + payload_len` 字节后才处理事务。

V2 图像处理必须在发出 UI 信号前完成以下校验：

- 公共头 `type=0x01`、`version=2`、`pixel_format=JPEG(2)`；
- `width/height` 非零，并与 metadata 的 `source_width/source_height` 一致；
- `meta_size=32`、`box_size=16`、`box_count<=8`；
- `payload_len == 32 + box_count×16 + jpeg_len`；
- JPEG 非空，以 `FF D8` 开头；
- 每个框满足 `x1<=x2`、`y1<=y2` 且坐标不超过原图闭区间边界；
- `primary_confidence_x1000` 和框 `score_x1000` 显示前限制到 `0..1000`。

任一校验失败时丢弃整个图像事务并记录一条错误日志，不更新上一帧图像、分类或框。

## 同帧数据流

接收线程解析完成后一次性发出包含以下内容的信号：

```text
frame_id
source_width / source_height
primary_class_id
primary_confidence_x1000
infer_time_ms
boxes[]
jpeg
```

`HostController` 在同一个槽函数中：

1. 保存原始 JPEG；
2. 把 V2 boxes 转换为 QML 使用的检测对象；
3. 同时更新 `currentDetections`、主类别、置信度和帧信息；
4. 把图片 URL、分类和该帧 detections 一起写入历史记录。

不得继续用独立 Detection JSON 的旧框覆盖 V2 图像对应的框。Detection JSON 可继续用于无图像遥测，但 V2 图像到达时以事务内框为当前预览的权威数据。

## 检测对象模型

QML 检测对象包含：

```text
stage       0=面单，1=Logo
category    对应阶段类别
confidence score_x1000 / 1000.0
x           x1 / source_width
 y          y1 / source_height
w           (x2 - x1 + 1) / source_width
h           (y2 - y1 + 1) / source_height
label       面单或快递类别名称
color       ESP-WHO 对应颜色
```

颜色和绘制顺序复刻固件当前 ESP-WHO 风格：

- 第一遍面单框：绿色；
- 第二遍 Logo 框：类别 0 红色、类别 1 黄色、类别 2 蓝色；
- Logo 框覆盖面单框；
- 坐标使用 `1024×600` 原图闭区间语义。

## QML 显示与坐标映射

`DetectionStage.qml` 的图片使用 `Image.PreserveAspectFit`。检测框不能按整个面板直接缩放，必须绑定到实际图片显示区域：

```text
scale = min(image_item_width / source_width,
            image_item_height / source_height)
display_width  = source_width  × scale
display_height = source_height × scale
offset_x = image_item_x + (image_item_width  - display_width)  / 2
offset_y = image_item_y + (image_item_height - display_height) / 2
```

框位置和尺寸按该 `display_width/display_height` 计算。图片尚未 Ready、原图尺寸为零或叠加开关关闭时不显示框。

当前预览使用 `host.currentDetections`；用户选中历史记录时使用该记录自己的 `detections`，确保历史图与历史框同帧。

## 文件修改范围

- `E:\Esp-Qt\packetprotocol.h/.cpp`：公共头保留版本字段，按消息类型校验 V1/V2，增加 V2 metadata/box 解析定义。
- `E:\Esp-Qt\hostnetworkworker.h/.cpp`：解析并校验完整 V2 ImageResult，发出单一同帧信号。
- `E:\Esp-Qt\hostcontroller.h/.cpp`：接收同帧数据、保存 JPEG、更新当前框和历史框。
- `E:\Esp-Qt\DetectionStage.qml`：按 PreserveAspectFit 实际区域映射和按阶段/类别着色。
- `E:\Esp-Qt\DetectionPage.qml`：沿用当前/历史 detections 选择逻辑，不增加新的页面结构。
- `E:\Esp-Qt\CMakeLists.txt`：仅在增加协议解析测试目标时修改；不引入第三方依赖。

## 验证

1. 用固定 V1 metrics 包确认控制/指标解析没有回归。
2. 用固件协议构造 V2 两框测试向量，确认 metadata、框和 JPEG 边界解析正确。
3. 测试分段输入：公共头、metadata、框和 JPEG 被任意拆成多次 TCP read，最终只产生一次完整帧。
4. 测试异常长度、错误结构尺寸、越界框和非 JPEG 数据均被整帧丢弃。
5. 构建 Qt 应用成功，无新增编译警告。
6. 启动应用，确认当前图像能显示全部框；窗口改变尺寸时框始终贴合图像而非面板边缘。
7. 点击历史记录，确认图片、分类和框一起切换到所选帧。
8. 关闭叠加开关后只隐藏框，不修改或重新保存 JPEG。

## 已确认决策

- 固件保持现有 V2 ImageResult 格式，不改发送端。
- 上位机兼容 V1 非图像消息和 V2 图像消息。
- 显示全部面单框与 Logo 框。
- 原始 JPEG 与框分离保存，QML 动态叠加。
- 使用实际 PreserveAspectFit 显示区域处理 letterbox 偏移。
- 当前预览和历史记录都使用各自同帧框数据。
