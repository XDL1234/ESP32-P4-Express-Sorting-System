# ESP32-P4 ISP 实时 UI 设置方案

## 1. 目的与适用范围

本文用于指导本项目后续实现 LVGL 屏幕实时调节摄像头画面。

当前方案只覆盖适合终端用户实时操作的参数：

- ISP 亮度
- ISP 对比度
- ISP 饱和度
- ISP 色相
- 曝光、增益、白平衡的只读状态

第一阶段不开放 CCM、Gamma 曲线、Bayer Filter、Demosaic、Sharpen、BLC、LSC 等底层标定参数。这些参数与 Sensor、镜头、环境增益和图像算法强相关，不适合作为普通用户滑块。

本文以项目当前锁定版本为准：

| 组件 | 版本 |
| --- | --- |
| ESP-IDF | 5.5.4 |
| `espressif/esp_video` | 2.2.0 |
| `espressif/esp_ipa` | 2.1.0 |
| `espressif/esp_cam_sensor` | 2.2.0 |
| LVGL | 9.5.0 |
| Sensor | SC2336 |

> 乐鑫 MCP 服务端点在调研时返回 `invalid_token`，未能完成在线 MCP 会话。因此本文没有把搜索摘要当作依据，而是逐项核对了本项目锁定版本中的乐鑫官方 ESP-IDF、managed component 源码和官方完整示例。重新认证 MCP 后，可以再做一次在线资料交叉核验，但不影响下述源码级结论。

---

## 2. 当前图像链路

当前链路为：

```text
SC2336
  -> MIPI CSI RAW8，1024 x 600，30 FPS
  -> ESP32-P4 硬件 ISP
  -> RGB888（V4L2_PIX_FMT_RGB24）
  -> 同一帧同时进入屏幕预览和视觉检测
```

项目依据：

- `sdkconfig` 启用了 SC2336、MIPI RAW8、ISP Video Device 和 ISP Pipeline Controller。
- `components/bsp/bsp_cam_sensor.c` 打开 MIPI CSI 设备并把输出设置为 `V4L2_PIX_FMT_RGB24`。
- `components/vision/framework/vision_app.c` 从 `cam_sensor_get_frame()` 获取 ISP 输出帧，并把同一帧送入后续预览和检测链路。

因此，任何 ISP 颜色调整都会同时改变：

1. 屏幕上看到的画面；
2. 检测模型实际接收的 RGB 输入。

不能只以“屏幕看起来更好”作为验收条件，还必须检查检测置信度和识别率。

---

## 3. 设备节点和参数归属

乐鑫 `esp_video` 当前定义的相关设备节点为：

| 节点 | 作用 | 参数归属 |
| --- | --- | --- |
| `/dev/video0` | MIPI CSI / Camera Sensor | SC2336 曝光、增益、翻转等 |
| `/dev/video20` | ISP Video Device | 亮度、对比度、饱和度、色相、白平衡等 |
| `/dev/video10` | JPEG M2M | 与本方案无关 |
| `/dev/video11` | H.264 M2M | 与本方案无关 |

应使用 `esp_video_device.h` 中的宏，不在应用代码中散落硬编码设备名：

```c
ESP_VIDEO_MIPI_CSI_DEVICE_NAME
ESP_VIDEO_ISP1_DEVICE_NAME
```

### 3.1 参数分类

| UI 项目 | 实际控制对象 | 官方 V4L2 控件 | 第一阶段策略 |
| --- | --- | --- | --- |
| 亮度 | ESP32-P4 ISP Color | `V4L2_CID_BRIGHTNESS` | 可实时调节 |
| 对比度 | ESP32-P4 ISP Color | `V4L2_CID_CONTRAST` | 可实时调节，但需末级 IPA override |
| 饱和度 | ESP32-P4 ISP Color | `V4L2_CID_SATURATION` | 可实时调节，但需末级 IPA override |
| 色相 | ESP32-P4 ISP Color | `V4L2_CID_HUE` | 可实时调节 |
| 曝光 | SC2336 Sensor | `V4L2_CID_EXPOSURE` | 只读，继续由 AGC 控制 |
| 增益 | SC2336 Sensor | `V4L2_CID_GAIN` | 只读，继续由 AGC 控制 |
| 红增益 | ESP32-P4 ISP WB | `V4L2_CID_RED_BALANCE` | 只读，继续由 AWB 控制 |
| 蓝增益 | ESP32-P4 ISP WB | `V4L2_CID_BLUE_BALANCE` | 只读，继续由 AWB 控制 |
| LCD 亮度 | LCD 背光 | `BSP_LCD_SetBrightness()` | 与 ISP 亮度分开显示 |

