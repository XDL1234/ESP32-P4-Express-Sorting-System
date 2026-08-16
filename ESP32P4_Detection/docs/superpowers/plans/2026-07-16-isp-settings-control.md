# ISP Settings Control Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 接通设置页的对比度、饱和度、色相控制，并以 2 Hz 显示 SC2336 当前曝光、真实增益和红/蓝白平衡增益，同时保留现有自动 IPA 管线。

**Architecture:** `bsp_cam_sensor.c` 独占 V4L2 控制 fd、后台采样和末级 customized IPA override；`components/UI/sdk` 只处理 LVGL 控件、格式化和 handler 转发；`main/system_init.c` 作为适配层连接两个互不依赖的接口。对比度/饱和度在 IPA 帧边界切换 Auto/Manual，色相由 BSP 控制任务写 `/dev/video20`。

**Tech Stack:** ESP-IDF 5.5.4、FreeRTOS、esp_video 2.2.0 V4L2、esp_ipa 2.1.0、SC2336、LVGL 9.5.0、AnyUI generated UI。

---

## File map

- Create: `components/bsp/sc2336_ui_p4_eco4.json` — 官方 ECO4 IPA 配置的完整项目副本，末尾注册 UI override。
- Modify: `components/bsp/include/bsp_cam_sensor.h` — BSP ISP 能力/状态结构和非阻塞控制 API。
- Modify: `components/bsp/bsp_cam_sensor.c` — 控制 fd、运行时能力查询、工作任务、状态采样、IPA override。
- Modify: `components/bsp/CMakeLists.txt` — 增加 `esp_ipa` 依赖和 override 强制链接。
- Modify: `sdkconfig` — 选择项目自有 SC2336 IPA JSON。
- Modify: `components/UI/sdk/ui.h` — UI 自有 ISP DTO 和 handler typedef，不引入 BSP 依赖。
- Modify: `components/UI/sdk/ui.c` — 三个滑块、两个 Auto 按钮、500 ms 刷新 timer。
- Modify: `main/system_init.c` — BSP DTO 到 UI DTO 的适配与 handler 注入。
- Verify only: `components/UI/generated/setup_scr_dashboard.c`、`setup_ui.h` — 不手改 AnyUI 生成文件。

### Task 1: Add the BSP-facing ISP contract

**Files:**
- Modify: `components/bsp/include/bsp_cam_sensor.h:8-45`

- [ ] **Step 1: Add fixed-width capability and state types**

在现有 `CAM_SENSOR_FB_COUNT` 后加入：

```c
#include <stdbool.h>

typedef struct {
    bool supported;
    int32_t minimum;
    int32_t maximum;
    int32_t step;
    int32_t default_value;
} cam_sensor_isp_control_info_t;

typedef struct {
    cam_sensor_isp_control_info_t contrast_info;
    cam_sensor_isp_control_info_t saturation_info;
    cam_sensor_isp_control_info_t hue_info;
    bool contrast_auto;
    bool saturation_auto;
    bool contrast_valid;
    bool saturation_valid;
    bool hue_valid;
    int32_t contrast;
    int32_t saturation;
    int32_t hue;
    bool exposure_valid;
    bool gain_valid;
    bool white_balance_valid;
    uint32_t exposure_us;
    uint32_t gain_x1000;
    uint32_t red_gain_x1000;
    uint32_t blue_gain_x1000;
} cam_sensor_isp_state_t;
```

- [ ] **Step 2: Declare the non-blocking API**

在帧接口之前声明：

```c
esp_err_t cam_sensor_isp_get_state(cam_sensor_isp_state_t *state);
esp_err_t cam_sensor_isp_set_contrast_auto(bool enabled);
esp_err_t cam_sensor_isp_set_contrast(int32_t value);
esp_err_t cam_sensor_isp_set_saturation_auto(bool enabled);
esp_err_t cam_sensor_isp_set_saturation(int32_t value);
esp_err_t cam_sensor_isp_set_hue(int32_t value);
```

Setter 只更新固定大小目标快照并通知工作任务；不得执行 ioctl。

- [ ] **Step 3: Compile to expose missing implementation symbols**

Run: `./agentic/idf_build.sh`

Timeout: 600000 ms.

