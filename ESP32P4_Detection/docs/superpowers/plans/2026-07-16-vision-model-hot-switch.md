# 视觉模型热切换实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在采集和预览持续运行的前提下，由视觉推理任务分别热切换面单与 Logo 模型，并将成功选择持久化到 NVS。

**Architecture:** `vision_model.cpp` 持有两个只读模型注册表、活动句柄、活动 ID、长度为 1 的请求队列和线程安全状态快照。调用方只投递 `(stage, model_id)`；`vision_detect_task()` 在上一帧完整两级级联结束、下一帧稳定帧获取之前消费请求，以“释放旧模型 → 加载并验证新模型 → 提交 NVS → 发布新句柄/ID”的低内存事务完成切换，失败时重载旧模型。系统启动层统一初始化 NVS，模型层只读写 `vision_model` 命名空间。

**Tech Stack:** ESP-IDF 5.5、FreeRTOS queue、ESP-DL、SPIFFS、NVS、C/C++ `extern "C"`、JTAG/RTT

---

## 文件职责与改动边界

- `main/system_init.c`：在任何使用 NVS 的业务组件启动前初始化默认 NVS 分区；仅系统层可以执行损坏/版本不兼容时的全分区恢复。
- `main/CMakeLists.txt`：声明系统启动层对 `nvs_flash` 的直接依赖。
- `components/vision/CMakeLists.txt`：声明模型层对 `nvs_flash` 的直接依赖。
- `components/vision/detector/vision_model.h`：定义稳定模型 ID、只读注册表描述、完整切换状态快照和异步请求/查询接口；复用现有 `vision_stage_t`，不引入第二套阶段类型。
- `components/vision/detector/vision_model.cpp`：实现私有注册表、模型有效性、NVS 恢复、请求队列、状态同步、低内存事务和完整级联互斥。
- `components/vision/framework/vision_detect.c`：仅在推理任务安全点调用一次非阻塞的待处理请求消费函数。
- `docs/superpowers/specs/2026-07-16-vision-model-hot-switch-design.md`：保持 API 名称和“先提交 NVS、后发布活动状态”的事务顺序与实现一致。

当前 `model/` 只有 `waybill.espdl` 和 `logo.espdl`。首版每个阶段只有一个真实默认条目；不得复制模型文件、伪造第二个 ID，或把不存在的文件暴露为可选模型。增加第二套真实模型时，只追加对应阶段的注册表记录和 SPIFFS 资产。

---

### Task 1: 初始化 NVS 并声明组件依赖

**Files:**
- Modify: `main/system_init.c:1-23`
- Modify: `main/CMakeLists.txt:1-3`
- Modify: `components/vision/CMakeLists.txt:12-24`

- [ ] **Step 1: 在系统启动入口加入 NVS 初始化**

在 `main/system_init.c` 引入 `nvs_flash.h`，并在 `System_Init()` 第一条业务初始化之前执行默认分区初始化。只在 `ESP_ERR_NVS_NO_FREE_PAGES` 或 `ESP_ERR_NVS_NEW_VERSION_FOUND` 时由系统层擦除并重建；其他错误直接由 `ESP_ERROR_CHECK` 阻止后续组件在未初始化 NVS 上运行。

```c
#include "nvs_flash.h"

static void system_nvs_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

void System_Init(void)
{
    ESP_LOGI(TAG, "System initialization start");
    system_nvs_init();
```

模型层不得调用 `nvs_flash_init()` 或 `nvs_flash_erase()`，避免局部功能擅自管理全局默认分区。

- [ ] **Step 2: 增加直接构建依赖**

`main/CMakeLists.txt`：

```cmake
idf_component_register(SRCS "main.c" "system_init.c"
                    INCLUDE_DIRS "."
                    REQUIRES bsp UI Ethernet_app Sorter_app system_monitor vision screen_uvc nvs_flash)
```

`components/vision/CMakeLists.txt` 的 `REQUIRES` 末尾追加：

```cmake
        spiffs
        nvs_flash
```

- [ ] **Step 3: 增量构建验证 NVS 接入**

Run: `./agentic/idf_build.sh`

