# 推理同帧图像与检测结果上传设计

日期：2026-07-16

## 背景

当前视觉链路由采集、显示和推理三个任务并行运行。检测任务通过 `vision_frame_peek_latest()` 获得 V4L2 mmap 缓冲的裸指针，推理结束后再使用该指针生成带框快照。由于 ringbuf 可能在此期间将缓冲归还给 V4L2，摄像头可能已经向同一地址写入后续帧，因此高速运动时存在“检测框属于推理帧、上传图像属于后续帧”的错位风险。

本次改造保持现有新包裹上升沿语义，但不再由设备端画框。设备上传进入推理的同一帧无框 JPEG，以及该帧全部面单框和 Logo 框的原图坐标；上位机将图像和检测结果作为一个不可拆分对象进行解析和绘制。

## 目标

- 模型输入像素与上传 JPEG 的源像素来自同一个不可变帧副本。
- 原始分辨率固定为摄像头输出的 `1024×600 RGB888`。
- 使用 ESP32-P4 PPA SRM + 2D-DMA 完成整帧 1:1 复制，不使用 CPU `memcpy` 搬运整帧。
- 检测框保持 `1024×600` 原图坐标，不在设备端缩放或绘制。
- 保持“面单和 Logo 同时命中的新包裹上升沿只发送一次”。
- JPEG、框、分类和时间戳通过同一个 v2 图像事务发送。
- JPEG、网络断连和发送拥塞不得阻塞视觉推理任务。

## 非目标

- 不修改模型、二阶段检测、类别映射、分拣提交和本地 LCD 时间戳对齐逻辑。
- 不改为连续视频流，也不为每次推理上传图像。
- 不兼容旧版仅 JPEG 的 v1 图像协议，固件与上位机同步升级。
- 本阶段不纳入 100 包高速验收、长时间压力测试或性能指标门槛。

## 当前硬件与资源事实

- 摄像头输出为 `1024×600 RGB888`，目标 30 FPS。
- V4L2 当前申请 5 个 mmap 缓冲，vision ringbuf 深度为 `5-2=3`。
- 板载 PSRAM 最大 32 MiB，当前配置支持 PSRAM DMA。
- PPA 驱动支持 RGB888、PSRAM 输出、`scale_x=1.0f`、`scale_y=1.0f` 的 1:1 硬件搬运。
- PPA 阻塞事务在内部等待完成信号量，不由 CPU 忙循环复制像素。

## 总体数据流

```text
V4L2 最新帧
    ↓ acquire/pin
PPA 1:1 复制到稳定 RGB 帧槽
    ↓ PPA 完成立即 release/unpin V4L2 帧
模型在稳定帧槽上推理
    ↓
非上升沿：释放 RGB 槽
    ↓
上升沿：稳定 RGB 槽 + 全部原图框进入编码队列
    ↓
1024×600 无框 JPEG 编码
    ↓
JPEG 槽保存压缩图和同帧元数据，释放 RGB 槽
    ↓
TCP 发送 v2 公共头 + 元数据 + 框数组 + JPEG
    ↓
上位机原子解析 ImageResult 并画框
```

## V4L2 帧短期所有权

### 接口

新增短期帧引用接口，检测任务不再直接使用无所有权的 `vision_frame_peek_latest()`：

```c
bool vision_frame_acquire_latest(vision_frame_ref_t *out);
void vision_frame_release(vision_frame_ref_t *ref);
```

`vision_frame_ref_t` 携带 `vision_frame_t`、V4L2 缓冲地址和本次帧的 `frame_id`。`frame_id` 在 fetch 任务每次 DQBUF 后递增并写入 ring 条目，用于区分同一 mmap 地址的不同代帧。

### acquire

在 ring mutex 内完成：

1. 找到最新 ring 条目。
2. 对该缓冲的 pin 记录递增引用计数。
3. 返回帧信息、缓冲地址和 `frame_id`。
4. 释放 ring mutex。

### ring 回收

ring 弹出最旧条目时：

- 未被 pin：出锁后立即调用 `cam_sensor_return_frame()`。
- 已被 pin：从 ring 移除并标记 `pending_return`，暂不 QBUF。

pin 状态使用容量为 `CAM_FB_COUNT` 的固定表，不在运行时动态分配。

### release

在 ring mutex 内按“缓冲地址 + frame_id”匹配 pin 记录并递减引用计数。如果引用计数变为 0 且存在 `pending_return`，则取出缓冲地址、清理记录，并在 mutex 外调用 `cam_sensor_return_frame()`。

任何已 acquire 的路径都必须 release。PPA 复制失败时也必须先 release，再释放 RGB 槽。