Expected: 编译或链接失败，明确指出新增 `cam_sensor_isp_*` 尚未实现；若尚无调用导致构建通过，继续 Task 2，不把“通过”误认为功能完成。

### Task 2: Register the customized ECO4 IPA pipeline

**Files:**
- Create: `components/bsp/sc2336_ui_p4_eco4.json`
- Modify: `sdkconfig:2619-2620`
- Modify: `components/bsp/CMakeLists.txt:1-12`

- [ ] **Step 1: Copy the locked official ECO4 configuration**

复制：

```text
managed_components/espressif__esp_cam_sensor/sensors/sc2336/cfg/sc2336_default_p4_eco4.json
```

到：

```text
components/bsp/sc2336_ui_p4_eco4.json
```

不得删减原有 `awb`、`agc`、`ian`、`acc`、`adn`、`aen` 内容。

- [ ] **Step 2: Append the override as the last SC2336 node**

把 SC2336 对象末尾改为：

```json
        "aen": {
            // 保留复制文件中的完整原始 aen 内容
        },
        "customized_ipa_ui_override": {
            "name": "esp_ipa_ui_override"
        }
```

实际 JSON 中不得保留注释或省略原始 `aen` 内容；只在原 `aen` 结束后添加逗号和上述对象。

- [ ] **Step 3: Select the project JSON in sdkconfig**

将配置改为：

```text
# CONFIG_CAMERA_SC2336_DEFAULT_IPA_JSON_CONFIGURATION_FILE is not set
CONFIG_CAMERA_SC2336_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE=y
CONFIG_CAMERA_SC2336_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE_PATH="components/bsp/sc2336_ui_p4_eco4.json"
```

- [ ] **Step 4: Add esp_ipa and retain the registration symbol**

在 BSP `idf_component_register()` 的 `PRIV_REQUIRES` 加入 `espressif__esp_ipa`，并追加：

```cmake
target_link_libraries(
    ${COMPONENT_LIB} INTERFACE
    "-u __esp_ipa_detect_fn_esp_ipa_ui_override"
)
```

保留现有 include directory 和 compile options。

- [ ] **Step 5: Reconfigure and inspect generated node order**

Run: `./agentic/idf_build.sh`

Timeout: 600000 ms.

Expected: configure 能读取自定义 JSON；此时允许因 override 实现尚不存在而链接失败，但生成的 `build/esp-idf/espressif__esp_ipa/esp_video_ipa_config.c` 必须包含：

```c
"esp_ipa_awb",
"esp_ipa_agc",
"esp_ipa_ian",
"esp_ipa_acc",
"esp_ipa_adn",
"esp_ipa_aen",
"esp_ipa_ui_override",
```

### Task 3: Implement the frame-boundary contrast/saturation override

**Files:**
- Modify: `components/bsp/bsp_cam_sensor.c:10-45`

- [ ] **Step 1: Add the protected override snapshot**

加入 `esp_ipa.h`、`esp_ipa_detect.h` 和 FreeRTOS 临界区依赖，并实现固定大小状态：

```c
typedef struct {
    bool contrast_manual;
    bool saturation_manual;
    uint8_t contrast;
    uint8_t saturation;
} cam_isp_override_target_t;

static portMUX_TYPE s_isp_override_lock = portMUX_INITIALIZER_UNLOCKED;
static cam_isp_override_target_t s_isp_override_target;
```

另设一个运行时快照保存 `contrast_valid/saturation_valid/current value`，使 UI 在 Auto 时能看到 AEN/ACC 的实际输出。

- [ ] **Step 2: Implement the IPA object and lifecycle**

按官方 `ESP_IPA_DETECT_FN` 模式在同一 C 文件中实现：

```c
#define ESP_IPA_UI_OVERRIDE_NAME "esp_ipa_ui_override"

typedef struct {
    esp_ipa_t base;
    bool contrast_was_manual;
    bool saturation_was_manual;
    bool auto_contrast_valid;
    bool auto_saturation_valid;
    uint32_t auto_contrast;
    uint32_t auto_saturation;
} cam_isp_ui_override_t;
```

`init` 设置 ECO4 基线 Contrast=132、Saturation=136；`destroy` 释放对象；detect 函数用 `calloc` 创建并绑定 ops。所有未使用回调参数显式 `(void)`，不在每帧路径日志、分配或调用 ioctl。