Expected: 构建成功；没有 `nvs_flash_init`、`nvs_open` 或组件依赖相关的未声明/未解析错误。编译命令超时必须设为 600000 ms。

---

### Task 2: 定义稳定公开契约和只读模型注册表

**Files:**
- Modify: `components/vision/detector/vision_model.h:15-86`
- Modify: `components/vision/detector/vision_model.cpp:46-129`

- [ ] **Step 1: 在头文件定义模型 ID、描述和完整状态快照**

保留现有 `vision_stage_t`，在其后增加以下定义。ID 按阶段分段，后续不得复用或改变已发布 ID 的含义。

```c
#include <stddef.h>
#include "esp_err.h"

#define VISION_MODEL_ID_INVALID UINT32_MAX

typedef uint32_t vision_model_id_t;

enum {
    VISION_MODEL_ID_WAYBILL_DEFAULT = 0x00010001u,
    VISION_MODEL_ID_LOGO_DEFAULT = 0x00020001u,
};

typedef struct {
    vision_model_id_t id;
    vision_stage_t stage;
    const char *display_name;
} vision_model_entry_t;

typedef enum {
    VISION_MODEL_SWITCH_IDLE = 0,
    VISION_MODEL_SWITCH_QUEUED,
    VISION_MODEL_SWITCH_SWITCHING,
    VISION_MODEL_SWITCH_SUCCEEDED,
    VISION_MODEL_SWITCH_FAILED_RESTORED,
    VISION_MODEL_SWITCH_FAILED_UNAVAILABLE,
} vision_model_switch_state_t;

typedef struct {
    vision_model_switch_state_t state;
    vision_stage_t stage;
    vision_model_id_t requested_id;
    vision_model_id_t active_id;
    esp_err_t error;
} vision_model_switch_status_t;
```

在现有模型层 API 后声明：

```c
const vision_model_entry_t *vision_model_registry_get(
    vision_stage_t stage, size_t *count);

esp_err_t vision_model_request_switch(
    vision_stage_t stage, vision_model_id_t model_id);

esp_err_t vision_model_get_switch_status(
    vision_model_switch_status_t *out_status);

vision_model_id_t vision_model_get_active_id(vision_stage_t stage);

void vision_model_process_pending_switch(void);
```

`vision_model_process_pending_switch()` 标明只能由推理任务调用；它是框架内部驱动入口，不执行于 UI/LVGL handler。

- [ ] **Step 2: 在 `vision_model.cpp` 建立公开描述与私有加载记录**

删除固定文件宏作为加载真值来源，保留阈值默认值。公开数组只含 ID、阶段和显示名；私有记录关联文件名与 NMS，不向调用方暴露文件路径或可写数组。

```cpp
struct model_registry_record_t {
    const vision_model_entry_t *entry;
    const char *file_name;
    float nms_thr;
};

static const vision_model_entry_t s_waybill_entries[] = {
    {VISION_MODEL_ID_WAYBILL_DEFAULT,
     VISION_STAGE_WAYBILL,
     "Waybill Default"},
};

static const vision_model_entry_t s_logo_entries[] = {
    {VISION_MODEL_ID_LOGO_DEFAULT,
     VISION_STAGE_LOGO,
     "Logo Default"},
};

static const model_registry_record_t s_waybill_registry[] = {
    {&s_waybill_entries[0], "waybill.espdl", VISION_WAYBILL_NMS_THR},
};

static const model_registry_record_t s_logo_registry[] = {
    {&s_logo_entries[0], "logo.espdl", VISION_LOGO_NMS_THR},
};
```

增加私有查找函数，必须同时校验阶段和 ID，跨阶段 ID 返回 `nullptr`：

```cpp
static const model_registry_record_t *find_registry_record(
    vision_stage_t stage, vision_model_id_t id)
{
    const model_registry_record_t *records = nullptr;
    size_t count = 0;
    if (stage == VISION_STAGE_WAYBILL) {
        records = s_waybill_registry;
        count = sizeof(s_waybill_registry) / sizeof(s_waybill_registry[0]);
    } else if (stage == VISION_STAGE_LOGO) {
        records = s_logo_registry;
        count = sizeof(s_logo_registry) / sizeof(s_logo_registry[0]);
    } else {
        return nullptr;
    }
    for (size_t i = 0; i < count; ++i) {
        if (records[i].entry->id == id) {
            return &records[i];
        }
    }
    return nullptr;
}
```