现有 `main/system_init.c` 中 UI handler 的 `.brightness = BSP_LCD_SetBrightness` 表示 LCD 背光，不是摄像头 ISP 亮度。后续 UI 和代码命名必须明确区分：

```text
display_brightness / lcd_backlight
camera_brightness / isp_brightness
```

---

## 4. 官方参数范围

`esp_video_isp_device.c` 和 ESP-IDF 5.5.4 的 ESP32-P4 `isp_ll.h` 给出的硬件范围如下：

| 参数 | 控件 ID | 硬件范围 | 驱动默认值 | 建议 UI 步长 |
| --- | --- | ---: | ---: | ---: |
| 亮度 | `V4L2_CID_BRIGHTNESS` | -128 ~ 127 | 0 | 1 |
| 对比度 | `V4L2_CID_CONTRAST` | 0 ~ 255 | 128 | 1 |
| 饱和度 | `V4L2_CID_SATURATION` | 0 ~ 255 | 128 | 1 |
| 色相 | `V4L2_CID_HUE` | 0 ~ 360 | 0 | 1 |

这些值是当前锁定版本的官方实现值，但正式 UI 不应仅依赖硬编码。初始化时必须对 `/dev/video20` 的每个控件执行 `VIDIOC_QUERY_EXT_CTRL`，并采用驱动实际返回的：

- `minimum`
- `maximum`
- `step`
- `default_value`

这样后续组件升级时不会让 UI 范围与驱动不一致。

### 4.1 当前 SC2336 自动基线

当前构建实际使用 `sc2336_default_p4_eco4.json`，生成文件为：

```text
build/esp-idf/espressif__esp_ipa/esp_video_ipa_config.c
```

当前基线包括：

- AGC 目标亮度：65，低阈值 62，高阈值 69；
- 自动饱和度配置：136；
- 自动对比度随 Sensor Gain 变化：
  - 1x：132
  - 16x：130
  - 24x：128
  - 65x：126

所以“驱动默认值”和“自动算法当前输出值”不是同一概念：

- 亮度、色相的中性值分别是 0、0；
- 对比度、饱和度在 Auto 模式下应显示为自动状态，不应错误显示固定默认值 128。

---

## 5. 为什么不能把四个控件全部直接写入 V4L2

官方 `v4l2_cmd` 示例明确提示：启用 ISP Pipeline Controller 和图像算法时，ISP 参数会被管线自动更新；若要完全手动控制，需要关闭 Pipeline Controller。

当前 Pipeline Controller 每帧执行：

```c
esp_ipa_pipeline_process(..., &metadata);
config_isp_and_camera(isp, &metadata);
```

并根据 `metadata.flags` 写回 ISP 或 Sensor：

```text
IPA_METADATA_FLAGS_BR   -> V4L2_CID_BRIGHTNESS
IPA_METADATA_FLAGS_CN   -> V4L2_CID_CONTRAST
IPA_METADATA_FLAGS_ST   -> V4L2_CID_SATURATION
IPA_METADATA_FLAGS_HUE  -> V4L2_CID_HUE
IPA_METADATA_FLAGS_ET   -> Sensor Exposure
IPA_METADATA_FLAGS_GN   -> Sensor Gain
IPA_METADATA_FLAGS_RG   -> ISP Red Balance
IPA_METADATA_FLAGS_BG   -> ISP Blue Balance
```

当前官方 ECO4 管线顺序为：

```text
esp_ipa_awb
esp_ipa_agc
esp_ipa_ian
esp_ipa_acc
esp_ipa_adn
esp_ipa_aen
```

其中：

- AEN 会根据 Gain 产生对比度；
- ACC 会产生饱和度；
- AGC 会持续产生曝光和增益；
- AWB 会持续产生红、蓝白平衡增益；
- 亮度和色相来自初始化扩展配置，当前算法不会像 AGC/AWB 那样持续计算。

因此：

- 直接写亮度和色相可以稳定保留；
- 直接写对比度和饱和度可能在后续帧被 AEN/ACC 覆盖；
- 直接写曝光、增益、白平衡会与 AGC/AWB 形成持续竞争。