- [ ] **Step 3: Implement exact Auto/Manual edge behavior**

`process` 必须按以下顺序：

1. 复制完整 target snapshot；
2. 上一帧不是 Manual 且上游带 `IPA_METADATA_FLAGS_CN/ST` 时缓存自动值；
3. 当前 Manual 时覆盖值并置对应 flag；
4. Manual → Auto 边沿时写回最近自动值一次；
5. 更新运行时 current value/valid；
6. 最后更新 `*_was_manual`。

核心逻辑：

```c
if (target.contrast_manual) {
    metadata->contrast = target.contrast;
    metadata->flags |= IPA_METADATA_FLAGS_CN;
} else if (self->contrast_was_manual && self->auto_contrast_valid) {
    metadata->contrast = self->auto_contrast;
    metadata->flags |= IPA_METADATA_FLAGS_CN;
}

if (target.saturation_manual) {
    metadata->saturation = target.saturation;
    metadata->flags |= IPA_METADATA_FLAGS_ST;
} else if (self->saturation_was_manual && self->auto_saturation_valid) {
    metadata->saturation = self->auto_saturation;
    metadata->flags |= IPA_METADATA_FLAGS_ST;
}
```

- [ ] **Step 4: Build and verify the registration symbol resolves**

Run: `./agentic/idf_build.sh`

Timeout: 600000 ms.

Expected: 不再出现 `__esp_ipa_detect_fn_esp_ipa_ui_override` 未定义；其他尚未接线功能可继续后续任务。

### Task 4: Add V4L2 capability discovery and the ISP worker

**Files:**
- Modify: `components/bsp/bsp_cam_sensor.c:38-219`

- [ ] **Step 1: Add control state and fd ownership**

加入：

```c
#define CAM_ISP_STATUS_PERIOD_MS 500
#define CAM_ISP_TASK_STACK_SIZE  4096
#define CAM_ISP_TASK_PRIORITY    4

static int s_sensor_ctrl_fd = -1;
static int s_isp_ctrl_fd = -1;
static TaskHandle_t s_isp_task;
static portMUX_TYPE s_isp_state_lock = portMUX_INITIALIZER_UNLOCKED;
static cam_sensor_isp_state_t s_isp_state;
static bool s_hue_pending;
static int32_t s_hue_target;
```

控制 task 是两个 control fd 的唯一 ioctl 调用者；原 `s_fd` 继续只负责采集。

- [ ] **Step 2: Implement query, clamp and scalar helpers**

实现私有函数：

```c
static esp_err_t query_control_info(int fd, uint32_t id,
                                    cam_sensor_isp_control_info_t *info);
static int32_t align_control_value(const cam_sensor_isp_control_info_t *info,
                                   int32_t value);
static esp_err_t get_scalar_control(int fd, uint32_t id, int32_t *value);
static esp_err_t set_scalar_control(int fd, uint32_t id, int32_t value);
```

`query_control_info` 只在 `VIDIOC_QUERY_EXT_CTRL` 成功后置 `supported=true`；对比度、饱和度、色相不得使用猜测范围。

- [ ] **Step 3: Open control devices after esp_video_init**

在 `esp_video_init()` 成功后、启动 UI 前打开：

```c
s_sensor_ctrl_fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDWR);
s_isp_ctrl_fd = open(ESP_VIDEO_ISP1_DEVICE_NAME, O_RDWR);
```

查询 `V4L2_CID_CONTRAST`、`V4L2_CID_SATURATION`、`V4L2_CID_HUE`，初始模式设为 Contrast/Saturation Auto；色相目标设为查询到的当前值，读失败则使用驱动 `default_value`。

- [ ] **Step 4: Implement one status sample**

每次采样：

- Sensor `V4L2_CID_EXPOSURE`：读取值后乘 `100` 得 `exposure_us`；
- Sensor `V4L2_CID_GAIN`：先读 integer-menu 索引，再 `VIDIOC_QUERYMENU`，使用返回的 `value` 作为 `gain_x1000`；
- ISP `V4L2_CID_RED_BALANCE/BLUE_BALANCE`：除以 `V4L2_CID_RED_BALANCE_DEN`，换算并四舍五入为 x1000；
- 单项失败只清该项 valid；已有历史有效值时保留历史值和 valid，避免 UI 闪烁。