- [ ] **Step 3: 实现只读注册表查询**

```cpp
extern "C" const vision_model_entry_t *vision_model_registry_get(
    vision_stage_t stage, size_t *count)
{
    if (!count) {
        return nullptr;
    }
    if (stage == VISION_STAGE_WAYBILL) {
        *count = sizeof(s_waybill_entries) / sizeof(s_waybill_entries[0]);
        return s_waybill_entries;
    }
    if (stage == VISION_STAGE_LOGO) {
        *count = sizeof(s_logo_entries) / sizeof(s_logo_entries[0]);
        return s_logo_entries;
    }
    *count = 0;
    return nullptr;
}
```

- [ ] **Step 4: 构建验证公开类型在 C/C++ 两侧一致**

Run: `./agentic/idf_build.sh`

Expected: 构建成功；C/C++ 两侧统一使用 `vision_stage_t`，没有枚举转换、`size_t` 或 `esp_err_t` 未定义错误。

---

### Task 3: 拒绝半初始化模型并扩大完整级联互斥范围

**Files:**
- Modify: `components/vision/detector/vision_model.cpp:272-449`
- Modify: `components/vision/detector/vision_model.cpp:459-522`
- Modify: `components/vision/detector/vision_model.cpp:839-946`

- [ ] **Step 1: 让 `PicoDetect` 从确定的空状态开始**

构造函数初始化列表必须先置空基类的三个裸指针，避免输入张量异常后提前返回时，基类析构函数删除未初始化地址。

```cpp
PicoDetect(const char *path, float score_thr, float nms_thr)
    : m_score_thr(score_thr)
{
    m_model = nullptr;
    m_image_preprocessor = nullptr;
    m_postprocessor = nullptr;
```

在所有装配结束后提供显式有效性检查：

```cpp
bool valid() const
{
    return m_model != nullptr &&
           m_model->get_inputs().size() == 1 &&
           m_image_preprocessor != nullptr &&
           m_postprocessor != nullptr;
}
```

- [ ] **Step 2: 让加载函数拒绝非空但无效的对象**

```cpp
det->model = new (std::nothrow) PicoDetect(
    path.c_str(), score_thr, nms_thr);
if (!det->model || !det->model->valid()) {
    ESP_LOGE(TAG, "invalid model %s", path.c_str());
    delete det->model;
    delete det;
    return NULL;
}
```

只有 `valid()` 成功后才打印 `loaded model`，无效模型不得成为活动句柄或写入 NVS。

- [ ] **Step 3: 将互斥从单模型调用提升到完整两级级联**

移除 `vision_detector_run_internal()` 内部的 `s_model_mutex` 锁，避免外层级联锁与内层重复加锁死锁。固定图片启动测试仍处于任务创建前的单线程阶段，不需要运行时模型锁。

在 `vision_model_run()` 参数和句柄检查前后按以下顺序处理：

```cpp
extern "C" int vision_model_run(const uint8_t *buf, int width, int height,
                                vision_model_det_t *dets, int max)
{
    if (!buf || !dets || max < 1) {
        return -1;
    }
    std::lock_guard<std::mutex> model_lock(s_model_mutex);
    if (!s_waybill || !s_logo) {
        return -1;
    }
```

该锁必须一直持有到级联函数所有提前返回和正常返回结束，覆盖面单推理、ROI 裁剪、Logo 推理和坐标映射。

阈值 setter 保持“先更新阈值值并释放 `s_threshold_mutex`，再获取 `s_model_mutex` 更新后处理器”的顺序，禁止同时反向持有两个锁。

- [ ] **Step 4: 增量构建并确认无递归锁路径**

Run: `./agentic/idf_build.sh`

Expected: 构建成功；CodeGraph/源码复核显示 `vision_detector_run_internal()` 不再获取 `s_model_mutex`，`vision_model_run()` 和阈值更新路径获取该锁。