---

## 6. 三种接入方案比较

### 方案 A：所有参数直接写 V4L2

优点：

- 实现最少；
- 可直接参考官方 `v4l2_cmd_ctl.c`。

缺点：

- 对比度、饱和度会被自动算法覆盖；
- 曝光、增益、白平衡会与 AGC/AWB 抢写；
- UI 值和画面最终值可能不一致。

结论：不采用。

### 方案 B：关闭 ISP Pipeline Controller，全部手动控制

优点：

- 所有控件都由应用独占决定；
- 控制模型简单。

缺点：

- 会失去自动曝光、自动白平衡、自动降噪、自动 Gamma、自动锐化等现有能力；
- 需要应用自行实现复杂的环境适应算法；
- 对当前实时检测产品不合适。

结论：不采用。

### 方案 C：保留自动管线，末级 IPA 按项覆盖

做法：

- 保留 Pipeline Controller、AGC、AWB、ACC、AEN、ADN；
- 亮度和色相通过 `/dev/video20` 实时写入；
- 在 IPA 管线最后加入项目自有 `esp_ipa_ui_override` 节点；
- 节点在覆盖前缓存 AEN/ACC 最近一次产生的自动值；
- 节点只在用户启用手动模式时覆盖对比度或饱和度；
- 用户切回 Auto 时，节点先一次性恢复缓存的自动值，之后不再覆盖，由 AEN/ACC 继续接管。

优点：

- 保留自动曝光、自动白平衡和现有 ISP 调优；
- 用户手动值不会被前面的自动节点覆盖；
- 可按单个参数独立切换 Auto/Manual；
- 更新发生在每帧 IPA 处理边界，状态清晰。

结论：推荐采用。

---

## 7. 推荐架构

```text
LVGL 事件回调
  |
  | 更新目标值，不执行 ioctl，不写 NVS
  v
ISP UI Control 状态模块
  |-- 小型临界区保护的参数快照
  |-- direct-control 覆盖队列
  |-- 延迟持久化请求
  |
  +--> ISP Control Task
  |      |-- /dev/video20
  |      |-- VIDIOC_QUERY_EXT_CTRL
  |      `-- 亮度/色相 VIDIOC_S_EXT_CTRLS
  |
  `--> esp_ipa_ui_override（IPA 最后一个节点）
         |-- 每帧读取一次参数快照
         |-- Manual Contrast -> IPA_METADATA_FLAGS_CN
         `-- Manual Saturation -> IPA_METADATA_FLAGS_ST
```

### 7.1 模块职责

#### LVGL 回调

只负责：

- 读取滑块值；
- 更新标签；
- 调用控制模块 setter；
- 启动或重置 debounce timer。

禁止在 LVGL 回调内：

- `open()`；
- `ioctl()`；
- 写 NVS；
- 等待 mutex；
- 操作 IPA 内部对象。

#### ISP Control Task

只负责：

- 持有 `/dev/video20` 控制 fd；
- 查询和缓存驱动范围；
- 对亮度、色相执行 `VIDIOC_S_EXT_CTRLS`；
- 定时读取曝光、增益、白平衡状态；
- 把错误通过队列或应用事件通知 UI。

#### `esp_ipa_ui_override`

只负责：

- 每帧读取一次应用参数快照；
- 在手动模式下覆盖对比度、饱和度 metadata；
- 不直接访问 LVGL；
- 不执行阻塞操作；
- 不操作 fd 或 NVS。

---

## 8. 控制状态设计

建议公共状态只保存末级节点真正需要的数据：

```c
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool contrast_manual;
    bool saturation_manual;
    uint8_t contrast;
    uint8_t saturation;
} isp_ui_override_snapshot_t;

void isp_ui_override_set_contrast(bool manual, uint8_t value);
void isp_ui_override_set_saturation(bool manual, uint8_t value);
void isp_ui_override_get_snapshot(isp_ui_override_snapshot_t *snapshot);
```

实现使用一个 `portMUX_TYPE` 保护小结构即可：

```c
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static isp_ui_override_snapshot_t s_state;