- [ ] **Step 5: Implement the worker loop and wake-up path**

task 使用通知等待，最长 500 ms：被色相 setter 唤醒时立即取走最新 `s_hue_target` 并执行一次 `VIDIOC_S_EXT_CTRLS`；无通知时执行状态采样。写成功才更新 `s_isp_state.hue` 与 `hue_valid`，失败保留上次已应用值并记录 errno。

- [ ] **Step 6: Implement the public getter and setters**

- `cam_sensor_isp_get_state()`：短临界区内复制 BSP 状态，再合并 IPA runtime current value；
- Contrast/Saturation Auto setter：更新 override 的 manual 反值；
- 进入 Manual 时以当前自动值为初值；
- Manual value setter：按 query 范围 clamp/step-align 后写 override target；
- Hue setter：只更新 pending target 并 `xTaskNotifyGive()`，不做 ioctl。

- [ ] **Step 7: Extend deinit in safe order**

`cam_sensor_deinit()` 先删除/停止 ISP task，再关闭 `s_sensor_ctrl_fd` 和 `s_isp_ctrl_fd`，最后执行现有 STREAMOFF、munmap、close 和 `esp_video_deinit()`。初始化中途失败时沿同一清理顺序回收已创建资源。

- [ ] **Step 8: Build BSP implementation**

Run: `./agentic/idf_build.sh`

Timeout: 600000 ms.

Expected: BSP 编译无新增 warning；固件链接成功或只剩尚未接线的 UI 编译项。

### Task 5: Define the SDK-only ISP view contract

**Files:**
- Modify: `components/UI/sdk/ui.h:93-138`

- [ ] **Step 1: Add UI-owned DTOs**

加入与 LVGL 展示所需字段一致、但不引用 BSP 头的类型：

```c
typedef struct {
    bool supported;
    int minimum;
    int maximum;
    int step;
    int default_value;
} ui_isp_control_info_t;

typedef struct {
    ui_isp_control_info_t contrast_info;
    ui_isp_control_info_t saturation_info;
    ui_isp_control_info_t hue_info;
    bool contrast_auto;
    bool saturation_auto;
    bool contrast_valid;
    bool saturation_valid;
    bool hue_valid;
    int contrast;
    int saturation;
    int hue;
    bool exposure_valid;
    bool gain_valid;
    bool white_balance_valid;
    uint32_t exposure_us;
    uint32_t gain_x1000;
    uint32_t red_gain_x1000;
    uint32_t blue_gain_x1000;
} ui_isp_state_t;
```

- [ ] **Step 2: Add handler types and fields**

```c
typedef bool (*ui_isp_state_getter_t)(ui_isp_state_t *state);
typedef void (*ui_isp_auto_handler_t)(bool enabled);
typedef void (*ui_isp_value_handler_t)(int value);
```

向 `ui_dashboard_handlers_t` 加入：

```c
ui_isp_state_getter_t isp_state_get;
ui_isp_auto_handler_t isp_contrast_auto_set;
ui_isp_value_handler_t isp_contrast_set;
ui_isp_auto_handler_t isp_saturation_auto_set;
ui_isp_value_handler_t isp_saturation_set;
ui_isp_value_handler_t isp_hue_set;
```

### Task 6: Bind the generated ISP widgets in the SDK

**Files:**
- Modify: `components/UI/sdk/ui.c:588-905`

- [ ] **Step 1: Add formatting helpers**

实现纯格式更新：

- Contrast/Saturation/Hue：`%d`；
- Exposure：`%u.%u ms`，由 `exposure_us` 整数拆分；
- Gain：`%u.%02ux`，由 `gain_x1000` 整数拆分；
- WB：`R %u.%02u / B %u.%02u`；
- invalid：`--`。

不得使用浮点 `printf`。

- [ ] **Step 2: Apply capability and Auto state to widgets**

实现 `ui_apply_isp_state(const ui_isp_state_t *state)`：