---

### Task 4: 启动时从 NVS 恢复并修正模型选择

**Files:**
- Modify: `components/vision/detector/vision_model.cpp:20-44`
- Modify: `components/vision/detector/vision_model.cpp:526-545`
- Modify: `components/vision/detector/vision_model.cpp:701-798`

- [ ] **Step 1: 增加 NVS、队列和状态存储**

引入：

```cpp
#include "nvs.h"
#include "freertos/queue.h"
```

定义固定存储键和运行时状态：

```cpp
#define VISION_MODEL_NVS_NAMESPACE "vision_model"
#define VISION_MODEL_NVS_WAYBILL_KEY "waybill_id"
#define VISION_MODEL_NVS_LOGO_KEY "logo_id"

struct model_switch_request_t {
    vision_stage_t stage;
    vision_model_id_t model_id;
};

static QueueHandle_t s_switch_queue;
static std::mutex s_switch_status_mutex;
static vision_model_switch_status_t s_switch_status = {
    VISION_MODEL_SWITCH_IDLE,
    VISION_STAGE_WAYBILL,
    VISION_MODEL_ID_INVALID,
    VISION_MODEL_ID_INVALID,
    ESP_OK,
};
static vision_model_id_t s_waybill_active_id = VISION_MODEL_ID_INVALID;
static vision_model_id_t s_logo_active_id = VISION_MODEL_ID_INVALID;
static bool s_waybill_available;
static bool s_logo_available;
static bool s_model_started;
```

- [ ] **Step 2: 实现 NVS 读取、单键提交和默认 ID 辅助函数**

NVS ID 使用 `uint32_t`。`ESP_ERR_NVS_NOT_FOUND` 表示使用默认项并在模型加载成功后修正；其他打开/读取错误导致模型初始化失败。运行时写入必须执行 `nvs_set_u32()` 和 `nvs_commit()`，任一步失败都返回原始 `esp_err_t`。

```cpp
static vision_model_id_t default_model_id(vision_stage_t stage)
{
    return stage == VISION_STAGE_WAYBILL
        ? VISION_MODEL_ID_WAYBILL_DEFAULT
        : VISION_MODEL_ID_LOGO_DEFAULT;
}

static const char *nvs_key_for_stage(vision_stage_t stage)
{
    return stage == VISION_STAGE_WAYBILL
        ? VISION_MODEL_NVS_WAYBILL_KEY
        : VISION_MODEL_NVS_LOGO_KEY;
}
```

实现 `read_stored_model_id()`、`write_model_id()` 和启动阶段一次提交两个最终活动 ID 的 `write_active_model_ids()`。所有 handle 路径必须调用 `nvs_close()`。

- [ ] **Step 3: 将 `vision_model_init()` 改为注册表驱动恢复**

初始化顺序固定为：

1. 挂载模型 SPIFFS。
2. 创建长度为 1 的请求队列；创建失败返回 `false`。
3. 读取面单与 Logo 的 NVS ID。
4. ID 不在对应注册表时替换成该阶段默认 ID。
5. 按保存 ID 加载；失败且保存 ID 不是默认 ID 时尝试默认项。
6. 任一阶段最终没有有效句柄，释放两个句柄并返回 `false`。
7. 将最终两个活动 ID 一次写回并提交 NVS；提交失败释放句柄并返回 `false`。
8. 在状态锁下发布活动 ID、`IDLE` 状态和 `s_model_started = true`。

加载统一走注册表记录，阈值来自当前运行时 score threshold，NMS 来自该模型记录：

```cpp
static vision_detector_t *load_registered_model(
    const model_registry_record_t *record, float score_thr)
{
    return record
        ? vision_detector_load(record->file_name, score_thr, record->nms_thr)
        : nullptr;
}
```

`VISION_MODEL_BYPASS_LOAD` 诊断模式下不得把模型系统标记为 started；请求接口应返回 `ESP_ERR_INVALID_STATE`。

- [ ] **Step 4: 动态返回当前活动模型信息**

保留现有无参数 getter 以兼容 UI handler，但使用每任务快照避免切换线程改写调用方正在读取的缓冲：