## PPA 稳定帧复制

### 输出帧槽

稳定帧槽通过以下能力分配：

```c
MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT
```

地址和长度按 64 字节对齐。单槽大小为：

```text
1024 × 600 × 3 = 1,843,200 字节
```

### 事务配置

PPA SRM 输入和输出均为 `1024×600 RGB888`：

```text
rotation = 0
scale_x  = 1.0
scale_y  = 1.0
mode     = PPA_TRANS_MODE_BLOCKING
```

阻塞模式仅让检测任务等待 PPA 完成中断；CPU 可调度其他任务。PPA 返回成功后，稳定槽才允许进入推理，随后立即 release 原始 V4L2 帧。

沿用当前独立的 snapshot PPA client，将其职责改为“推理帧固定复制”；显示任务继续使用现有显示 PPA client。首版不增加异步回调、抢占或自定义 PPA 调度。

## 稳定 RGB 帧池

使用 3 个固定 RGB 槽，每个槽包含：

- `1024×600 RGB888` 缓冲；
- 状态；
- `frame_id`；
- 采集时间戳；
- 最多 8 个原图检测框；
- 最佳 Logo 类别与置信度；
- 推理耗时。

状态转换只有两条合法路径：

```text
FREE → COPYING → INFERENCING → FREE
FREE → COPYING → INFERENCING → ENCODE_PENDING → ENCODING → FREE
```

检测任务只以非阻塞方式取得 `FREE` 槽。无空槽时跳过本轮，不等待编码或网络。

每个 RGB 槽约 1.76 MiB，三个槽约 5.27 MiB。JPEG 编码完成后立即释放 RGB 槽，TCP 发送阶段只持有压缩 JPEG，不继续占用 RGB 槽。

## 推理与上升沿

检测任务改为在稳定槽的 `rgb888` 上调用 `vision_model_run()`。检测结果 `dets[]` 始终保持原图坐标。

保持当前上升沿判断：

- 检测关闭：清除命中保持状态。
- 同时存在最佳面单框和最佳 Logo 框：更新保持状态。
- `s_display_has_last_hit` 从 false 变为 true 时触发一次上传。
- 同一包裹持续命中时不重复上传。
- 连续 miss 达到现有阈值后重新允许下一次上升沿。

上升沿触发时，把稳定槽及本次全部面单框和 Logo 框提交给 JPEG 编码任务。非上升沿或未完整命中的槽在推理结束后立即恢复 `FREE`。

本地 LCD 继续使用现有 ESP-WHO 风格的结果队列和时间戳近似对齐，不改为持有稳定 RGB 槽。

## JPEG 编码与背压

JPEG 参数：

```text
输入：1024×600 RGB888 无框图
质量：85
色度采样：4:4:4
旋转：0°
```

JPEG 队列继续使用 2 个槽。考虑 `1024×600`、质量 85、4:4:4 的最坏输出，单个 JPEG 输出槽上限改为 1 MiB。编码器返回失败或输出空间不足时丢弃本次上传并释放 RGB 槽，不发送截断 JPEG。

编码任务开始前先非阻塞取得空闲 JPEG 槽：

- 有空槽：`ENCODE_PENDING → ENCODING`，编码完成后复制少量元数据并释放 RGB 槽。
- 无空槽：丢弃本次上传并立即释放 RGB 槽。
- 图像 TCP 未连接或图像上报关闭：不提交编码，直接释放 RGB 槽。

TCP 待发送 JPEG 超过现有 15 秒过期时间后丢弃。发送失败释放当前 JPEG 槽、清空待发送队列并重连，不反压检测任务。

## v2 图像结果协议

固件与上位机同步切换到 v2，不保留 v1 图像解析。线上多字节整数固定为小端序。协议结构使用 packed 定义并增加编译期尺寸断言。

一个逻辑事务按顺序发送：

```text
[40B 公共头]
[32B 图像结果元数据]
[N × 16B 检测框]
[JPEG 数据]
```

发送时不拼接大连续缓冲，而是依次发送公共头、元数据、框数组和 8 KiB 分块 JPEG。TCP 接收端按长度恢复一个逻辑事务。

### 40 字节公共头

沿用现有公共头字段：

```text
magic        = 0x32505345
version      = 2
type         = 0x01（IMAGE_RESULT）
header_size  = 40
seq          = 递增发送序号
timestamp_ms = 发送时 Unix 毫秒
payload_len  = 32 + box_count × 16 + jpeg_len
width        = 1024
height       = 600
pixel_format = 2（JPEG）
reserved     = 0
reserved2    = 0
```

### 32 字节图像结果元数据