void isp_ui_override_get_snapshot(isp_ui_override_snapshot_t *snapshot)
{
    portENTER_CRITICAL(&s_lock);
    *snapshot = s_state;
    portEXIT_CRITICAL(&s_lock);
}
```

setter 也在同一个短临界区内更新。临界区只复制几个标量，不进行日志、内存分配或系统调用。

末级节点在自身私有状态中保存上一帧模式，因此能够识别 Manual -> Auto 边沿。这不是把 LVGL 对象跨线程共享，而是共享独立的纯数据快照。

---

## 9. 官方 customized IPA 接入方式

### 9.1 不修改 managed component

不要直接修改：

```text
managed_components/espressif__esp_ipa
managed_components/espressif__esp_cam_sensor
managed_components/espressif__esp_video
```

应新建项目自有组件，例如：

```text
components/isp_ui_control/
  CMakeLists.txt
  include/isp_ui_control.h
  isp_ui_control.c
  esp_ipa_ui_override.c
  sc2336_ui_p4_eco4.json
```

### 9.2 自定义 JSON

生成器不会把两个同名 `SC2336` JSON 对象增量合并。因此必须：

1. 完整复制当前官方文件：
   `managed_components/espressif__esp_cam_sensor/sensors/sc2336/cfg/sc2336_default_p4_eco4.json`；
2. 保留全部 AWB、AGC、IAN、ACC、ADN、AEN 配置；
3. 在 `SC2336` 对象最后追加：

```json
"customized_ipa_ui_override":
{
    "name": "esp_ipa_ui_override"
}
```

末尾结构示意：

```json
{
    "version": 1,
    "SC2336":
    {
        "awb": { },
        "agc": { },
        "ian": { },
        "acc": { },
        "adn": { },
        "aen": { },
        "customized_ipa_ui_override":
        {
            "name": "esp_ipa_ui_override"
        }
    }
}
```

上面省略号仅用于说明插入位置，正式文件必须保留 ECO4 原始完整内容。

生成器按 JSON 键遍历顺序生成 `names[]`，所以必须把 override 节点放在最后。构建后必须检查生成文件包含：

```c
static const char *s_ipa_SC2336_names[] = {
    "esp_ipa_awb",
    "esp_ipa_agc",
    "esp_ipa_ian",
    "esp_ipa_acc",
    "esp_ipa_adn",
    "esp_ipa_aen",
    "esp_ipa_ui_override",
};
```

### 9.3 Kconfig 选择

项目已有官方自定义配置入口：

```text
CONFIG_CAMERA_SC2336_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE
CONFIG_CAMERA_SC2336_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE_PATH
```

切换后应让路径指向项目自有完整 JSON。当前默认配置由 `project_include.cmake` 根据芯片 ECO 选择 ECO4/ECO5；本项目当前构建结果确认使用 ECO4，因此自定义文件必须以 ECO4 为基线。

若未来更换为 ECO5 芯片或升级板卡，不能继续沿用 ECO4 文件，必须重新从对应官方 ECO5 JSON 派生。

### 9.4 末级节点实现

以下代码按乐鑫官方 `esp_ipa_customized_0.c` 注册方式实现，并增加项目所需 metadata 覆盖和 Auto 恢复状态。示例展示核心逻辑；工程实现应对未使用的回调参数执行 `(void)` 转换，并在默认自动值尚未被上游输出时使用下面定义的初始化基线：Contrast=132、Saturation=136。

```c
#include <stdlib.h>
#include "esp_ipa.h"
#include "esp_ipa_detect.h"
#include "isp_ui_control.h"

#define ESP_IPA_NAME "esp_ipa_ui_override"

typedef struct {
    esp_ipa_t base;
    bool contrast_was_manual;
    bool saturation_was_manual;
    bool auto_contrast_valid;
    bool auto_saturation_valid;
    uint32_t auto_contrast;
    uint32_t auto_saturation;
} ui_override_ipa_t;

static esp_err_t ui_override_init(struct esp_ipa *ipa,
                                  const esp_ipa_sensor_t *sensor,
                                  esp_ipa_metadata_t *metadata)
{
    ui_override_ipa_t *self = (ui_override_ipa_t *)ipa;
    self->auto_contrast = 132;
    self->auto_saturation = 136;
    self->auto_contrast_valid = true;
    self->auto_saturation_valid = true;
    return ESP_OK;
}