```cpp
extern "C" const char *vision_model_get_model_info_string(void)
{
    static thread_local char info[96];
    std::lock_guard<std::mutex> lock(s_switch_status_mutex);
    const model_registry_record_t *waybill =
        find_registry_record(VISION_STAGE_WAYBILL, s_waybill_active_id);
    const model_registry_record_t *logo =
        find_registry_record(VISION_STAGE_LOGO, s_logo_active_id);
    snprintf(info, sizeof(info), "%s / %s",
             waybill ? waybill->entry->display_name : "Unavailable",
             logo ? logo->entry->display_name : "Unavailable");
    return info;
}
```

初始化前活动 ID 无效，安全返回 `Unavailable / Unavailable`；不得解引用空记录。

- [ ] **Step 5: 构建验证启动恢复代码**

Run: `./agentic/idf_build.sh`

Expected: 构建成功；NVS API 均已解析，启动加载不再直接引用固定模型文件宏。

---

### Task 5: 实现异步请求、状态查询和低内存回滚事务

**Files:**
- Modify: `components/vision/detector/vision_model.cpp`（注册表与初始化之后）

- [ ] **Step 1: 实现线程安全查询**

```cpp
extern "C" esp_err_t vision_model_get_switch_status(
    vision_model_switch_status_t *out_status)
{
    if (!out_status) {
        return ESP_ERR_INVALID_ARG;
    }
    std::lock_guard<std::mutex> lock(s_switch_status_mutex);
    *out_status = s_switch_status;
    return ESP_OK;
}

extern "C" vision_model_id_t vision_model_get_active_id(
    vision_stage_t stage)
{
    std::lock_guard<std::mutex> lock(s_switch_status_mutex);
    if (stage == VISION_STAGE_WAYBILL) {
        return s_waybill_active_id;
    }
    if (stage == VISION_STAGE_LOGO) {
        return s_logo_active_id;
    }
    return VISION_MODEL_ID_INVALID;
}
```

- [ ] **Step 2: 实现只校验和投递的请求 API**

请求顺序必须为：

1. 用 `find_registry_record()` 同步拒绝非法阶段、未知 ID 和跨阶段 ID，返回 `ESP_ERR_INVALID_ARG`。
2. 在状态锁内检查 `s_model_started` 和队列是否存在，否则 `ESP_ERR_INVALID_STATE`。
3. `QUEUED` 或 `SWITCHING` 时拒绝，不覆盖旧请求。
4. 仅当活动 ID 相同且状态锁保护的阶段 `available` 标志为 true 时，同步更新状态为 `SUCCEEDED` 并返回 `ESP_OK`，不入队、不重载、不写 NVS；请求线程不得获取 `s_model_mutex`，否则 LVGL handler 会等待整帧推理。
5. 用零等待 `xQueueSend(..., 0)` 投递；失败时状态保持原值并返回 `ESP_ERR_INVALID_STATE`。
6. 投递成功后在释放状态锁前写入 `QUEUED`、阶段、请求 ID、当前活动 ID 和 `ESP_OK`。

生产者持状态锁完成 `xQueueSend` 和 `QUEUED` 发布；消费者收到请求后也先获取同一状态锁再发布 `SWITCHING`，避免消费者抢先完成后被生产者反写为 `QUEUED`。

- [ ] **Step 3: 实现单阶段低内存切换事务**

增加按阶段返回句柄槽位、活动 ID 和阈值快照的私有辅助函数。事务只由推理任务调用，并在整个释放/加载/提交/回滚期间持有 `s_model_mutex`。

核心顺序：