- supported 时用 runtime minimum/maximum 设置 slider range；
- unsupported 时加 `LV_STATE_DISABLED` 并显示 `--`；
- Auto 按钮 checked 表示 Auto；
- Auto 时给对应 slider 加 `LV_STATE_DISABLED`，Manual 时移除；
- Auto 时 slider/value 跟随快照；Manual 拖动期间不得被 500 ms timer 用旧值回写，只有 getter 返回的新已应用值时同步；
- 白平衡标签宽度从生成值 100 覆盖为 190，并左移，保证 `R x.xx / B x.xx` 不截断；该覆盖只写在 SDK，避免 AnyUI 重生成丢失。

- [ ] **Step 3: Add slider callbacks**

三个 `LV_EVENT_VALUE_CHANGED` 回调：

- 更新右侧数字；
- Contrast/Saturation 仅在按钮未 checked、slider 未 disabled 时调用 setter；
- Hue 调用 `isp_hue_set`；
- 事件发送和 timer 同步使用一个 `s_isp_programmatic_update` 标志，避免程序设值反向触发 setter。

- [ ] **Step 4: Add Auto button callbacks**

按钮保持 generated 文件已有 `LV_OBJ_FLAG_CHECKABLE`。在 `LV_EVENT_VALUE_CHANGED` 中读取 `LV_STATE_CHECKED`：

```c
bool enabled = lv_obj_has_state(button, LV_STATE_CHECKED);
```

调用对应 auto setter，并立即切换 slider disabled 状态；从 Auto 退出时把当前显示值保留为 Manual 初值。

- [ ] **Step 5: Add the 500 ms LVGL timer**

`ui_attach_isp_controls()` 首次调用 getter 初始化控件、挂载事件，然后：

```c
lv_timer_create(ui_isp_refresh_timer_cb, 500, NULL);
```

Timer 回调只调用注入 getter 和 LVGL API；BSP getter 只复制快照，因此不会阻塞 ioctl。

- [ ] **Step 6: Register the controls in the SDK aggregation point**

在 `ui_attach_all_widgets()` 增加：

```c
ui_attach_isp_controls();
```

不修改 `generated/setup_scr_dashboard.c` 或 `generated/setup_ui.h`。

- [ ] **Step 7: Build the UI contract**

Run: `./agentic/idf_build.sh`

Timeout: 600000 ms.

Expected: `ui.c` 和 `ui.h` 编译通过；若 main 尚未注入 handler，功能保持安全禁用而不崩溃。

### Task 7: Adapt BSP state into UI handlers

**Files:**
- Modify: `main/system_init.c:16-54`

- [ ] **Step 1: Add one state adapter**

在 `System_Init()` 前实现：

```c
static bool get_ui_isp_state(ui_isp_state_t *ui_state)
{
    cam_sensor_isp_state_t bsp_state;
    if (!ui_state || cam_sensor_isp_get_state(&bsp_state) != ESP_OK) {
        return false;
    }

    *ui_state = (ui_isp_state_t){
        .contrast_info = {
            bsp_state.contrast_info.supported,
            bsp_state.contrast_info.minimum,
            bsp_state.contrast_info.maximum,
            bsp_state.contrast_info.step,
            bsp_state.contrast_info.default_value,
        },
        .saturation_info = {
            bsp_state.saturation_info.supported,
            bsp_state.saturation_info.minimum,
            bsp_state.saturation_info.maximum,
            bsp_state.saturation_info.step,
            bsp_state.saturation_info.default_value,
        },
        .hue_info = {
            bsp_state.hue_info.supported,
            bsp_state.hue_info.minimum,
            bsp_state.hue_info.maximum,
            bsp_state.hue_info.step,
            bsp_state.hue_info.default_value,
        },
        .contrast_auto = bsp_state.contrast_auto,
        .saturation_auto = bsp_state.saturation_auto,
        .contrast_valid = bsp_state.contrast_valid,
        .saturation_valid = bsp_state.saturation_valid,
        .hue_valid = bsp_state.hue_valid,
        .contrast = bsp_state.contrast,
        .saturation = bsp_state.saturation,
        .hue = bsp_state.hue,
        .exposure_valid = bsp_state.exposure_valid,
        .gain_valid = bsp_state.gain_valid,
        .white_balance_valid = bsp_state.white_balance_valid,
        .exposure_us = bsp_state.exposure_us,
        .gain_x1000 = bsp_state.gain_x1000,
        .red_gain_x1000 = bsp_state.red_gain_x1000,
        .blue_gain_x1000 = bsp_state.blue_gain_x1000,
    };
    return true;
}
```