static void ui_override_process(struct esp_ipa *ipa,
                                const esp_ipa_stats_t *stats,
                                const esp_ipa_sensor_t *sensor,
                                esp_ipa_metadata_t *metadata)
{
    ui_override_ipa_t *self = (ui_override_ipa_t *)ipa;
    isp_ui_override_snapshot_t snapshot;
    isp_ui_override_get_snapshot(&snapshot);

    if (!self->contrast_was_manual &&
            (metadata->flags & IPA_METADATA_FLAGS_CN)) {
        self->auto_contrast = metadata->contrast;
        self->auto_contrast_valid = true;
    }
    if (!self->saturation_was_manual &&
            (metadata->flags & IPA_METADATA_FLAGS_ST)) {
        self->auto_saturation = metadata->saturation;
        self->auto_saturation_valid = true;
    }

    if (snapshot.contrast_manual) {
        metadata->contrast = snapshot.contrast;
        metadata->flags |= IPA_METADATA_FLAGS_CN;
    } else if (self->contrast_was_manual && self->auto_contrast_valid) {
        metadata->contrast = self->auto_contrast;
        metadata->flags |= IPA_METADATA_FLAGS_CN;
    }

    if (snapshot.saturation_manual) {
        metadata->saturation = snapshot.saturation;
        metadata->flags |= IPA_METADATA_FLAGS_ST;
    } else if (self->saturation_was_manual && self->auto_saturation_valid) {
        metadata->saturation = self->auto_saturation;
        metadata->flags |= IPA_METADATA_FLAGS_ST;
    }

    self->contrast_was_manual = snapshot.contrast_manual;
    self->saturation_was_manual = snapshot.saturation_manual;
}

static void ui_override_destroy(struct esp_ipa *ipa)
{
    free(ipa);
}

static const esp_ipa_ops_t s_ops = {
    .init = ui_override_init,
    .process = ui_override_process,
    .destroy = ui_override_destroy,
};