```cpp
vision_detector_t **slot = detector_slot_for_stage(request.stage);
vision_model_id_t old_id = active_id_for_stage_locked(request.stage);
const model_registry_record_t *target =
    find_registry_record(request.stage, request.model_id);
const model_registry_record_t *old =
    find_registry_record(request.stage, old_id);

vision_detector_free(*slot);
*slot = nullptr;

vision_detector_t *replacement = load_registered_model(target, score_thr);
esp_err_t err = replacement
    ? write_model_id(request.stage, request.model_id)
    : ESP_FAIL;

if (replacement && err == ESP_OK) {
    *slot = replacement;
    publish_active_id(request.stage, request.model_id);
    publish_final_status(VISION_MODEL_SWITCH_SUCCEEDED, ESP_OK);
    return;
}

vision_detector_free(replacement);
vision_detector_t *restored = load_registered_model(old, score_thr);
*slot = restored;
if (restored) {
    publish_final_status(VISION_MODEL_SWITCH_FAILED_RESTORED, err);
} else {
    publish_final_status(VISION_MODEL_SWITCH_FAILED_UNAVAILABLE, err);
}
```

实际实现必须满足：

- 成功提交 NVS 后才发布新句柄和活动 ID。
- 新模型加载失败不写 NVS。
- NVS 提交失败时释放新模型并重载旧模型。
- `FAILED_RESTORED` 保留旧活动 ID并将阶段 `available` 设为 true；`FAILED_UNAVAILABLE` 也保留最后持久化 ID，但目标阶段句柄为 `NULL` 且 `available` 为 false。
- 阶段不可用时，请求与旧活动 ID相同也必须入队尝试重载，不能走“当前模型”快速成功路径。
- 未切换阶段的句柄和活动 ID不得修改。
- 每个状态迁移和失败原因同时写 `ESP_LOGx` 与简短 RTT 日志，日志包含 stage、requested ID、old ID、结果和 `esp_err_to_name(error)`。

- [ ] **Step 4: 实现推理任务调用的单次消费函数**

```cpp
extern "C" void vision_model_process_pending_switch(void)
{
    if (!s_switch_queue) {
        return;
    }
    model_switch_request_t request;
    if (xQueueReceive(s_switch_queue, &request, 0) != pdTRUE) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(s_switch_status_mutex);
        s_switch_status.state = VISION_MODEL_SWITCH_SWITCHING;
    }
    perform_switch_transaction(request);
}
```

函数每次最多处理一个请求且不阻塞等待队列；长度为 1 的队列与忙状态共同保证没有覆盖和并发切换。

- [ ] **Step 5: 增量构建并静态核对状态机**

Run: `./agentic/idf_build.sh`

Expected: 构建成功。逐条核对所有终态都写入 `stage`、`requested_id`、`active_id` 和 `error`；所有失败路径关闭 NVS handle、释放临时模型，并且没有把无效模型发布为活动句柄。

---

### Task 6: 在完整级联边界消费切换请求

**Files:**
- Modify: `components/vision/framework/vision_detect.c:64-68`

- [ ] **Step 1: 在下一帧稳定帧获取之前处理请求**

将调用放在 `VISION_NEW_FRAME` 唤醒后、`vision_stable_frame_acquire()` 前：

```c
while (true) {
    xEventGroupWaitBits(eg, VISION_NEW_FRAME, pdTRUE, pdFALSE, portMAX_DELAY);

    vision_model_process_pending_switch();

    vision_stable_slot_t *slot = vision_stable_frame_acquire();
```

该位置保证：

- 上一轮 `vision_model_run()` 及结果/slot 收尾已经完成。
- 不会在面单模型结束和 Logo 模型开始之间替换句柄。
- 切换期间没有稳定帧处于 `INFERENCING` 状态。
- fetch 和 display 任务不等待模型锁，采集与预览继续。
- 即使 `vision_is_detection_enabled()` 为 false，推理任务仍在每个新帧事件上消费切换请求。

- [ ] **Step 2: 构建完整固件**

Run: `./agentic/idf_build.sh`

Expected: 构建成功；无警告升级、未解析符号或 C/C++ ABI 错误。

---

### Task 7: 板上验证启动、持久化和运行连续性

**Files:**
- Verify only: `build/`
- Verify only: `agentic/.esp-agent/rtt.log`
- Verify only: `agentic/.esp-agent/openocd.log`

- [ ] **Step 1: 检查目标配置和 JTAG 会话**

Run: `python3 agentic/esp_target.py info`

Expected: 目标为 ESP32-P4，显示有效的烧录方式、ELF、OpenOCD/GDB 配置。