- [ ] **Step 2: Add void adapters for esp_err_t setters**

为六个 UI setter 各加一个薄适配函数，调用对应 `cam_sensor_isp_*`，失败时用 `ESP_LOGW` 记录；不得在 UI handler 中重试或等待。

- [ ] **Step 3: Inject all ISP handlers**

向现有复合字面量加入：

```c
.isp_state_get = get_ui_isp_state,
.isp_contrast_auto_set = set_ui_isp_contrast_auto,
.isp_contrast_set = set_ui_isp_contrast,
.isp_saturation_auto_set = set_ui_isp_saturation_auto,
.isp_saturation_set = set_ui_isp_saturation,
.isp_hue_set = set_ui_isp_hue,
```

保持 `cam_sensor_init()` 在 `setupUi()`/`ui_bind_dashboard()` 之前。

- [ ] **Step 4: Run the complete build**

Run: `./agentic/idf_build.sh`

Timeout: 600000 ms.

Expected: 完整构建成功，无新增 compiler warning；生成 `.bin` 和 `.elf`。

### Task 8: Verify generated configuration and hardware behavior

**Files:**
- Verify: `build/esp-idf/espressif__esp_ipa/esp_video_ipa_config.c`
- Verify: `build/*.elf`
- Verify: `agentic/.esp-agent/rtt.log`

- [ ] **Step 1: Confirm target connectivity**

Run: `python3 agentic/esp_target.py health`

Expected: OpenOCD 响应且 ESP32-P4 target 可访问。若连接失败，先运行 `./agentic/esp-session-start.sh` 再重试。

- [ ] **Step 2: Flash and run the app**

Run: `python3 agentic/esp_target.py flash-and-run build/ --app-only`

Expected: 应用烧录成功并运行，不使用额外 `reset run`。

- [ ] **Step 3: Restart RTT against the new ELF**

Run in background: `python3 agentic/rtt_reader.py --elf build/ESP32P4_Detection.elf --output agentic/.esp-agent/rtt.log --kill-existing`

若 ELF 名不同，以 `build/` 实际项目 ELF 为准；Expected: RTT control block initialized。

- [ ] **Step 4: Verify boot and device discovery**

检查 RTT：

- `/dev/video20` 打开成功；
- Contrast/Saturation/Hue query 成功且范围分别与驱动一致；
- 无 panic、watchdog、重复 ioctl error；
- vision 预览和推理仍持续运行。

- [ ] **Step 5: Exercise UI golden path**

在设置页验证：

1. Contrast/Saturation 默认 Auto 按钮 checked、slider disabled；
2. 两个自动值和三项状态约每 500 ms 更新；
3. 点击 Contrast Auto 后只启用 Contrast slider，Saturation 保持 Auto；
4. 拖动 Contrast，等待数秒且改变环境亮度，值不被 AEN 覆盖；
5. 切回 Auto，值重新随算法变化；
6. Saturation 重复相同步骤；
7. Hue 拖到 0、中间、最大，标签和画面稳定，快速拖动无卡顿；
8. 曝光显示 ms、增益显示倍率、白平衡显示 `R/B` 两值且不截断。

- [ ] **Step 6: Verify restart defaults and regressions**

再次执行 app-only flash-and-run 或断电重启，确认 Contrast/Saturation 回 Auto、Hue 回驱动默认；在标准光、暗光、不同色温下观察 AE/AWB 收敛，并确认检测 FPS、置信度和误检无明显回退。

- [ ] **Step 7: Run completion verification before reporting**

读取并执行 `Skills/superpowers-skills/skills/verification-before-completion/SKILL.md`。只有完整构建、目标运行和 UI 操作证据均通过后，才能声称功能完成；无法实测的项目必须明确列出。

## Commit guidance

本计划不自动创建 commit。若用户明确要求提交，按仓库现有中文提交风格审查并分组暂存上述文件，且不得包含当前工作区其他未关联改动、`.claude/`、`.codegraph/` 或环境文件。