| 字段 | 类型 | 含义 |
|---|---:|---|
| `frame_id` | `uint32_t` | 本次原始帧编号 |
| `capture_timestamp_us` | `uint64_t` | fetch 采集单调时钟 |
| `jpeg_len` | `uint32_t` | JPEG 长度 |
| `box_count` | `uint16_t` | 框数，最大 8 |
| `primary_class_id` | `uint16_t` | 最佳 Logo 类别，0/1/2 |
| `primary_confidence` | `uint16_t` | 最佳 Logo 置信度，0～1000 |
| `infer_time_ms` | `uint16_t` | 本帧推理耗时 |
| `source_width` | `uint16_t` | 1024 |
| `source_height` | `uint16_t` | 600 |
| `meta_size` | `uint16_t` | 32 |
| `box_size` | `uint16_t` | 16 |

### 16 字节检测框

| 字段 | 类型 | 含义 |
|---|---:|---|
| `stage` | `uint8_t` | 0=面单，1=Logo |
| `category` | `uint8_t` | 对应阶段类别 |
| `score` | `uint16_t` | 置信度，0～1000 |
| `x1` | `uint16_t` | 左上 X |
| `y1` | `uint16_t` | 左上 Y |
| `x2` | `uint16_t` | 右下 X |
| `y2` | `uint16_t` | 右下 Y |
| `flags` | `uint16_t` | 当前为 0 |
| `reserved` | `uint16_t` | 当前为 0 |

坐标为 `1024×600` 原图闭区间坐标：X 为 0～1023，Y 为 0～599。设备端在写入协议前执行 clip，并保证 `x1<=x2`、`y1<=y2`。

## 上位机处理

TCP 接收线程必须完整接收并校验一个 v2 事务，再构造单个 `ImageResult`：

```text
ImageResult
├── frame_id
├── capture_timestamp_us
├── 1024×600 JPEG/解码图像
├── boxes[]
├── primary_class_id
├── primary_confidence
└── infer_time_ms
```

JPEG 和 boxes 不得通过两个独立异步 UI 事件更新。UI 必须以同一个 `ImageResult` 在同一 canvas 或同一渲染流程中绘制。

若保持比例缩放显示，上位机按实际图像显示区域计算 `scale_x`、`scale_y` 和 letterbox 偏移，不能直接使用整个控件尺寸。颜色沿用当前规则：面单绿色；Logo 类别 0 红色、1 黄色、2 蓝色。

上位机至少校验：magic、version、type、固定结构尺寸、`box_count<=8`、JPEG 长度、payload 长度关系、图像尺寸、坐标范围和坐标顺序。事务不完整或校验失败时丢弃整张图，不沿用上一张图的框。

## 错误处理与资源不变量

- acquire 成功后必须 release，PPA 失败也不例外。
- RGB 槽必须最终恢复 `FREE`，或明确转交给编码任务。
- JPEG 槽必须最终恢复空闲，发送失败不得遗留 `sending` 状态。
- PPA、RGB 槽、JPEG 槽和网络任一失败只影响本次上传，不阻断视觉、本地显示和分拣。
- 不允许 CPU `memcpy` 整张 `1024×600 RGB888` 作为 PPA 失败回退；PPA 失败直接丢弃本帧。

## 基本验证

本阶段只执行以下验证：

1. 固件完整构建通过，无新增编译警告。
2. 静止包裹上升沿只发送一个 v2 图像事务。
3. 上位机解码得到 `1024×600` 无框 JPEG，并能用同一事务内的框正确绘制。
4. `frame_id`、分类、置信度和框数量与设备日志一致。
5. 同一包裹持续命中不重复发送；包裹离开并满足 miss 阈值后，下一包裹可再次触发。
6. 关闭图像上报或断开图像 TCP 时，视觉推理和本地显示继续运行。
7. 人为占满 JPEG 队列时，本次上传被丢弃，检测任务不等待。
8. PPA 复制失败注入路径能 release V4L2 帧并释放 RGB 槽。

100 包高速测试、长时间压力测试和正式性能门槛留待后续单独安排。

## 已确认决策

- 上传图像为 `1024×600`、JPEG 质量 85、无设备端画框。
- 上传本次推理的全部面单框和 Logo 框。
- 框使用 `1024×600` 原图坐标。
- 保留新包裹上升沿发送语义。
- 使用 PPA 1:1 硬件复制，PPA 完成前短期 pin V4L2 源帧。
- 使用三个稳定 RGB 槽，视觉任务不等待编码或网络。
- 图像和检测结果使用一个 v2 原子事务。
- 固件和上位机同步升级，不兼容 v1。