Run: `python3 agentic/esp_target.py health`

Expected: OpenOCD 和目标响应正常。若连接失败，运行 `./agentic/esp-session-start.sh` 后重试一次。

- [ ] **Step 2: 烧录并运行新固件**

Run: `python3 agentic/esp_target.py flash-and-run build/ --app-only`

Expected: 应用烧录成功并运行；不要额外执行 `reset run`。

- [ ] **Step 3: 重启 RTT 读取器并检查首次启动**

Run: `python3 agentic/rtt_reader.py --elf build/sample_project.elf --scan-only`

如果实际 ELF 名不同，以 `build/` 中本次构建生成的 ELF 为准。

Expected: `RTT control block initialized`。

后台 Run: `python3 agentic/rtt_reader.py --elf build/sample_project.elf --output agentic/.esp-agent/rtt.log --kill-existing`

Expected RTT/ESP_LOG evidence:

- SPIFFS 挂载成功。
- 面单与 Logo 默认真实模型均通过显式有效性检查并加载。
- NVS 中缺失或非法 ID 时回退默认 ID并提交修正。
- `vision_det` 持续输出帧日志，预览持续刷新，无 panic、空句柄访问或任务停滞。

- [ ] **Step 4: 验证重启恢复**

再次执行：`python3 agentic/esp_target.py flash-and-run build/ --app-only`

重启 RTT 读取器后确认活动 ID 从 `vision_model/waybill_id` 和 `vision_model/logo_id` 恢复，模型加载成功且不发生无意义的切换事务。

- [ ] **Step 5: 验证当前资产条件下可覆盖的 API 行为**

通过后续 UI handler、受控诊断调用或测试调用方验证以下不依赖第二套资产的行为：

- 两个注册表分别只返回本阶段的一个真实条目。
- 非法阶段、未知 ID、把 Logo ID传给面单阶段均同步返回 `ESP_ERR_INVALID_ARG`。
- 请求当前可用活动 ID 返回 `ESP_OK`，状态为 `SUCCEEDED`，日志中没有模型释放/重载和 NVS 写入。

如果本阶段没有测试调用入口，不得临时占用现有 UI 控件或把诊断调用留在生产启动路径；记录这些 API 项为“等待 UI/测试调用方接入验证”，不能虚报已执行。

- [ ] **Step 6: 明确当前无法执行的真实多模型用例**

由于每个阶段目前只有一个真实模型，以下用例必须等第二套同版本、ASCII 文件名的真实 `.espdl` 资产加入对应注册表后执行：

- 成功切到不同模型 ID并验证后续推理使用新句柄。
- 新模型加载失败后 `FAILED_RESTORED`。
- 新旧模型均加载失败后的 `FAILED_UNAVAILABLE`。
- NVS 提交失败触发旧模型回滚。
- 面单/Logo 不同模型之间独立切换。
- 切换请求在检测关闭时仍被推理任务消费。
- 请求处于 `QUEUED`/`SWITCHING` 时第二个有效请求返回 `ESP_ERR_INVALID_STATE`。

不得通过复制同一模型、公开不存在文件或伪造注册表项来制造“通过”结果。

- [ ] **Step 7: 完成前验证**

按 `verification-before-completion` 工作流重新执行最终构建，并检查最新 RTT 日志和 git diff。确认只改动本计划列出的文件，没有覆盖工作区原有修改，也没有修改生成 UI 文件或新增 UI 控件。

---

## 实施约束

- 当前工作区已有大量未提交修改；每次编辑前以最新磁盘内容为准，只做精确局部修改。
- 未经用户明确要求，不创建 commit、不 amend、不 push。
- 不修改 `managed_components/espressif__esp-dl`；有效性修复只在项目的 `PicoDetect` 子类完成。
- 不增加 UI 控件、不修改 AnyUI 生成文件、不扩展 `EVT_VISION`；UI 接入留到控件存在后的独立任务。
- 不重启 fetch/display 任务，不停止相机，不改变稳定帧和上传状态机。
- 新增真实模型必须由与运行时 ESP-DL 版本一致的工具导出，文件名必须为 ASCII。