ESP_IPA_DETECT_FN(esp_ipa_ui_override, ESP_IPA_NAME)
{
    ui_override_ipa_t *self = calloc(1, sizeof(*self));
    if (self) {
        self->base.name = ESP_IPA_NAME;
        self->base.ops = &s_ops;
    }
    return self ? &self->base : NULL;
}
```

未使用的回调参数在项目实际编译警告策略要求时可显式 `(void)` 转换，不应改变算法行为。

### 9.5 CMake 强制链接

官方测试组件使用 `-u` 保证注册符号不会被链接器裁剪：

```cmake
idf_component_register(
    SRCS "isp_ui_control.c" "esp_ipa_ui_override.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_ipa esp_video)

target_link_libraries(
    ${COMPONENT_LIB} INTERFACE
    "-u __esp_ipa_detect_fn_esp_ipa_ui_override")
```

---

## 10. V4L2 运行时查询和设置

### 10.1 查询控件

参考乐鑫官方 `v4l2_cmd_ctl.c`：

```c
static int query_control(int fd, uint32_t id,
                         struct v4l2_query_ext_ctrl *query)
{
    memset(query, 0, sizeof(*query));
    query->id = id;
    return ioctl(fd, VIDIOC_QUERY_EXT_CTRL, query);
}
```

初始化时分别查询：

```c
V4L2_CID_BRIGHTNESS
V4L2_CID_CONTRAST
V4L2_CID_SATURATION
V4L2_CID_HUE
```

如果某项查询失败：

- 不创建或禁用对应 UI 控件；
- 记录一次明确错误；
- 不使用猜测范围继续写入。

### 10.2 设置标量控件

```c
static int set_scalar_control(int fd, uint32_t id, int32_t value)
{
    struct v4l2_ext_control control = {
        .id = id,
        .value = value,
        .size = sizeof(value),
    };
    struct v4l2_ext_controls controls = {
        .ctrl_class = V4L2_CTRL_CLASS_USER,
        .count = 1,
        .controls = &control,
    };

    return ioctl(fd, VIDIOC_S_EXT_CTRLS, &controls);
}
```

在写入前必须依据运行时查询结果：

1. 把值限制在 `[minimum, maximum]`；
2. 按 `step` 对齐；
3. 失败时保留上一次已确认值，不让 UI 假装设置成功。

### 10.3 打开时机

控制 task 应在 `esp_video_init()` 和 ISP pipeline 初始化完成后执行：

```c
int fd = open(ESP_VIDEO_ISP1_DEVICE_NAME, O_RDWR);
```

不要复用 `cam_sensor_get_frame()` 使用的采集 fd；不要让多个应用任务并发操作同一个控制 fd。

---

## 11. UI 行为定义

### 11.1 亮度

- 模式：中性/手动，不称为 Auto；
- 范围：使用运行时查询结果，当前为 -128 ~ 127；
- 中性值：查询到的默认值，当前为 0；
- 更新路径：Control Task 写 `V4L2_CID_BRIGHTNESS`。

### 11.2 色相

- 模式：中性/手动，不称为 Auto；
- 范围：使用运行时查询结果，当前为 0 ~ 360；
- 中性值：查询到的默认值，当前为 0；
- 更新路径：Control Task 写 `V4L2_CID_HUE`。

### 11.3 对比度

- 模式：Auto/Manual；
- Manual 范围：当前 0 ~ 255；
- Auto：清除 `contrast_manual`，由 AEN 根据 Gain 决定；
- Manual：末级 IPA 每帧设置 `IPA_METADATA_FLAGS_CN`。

### 11.4 饱和度

- 模式：Auto/Manual；
- Manual 范围：当前 0 ~ 255；
- Auto：清除 `saturation_manual`，由 ACC 决定；
- Manual：末级 IPA 每帧设置 `IPA_METADATA_FLAGS_ST`。

### 11.5 曝光、增益、白平衡

第一阶段只读显示：

- 曝光和增益从 `/dev/video0` 读取；
- 红、蓝平衡从 `/dev/video20` 读取；
- 建议由 Control Task 以 2~5 Hz 低频刷新；
- UI 只显示最新快照，不直接执行 ioctl。

曝光范围取决于当前格式和 VTS，必须动态查询。SC2336 Gain 是 integer-menu 索引，真实增益必须用 `VIDIOC_QUERYMENU` 映射，不能把索引直接显示成倍率。

后续若要开放手动 AE/AWB，必须另行设计完整状态机，包括：

- Auto -> Manual 时锁定当前稳定值；
- Manual -> Auto 时恢复 AGC/AWB 控制；
- 算法历史状态和收敛过渡；
- 防闪烁约束；
- 曝光与增益联动；
- 白平衡红蓝增益联动。

在完成这些设计前，不应通过第二个 fd 持续写曝光、增益或白平衡与自动算法竞争。

---

## 12. Debounce、线程和帧边界

### 12.1 滑块 debounce

建议：

- 拖动过程中只更新 UI 标签和目标值；
- 80~120 ms 内没有新值时，才把亮度/色相发送给 Control Task；
- 使用长度为 1 的覆盖队列或等价机制，只保留最新目标值；
- 用户松手时立即提交最后值。

80~120 ms 是产品侧调度建议，不是 ISP 硬件限制。最终值可根据实际触控手感调整。

对比度和饱和度只更新内存快照，末级 IPA 会在下一帧读取，因此无需每个滑块事件执行 ioctl。

### 12.2 帧边界

- 对比度、饱和度由 IPA task 在每帧 `process()` 中读取一次完整快照；
- 单帧内不会出现半更新结构；
- 亮度、色相由 `esp_video` 驱动设置 `update_once_configured`，支持运行期重新配置。

### 12.3 错误回传

Control Task 设置失败时：

- 保存 errno/错误码；
- 不修改“已应用值”；
- 通过应用事件回传 UI；
- UI 可恢复到上一个已应用值或显示失败状态。

工作任务不能直接调用 LVGL API。所有 LVGL 对象更新必须回到 LVGL 线程。

---

## 13. 持久化和恢复默认值

### 13.1 持久化内容

建议只保存：

```text
schema_version
brightness
hue
contrast_mode
contrast_value
saturation_mode
saturation_value
```

不要保存只读的自动曝光、自动增益和白平衡瞬时值。

### 13.2 写入时机

- 滑块每次变化都写 NVS 会增加延迟和 Flash 擦写；
- 建议用户停止操作 1 秒后统一保存；
- 页面退出或明确点击“保存”时也可立即保存。

### 13.3 启动恢复

1. 初始化 `esp_video` 和 ISP；
2. 查询当前驱动范围；
3. 读取 NVS；
4. 检查 schema version；
5. 把持久值限制到当前运行时范围；
6. 恢复亮度、色相 direct controls；
7. 恢复对比度、饱和度 Auto/Manual 状态。

### 13.4 恢复默认

“恢复默认”应执行：

- 亮度写驱动 `default_value`，当前为 0；
- 色相写驱动 `default_value`，当前为 0；
- 对比度切回 Auto，不强写 128；
- 饱和度切回 Auto，不强写 128；
- 删除或重置对应 NVS 项；
- 等待至少一帧后刷新 UI 状态。

---

## 14. 初始化顺序

推荐顺序：

```text
1. 初始化控制状态模块，默认 Contrast/Saturation 为 Auto
2. esp_video_init() 创建 Camera、ISP 和 IPA pipeline
3. 打开 /dev/video20 控制 fd
4. 查询四个 ISP 基础颜色控件的能力与范围
5. 加载并校验持久化设置
6. 启动 ISP Control Task
7. 初始化 LVGL 页面并绑定 handler
8. 启动 vision_start()
```

`esp_ipa_ui_override` 必须在链接时已注册，不能等 UI 页面创建后再动态注册。

---

## 15. 验证方案

### 15.1 构建期验证

构建后检查：

```text
build/esp-idf/espressif__esp_ipa/esp_video_ipa_config.c
```

必须确认：

- JSON 注释指向项目自定义 ECO4 文件；
- 原有六个官方节点都存在；
- `esp_ipa_ui_override` 是 `s_ipa_SC2336_names[]` 最后一个节点；
- 链接没有丢失 `__esp_ipa_detect_fn_esp_ipa_ui_override`。

### 15.2 启动验证

- `/dev/video20` 能以 `O_RDWR` 打开；
- 四个控件的 `VIDIOC_QUERY_EXT_CTRL` 成功；
- 查询范围与 UI 范围一致；
- 默认 Auto 状态下画面与修改前基线一致。

### 15.3 参数验证

逐项验证：

1. 亮度拖到最小、中间、最大，确认值可读回且不会几帧后复原；
2. 色相做同样检查；
3. 对比度切 Manual，等待数秒并改变环境亮度，确认用户值不被 AEN 覆盖；
4. 对比度切 Auto，确认先恢复最近自动值，并在 AEN 后续产生新值时继续随 Gain 更新；
5. 饱和度切 Auto，确认先恢复最近自动值，并在 ACC 后续产生新值时继续由自动算法更新；
6. 快速拖动滑块，确认队列只提交最新值、UI 不阻塞；
7. 重启后确认持久化恢复；
8. 恢复默认后确认 Contrast/Saturation 回到 Auto。

### 15.4 自动算法验证

在明暗变化和不同色温环境下确认：

- 曝光仍能收敛；
- 增益仍能收敛；
- 白平衡仍能收敛；
- 无持续闪烁或参数拉扯；
- Manual Contrast/Saturation 不影响 AE/AWB 的控制权。

### 15.5 检测模型回归

每个拟发布的 UI 参数范围至少测试：

- 标准光照；
- 暗光；
- 高亮或逆光；
- 典型目标颜色；
- 无目标背景。

记录：

- 检测成功率；
- 置信度分布；
- 误检率；
- 帧率；
- 是否出现过曝、欠曝或颜色偏移。

若极端颜色设置明显破坏模型输入，应在产品 UI 中限制可选范围或增加“检测推荐值”预设，但不能在未测试前凭主观画质决定范围。

---

## 16. 不纳入普通实时 UI 的参数

| 参数 | 不开放原因 |
| --- | --- |
| CCM | 3x3 色彩校正矩阵，依赖 Sensor 和色温标定 |
| Gamma 曲线 | 是多点曲线，不是单一亮度滑块；当前由 AEN 管理 |
| Bayer Filter | 与 Gain 和噪声模型关联 |
| Demosaic | RAW Bayer 插值参数，错误设置会产生伪色和锯齿 |
| Sharpen | 与 Gain、噪声和边缘阈值联动 |
| BLC | 黑电平标定参数，不是画面“黑色程度”滑块 |
| LSC | 镜头阴影校正表，依赖镜头和成像位置 |
| AWB 统计窗口 | 算法工程参数，不是普通用户参数 |
| AE 统计权重 | 会改变自动曝光测光行为，需要单独产品设计 |

这些模块硬件上可配置，乐鑫也提供 BF、CCM、Gamma 等官方命令示例，但“可配置”不等于“适合实时用户 UI”。

---

## 17. 实施步骤

1. 新建项目自有 `isp_ui_control` 组件；
2. 从当前官方 ECO4 JSON 完整复制项目配置；
3. 在 JSON 最后加入 `esp_ipa_ui_override`；
4. 通过 SC2336 customized IPA Kconfig 指向该文件；
5. 实现线程安全参数快照；
6. 按官方模板实现并强制链接 customized IPA 节点；
7. 实现 ISP Control Task 和 `/dev/video20` 查询/设置；
8. 在 UI handler 中增加四个摄像头参数，避免与 LCD 背光重名；
9. 实现 debounce、错误回传、NVS 延迟保存和恢复默认；
10. 构建并核对生成的 IPA 节点顺序；
11. 烧录后完成画质、自动算法和检测模型回归。

---

## 18. 官方依据索引

### 项目锁定版本中的乐鑫官方源码

- `managed_components/espressif__esp_video/include/esp_video_device.h`
  - 官方视频设备节点名称。
- `managed_components/espressif__esp_video/include/esp_video_isp_ioctl.h`
  - ISP 扩展 V4L2 控件定义。
- `managed_components/espressif__esp_video/src/device/esp_video_isp_device.c`
  - 亮度、对比度、饱和度、色相范围、默认值及运行期配置实现。
- `managed_components/espressif__esp_video/src/esp_video_isp_pipeline.c`
  - 每帧 IPA 调用、metadata flag 到 ISP/Sensor 控件的写回流程。
- `managed_components/espressif__esp_video/examples/v4l2_cmd/README.md`
  - 官方 V4L2 控制示例和 Pipeline Controller 控制冲突说明。
- `managed_components/espressif__esp_video/examples/v4l2_cmd/main/v4l2_cmd_ctl.c`
  - `VIDIOC_QUERY_EXT_CTRL`、`VIDIOC_QUERYMENU`、`VIDIOC_S_EXT_CTRLS` 完整示例。
- `managed_components/espressif__esp_cam_sensor/sensors/sc2336/sc2336.c`
  - SC2336 曝光、增益、group operation 和动态范围实现。
- `managed_components/espressif__esp_cam_sensor/sensors/sc2336/cfg/sc2336_default_p4_eco4.json`
  - 当前 Sensor/芯片 ECO 对应的官方 IPA 基线。
- `managed_components/espressif__esp_cam_sensor/project_include.cmake`
  - SC2336 默认/自定义 IPA JSON 的官方接入入口。
- `managed_components/espressif__esp_ipa/include/esp_ipa.h`
  - IPA pipeline 和节点共享变量 API。
- `managed_components/espressif__esp_ipa/include/esp_ipa_types.h`
  - metadata、flag、节点 ops 和配置类型。
- `managed_components/espressif__esp_ipa/include/esp_ipa_detect.h`
  - `ESP_IPA_DETECT_FN()` 注册机制。
- `managed_components/espressif__esp_ipa/test_apps/dummy/customized_ipa/src/esp_ipa_customized_0.c`
  - 乐鑫官方 customized IPA 完整实现模板。
- `managed_components/espressif__esp_ipa/test_apps/dummy/customized_ipa/CMakeLists.txt`
  - customized IPA 强制链接示例。
- `managed_components/espressif__esp_ipa/test_apps/dummy/test_apps_dummy.json`
  - 自定义节点插入管线和末级节点顺序示例。
- `managed_components/espressif__esp_ipa/tools/config/esp_ipa_config.py`
  - JSON 顺序到 IPA `names[]` 的生成逻辑。

### ESP-IDF 5.5.4 官方源码

- `$IDF_PATH/components/hal/esp32p4/include/hal/isp_ll.h`
  - ESP32-P4 Color 模块硬件范围。
- `$IDF_PATH/components/esp_driver_isp/include/driver/isp_color.h`
  - `esp_isp_color_config_t`、`update_once_configured` 和 Color API。

---

## 19. 最终结论

ESP32-P4 ISP 可以实时调节亮度、对比度、饱和度和色相，但当前项目启用了自动 IPA 管线，不能把所有参数简单地当作普通 V4L2 滑块直接写入。

本项目应采用：

```text
保留 ISP Pipeline Controller
+ 保留 AGC/AWB/ACC/AEN/ADN
+ 亮度/色相使用 ISP V4L2 direct control
+ 对比度/饱和度使用末级 customized IPA 按项 override
+ 曝光/增益/白平衡第一阶段只读
```

该方案基于项目锁定版本中的乐鑫官方实现，既能实现 LVGL 实时调节，又不会破坏现有自动曝光、自动白平衡和 ISP 自适应处理。