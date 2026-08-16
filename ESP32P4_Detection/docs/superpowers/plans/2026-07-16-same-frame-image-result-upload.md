# 推理同帧图像与检测结果上传 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将进入推理的 `1024×600 RGB888` 帧用 PPA 固定到稳定 PSRAM 槽，并在新包裹上升沿通过一个 v2 TCP 事务上传该帧的无框 JPEG 和全部原图检测框。

**Architecture:** V4L2 ring 增加短期 acquire/release，保证 PPA 复制期间源缓冲不被 QBUF；三个稳定 RGB 槽承载 PPA 输出、推理输入和 JPEG 输入。vision 通过非阻塞回调把稳定帧所有权交给 Ethernet，Ethernet 编码完成后归还槽，并按“公共头 + 元数据 + 框数组 + JPEG”分段发送 v2 图像事务。

**Tech Stack:** ESP-IDF 5.5.4、ESP32-P4 PPA SRM/2D-DMA、V4L2、FreeRTOS、esp_new_jpeg、lwIP TCP、PSRAM DMA。

**Scope:** 本计划只覆盖当前固件仓库。上位机源码不在 `E:\ESP32P4_Detection`，其接收与绘制实现应在提供上位机仓库路径后单独制定计划；本计划会固定并验证完整线上字节契约。

**Git:** 当前工作树已有大量用户改动。实施过程中只修改本计划列出的文件，不执行清理、回退或提交；仅在用户明确要求后创建 commit。

---

## 文件结构

### 新建

- `components/vision/framework/vision_upload.h`：vision 与 Ethernet 之间的稳定帧视图、框元数据、提交回调和释放接口。
- `components/vision/framework/vision_stable_frame.c`：三个 DMA PSRAM 槽、PPA 1:1 复制、槽状态机和回调所有权。
- `components/Ethernet_app/include/image_result_protocol.h`：v2 packed 协议结构、常量和编译期尺寸断言。

### 修改

- `components/bsp/include/bsp_cam_sensor.h`：公开编译期 V4L2 缓冲容量 `CAM_SENSOR_FB_COUNT`，供 BSP 数组与 vision 固定 pin 表共用。
- `components/bsp/bsp_cam_sensor.c`：统一使用 `CAM_SENSOR_FB_COUNT`，避免 BSP 与 vision 重复硬编码容量。
- `components/vision/framework/vision_internal.h`：增加 `frame_id`、短期帧引用和 stable-frame 内部接口，最终删除旧带框快照接口。
- `components/vision/framework/vision_app.c`：实现 ring pin/deferred QBUF、初始化 stable-frame 模块，并在 Ethernet 迁移后删除 `640×375` 带框快照资源与函数。
- `components/vision/framework/vision_detect.c`：在稳定槽上推理，并在上升沿提交无框原图和全部原图框。
- `components/vision/framework/vision.h`：在 Ethernet 迁移后移除旧 `vision_boxed_snapshot_take()` 公共接口；`vision_upload.h` 由 vision 组件的公开 include 目录直接导出。
- `components/vision/CMakeLists.txt`：编译 `vision_stable_frame.c`。
- `components/Ethernet_app/ethernet_app.c`：接收稳定帧、编码 1024×600 JPEG、保存 v2 元数据、发送 v2 事务并释放 RGB 槽。
- `components/Ethernet_app/CMakeLists.txt`：保持对 vision 和 esp_new_jpeg 的依赖，不新增第三方组件。

---

### Task 1: 固定 v2 图像协议结构

**Files:**
- Create: `components/Ethernet_app/include/image_result_protocol.h`
- Modify: `components/Ethernet_app/ethernet_app.c:63-108`

- [ ] **Step 1: 新建协议头并定义精确字节布局**

写入：

```c
#pragma once

#include <stdint.h>

#define ESP_HOST_MAGIC                  0x32505345u
#define ESP_HOST_IMAGE_VERSION_V2       2u
#define ESP_HOST_TYPE_IMAGE_RESULT      0x01u
#define ESP_HOST_PIXEL_JPEG             2u
#define ESP_HOST_IMAGE_WIDTH            1024u
#define ESP_HOST_IMAGE_HEIGHT           600u
#define ESP_HOST_IMAGE_META_SIZE        32u
#define ESP_HOST_IMAGE_BOX_SIZE         16u
#define ESP_HOST_IMAGE_MAX_BOXES        8u

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "image result v2 wire protocol requires little-endian target"
#endif

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t type;
    uint32_t header_size;
    uint32_t seq;
    uint64_t timestamp_ms;
    uint32_t payload_len;
    uint16_t width;
    uint16_t height;
    uint16_t pixel_format;
    uint16_t reserved;
    uint32_t reserved2;
} esp_host_packet_header_t;

typedef struct __attribute__((packed)) {
    uint32_t frame_id;
    uint64_t capture_timestamp_us;
    uint32_t jpeg_len;
    uint16_t box_count;
    uint16_t primary_class_id;
    uint16_t primary_confidence;
    uint16_t infer_time_ms;
    uint16_t source_width;
    uint16_t source_height;
    uint16_t meta_size;
    uint16_t box_size;
} esp_host_image_meta_v2_t;

typedef struct __attribute__((packed)) {
    uint8_t stage;
    uint8_t category;
    uint16_t score;
    uint16_t x1;
    uint16_t y1;
    uint16_t x2;
    uint16_t y2;
    uint16_t flags;
    uint16_t reserved;
} esp_host_image_box_v2_t;

_Static_assert(sizeof(esp_host_packet_header_t) == 40, "packet header must be 40 bytes");
_Static_assert(sizeof(esp_host_image_meta_v2_t) == 32, "image metadata must be 32 bytes");
_Static_assert(sizeof(esp_host_image_box_v2_t) == 16, "image box must be 16 bytes");
```

- [ ] **Step 2: 让 Ethernet 使用共享协议定义**

在 `ethernet_app.c` 包含 `image_result_protocol.h`，删除本文件重复的 `ESP_HOST_MAGIC`、JPEG pixel format 和 `esp_host_packet_header_t` 定义。迁移期保留 `ESP_HOST_TYPE_IMAGE` 供旧 sender 构建；Task 6 切换到 `ESP_HOST_TYPE_IMAGE_RESULT` 后再删除。控制、metrics、SIM_LINE 仍沿用 version 1；只有图像结果使用 version 2。

- [ ] **Step 3: 运行主机端尺寸校验**

Run:

```bash
python3 -c "import struct; assert struct.calcsize('<IHHIIQIHHHHI') == 40; assert struct.calcsize('<IQIHHHHHHHH') == 32; assert struct.calcsize('<BBHHHHHHH') == 16; print('protocol sizes ok')"
```

Expected:

```text
protocol sizes ok
```

- [ ] **Step 4: 构建确认 packed 定义与现有代码兼容**

Run（Bash timeout 设为 600000）：

```bash
./agentic/idf_build.sh
```

Expected: `Project build complete`，无结构重复定义或 static assertion 错误。

- [ ] **Step 5: 检查阶段 diff**

Run:

```bash
git diff -- components/Ethernet_app/include/image_result_protocol.h components/Ethernet_app/ethernet_app.c
```

Expected: 只包含协议定义抽取和 include 调整，旧图像 sender 仍可构建；不提交 commit。

---

### Task 2: 为 V4L2 ring 增加短期 pin/release

**Files:**
- Modify: `components/bsp/include/bsp_cam_sensor.h:18-43`
- Modify: `components/bsp/bsp_cam_sensor.c:30-45,108-150,176-218`
- Modify: `components/vision/framework/vision_internal.h:29-47`
- Modify: `components/vision/framework/vision_app.c:119-162,357-424,554-570`

- [ ] **Step 1: 公开唯一的编译期 V4L2 缓冲容量**

在 `bsp_cam_sensor.h` 增加：

```c
#define CAM_SENSOR_FB_COUNT 5
```

把 `bsp_cam_sensor.c` 内私有 `CAM_FB_COUNT` 的所有定义和引用替换为 `CAM_SENSOR_FB_COUNT`；`cam_sensor_get_fb_count()` 继续返回该常量。这样固定 pin 表和 BSP mmap 数组使用同一容量定义。

- [ ] **Step 2: 扩展帧与引用类型**

将 `vision_frame_t` 增加 `frame_id`，并定义 acquire 引用：

```c
typedef struct {
    const uint8_t *buf;
    int width;
    int height;
    size_t len;
    int64_t timestamp;
    uint32_t frame_id;
} vision_frame_t;

typedef struct {
    vision_frame_t frame;
    bool acquired;
} vision_frame_ref_t;

bool vision_frame_acquire_latest(vision_frame_ref_t *out);
void vision_frame_release(vision_frame_ref_t *ref);
```

保留 `vision_frame_peek_latest()` 供 LCD 显示任务继续使用。

- [ ] **Step 3: 增加固定 pin 表**

在 `vision_app.c` 增加：

```c
typedef struct {
    const uint8_t *buf;
    uint32_t frame_id;
    uint16_t pin_count;
    bool pending_return;
} vision_frame_pin_t;

static vision_frame_pin_t s_pins[CAM_SENSOR_FB_COUNT];
static uint32_t s_next_frame_id;
```

`ring_init()` 校验 `cam_sensor_get_fb_count() == CAM_SENSOR_FB_COUNT`，清零固定表；不为 pin 记录做堆分配，也不在运行期动态增长。

- [ ] **Step 4: 实现 acquire**

在 ring mutex 内取得最新 ring 条目，查找或创建 `(buf, frame_id)` pin 记录并递增 `pin_count`：

```c
bool vision_frame_acquire_latest(vision_frame_ref_t *out)
{
    if (!out || !s_ring_mutex) return false;
    memset(out, 0, sizeof(*out));

    xSemaphoreTake(s_ring_mutex, portMAX_DELAY);
    if (s_ring_count == 0) {
        xSemaphoreGive(s_ring_mutex);
        return false;
    }

    int idx = (s_ring_head + s_ring_count - 1) % s_ring_cap;
    vision_frame_t frame = s_ring[idx];
    vision_frame_pin_t *pin = find_or_create_pin_locked(frame.buf, frame.frame_id);
    if (!pin) {
        xSemaphoreGive(s_ring_mutex);
        return false;
    }
    pin->pin_count++;
    out->frame = frame;
    out->acquired = true;
    xSemaphoreGive(s_ring_mutex);
    return true;
}
```

`find_or_create_pin_locked()` 只复用 `pin_count==0 && !pending_return` 的空记录。

- [ ] **Step 5: 修改 ring 回收为 deferred QBUF**

`ring_update()` 弹出最旧帧时，在 ring mutex 内查找同代 pin：

```c
vision_frame_pin_t *pin = find_pin_locked(old.buf, old.frame_id);
if (pin && pin->pin_count > 0) {
    pin->pending_return = true;
} else {
    to_return = (uint8_t *)old.buf;
    clear_pin_locked(pin);
}
```

仍然只在 mutex 外调用 `cam_sensor_return_frame(to_return)`。

- [ ] **Step 6: 实现 release**

```c
void vision_frame_release(vision_frame_ref_t *ref)
{
    if (!ref || !ref->acquired || !s_ring_mutex) return;
    uint8_t *to_return = NULL;

    xSemaphoreTake(s_ring_mutex, portMAX_DELAY);
    vision_frame_pin_t *pin = find_pin_locked(ref->frame.buf, ref->frame.frame_id);
    if (pin && pin->pin_count > 0) {
        pin->pin_count--;
        if (pin->pin_count == 0 && pin->pending_return) {
            to_return = (uint8_t *)pin->buf;
            clear_pin_locked(pin);
        } else if (pin->pin_count == 0) {
            clear_pin_locked(pin);
        }
    }
    ref->acquired = false;
    xSemaphoreGive(s_ring_mutex);

    if (to_return) cam_sensor_return_frame(to_return);
}
```

- [ ] **Step 7: 在 fetch 阶段生成 frame_id**

`vision_fetch_task()` 每次成功 DQBUF 后递增 `s_next_frame_id`，跳过 0，并写入 `vision_frame_t.frame_id`。同一个 mmap 地址被重新填充时必须获得新 `frame_id`。

- [ ] **Step 8: 构建验证**

Run（timeout 600000）：

```bash
./agentic/idf_build.sh
```

Expected: 构建成功；显示侧 `vision_frame_peek_latest()` 无签名变化，检测侧尚未迁移但可继续编译。

---

### Task 3: 实现三个稳定 RGB 槽和 PPA 复制

**Files:**
- Create: `components/vision/framework/vision_upload.h`
- Create: `components/vision/framework/vision_stable_frame.c`
- Modify: `components/vision/framework/vision_internal.h`
- Modify: `components/vision/framework/vision_app.c:604-627`
- Modify: `components/vision/CMakeLists.txt:2-9`

- [ ] **Step 1: 定义公开上传视图和回调**

`vision_upload.h` 定义：

```c
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VISION_UPLOAD_WIDTH 1024
#define VISION_UPLOAD_HEIGHT 600
#define VISION_UPLOAD_RGB_BYTES ((size_t)VISION_UPLOAD_WIDTH * VISION_UPLOAD_HEIGHT * 3)
#define VISION_UPLOAD_MAX_BOXES 8

typedef struct {
    uint8_t stage;
    uint8_t category;
    uint16_t score_x1000;
    uint16_t x1;
    uint16_t y1;
    uint16_t x2;
    uint16_t y2;
} vision_upload_box_t;

typedef struct vision_upload_frame {
    const uint8_t *rgb888;
    size_t rgb_len;
    uint16_t width;
    uint16_t height;
    uint32_t frame_id;
    int64_t capture_timestamp_us;
    vision_upload_box_t boxes[VISION_UPLOAD_MAX_BOXES];
    uint16_t box_count;
    uint16_t primary_class_id;
    uint16_t primary_confidence_x1000;
    uint16_t infer_time_ms;
    void *slot_token;
} vision_upload_frame_t;

typedef bool (*vision_upload_submit_cb_t)(const vision_upload_frame_t *frame, void *ctx);

void vision_upload_set_submit_callback(vision_upload_submit_cb_t cb, void *ctx);
bool vision_upload_frame_begin_encoding(const vision_upload_frame_t *frame);
bool vision_upload_frame_release(const vision_upload_frame_t *frame);
```

回调契约：返回 true 表示接收方接管稳定槽并必须最终 release；返回 false 表示未接管，vision 立即释放。

- [ ] **Step 2: 定义内部 stable-frame 接口**

在 `vision_internal.h` 增加不透明类型和接口：

```c
typedef struct vision_stable_slot vision_stable_slot_t;

esp_err_t vision_stable_frame_init(void);
vision_stable_slot_t *vision_stable_frame_acquire(void);
esp_err_t vision_stable_frame_copy_from_ref(vision_stable_slot_t *slot,
                                            const vision_frame_ref_t *ref);
uint8_t *vision_stable_frame_pixels(vision_stable_slot_t *slot);
bool vision_stable_frame_set_inferencing(vision_stable_slot_t *slot);
bool vision_stable_frame_submit(vision_stable_slot_t *slot,
                                const vision_model_det_t *dets,
                                int det_count,
                                uint16_t primary_class_id,
                                uint16_t primary_confidence_x1000,
                                uint16_t infer_time_ms);
bool vision_stable_frame_discard(vision_stable_slot_t *slot);
```

- [ ] **Step 3: 实现槽状态机和静态资源**

在 `vision_stable_frame.c` 定义三个槽：

```c
typedef enum {
    STABLE_SLOT_FREE,
    STABLE_SLOT_COPYING,
    STABLE_SLOT_INFERENCING,
    STABLE_SLOT_ENCODE_PENDING,
    STABLE_SLOT_ENCODING,
} stable_slot_state_t;

struct vision_stable_slot {
    uint8_t *pixels;
    stable_slot_state_t state;
    vision_upload_frame_t upload;
};

static struct vision_stable_slot s_slots[3];
static SemaphoreHandle_t s_slot_mutex;
static ppa_client_handle_t s_copy_ppa;
static portMUX_TYPE s_callback_lock = portMUX_INITIALIZER_UNLOCKED;
static vision_upload_submit_cb_t s_submit_cb;
static void *s_submit_ctx;
```

`vision_stable_frame_init()` 创建 mutex、注册独立 SRM client，并为每槽调用：

```c
heap_caps_aligned_alloc(64, VISION_UPLOAD_RGB_BYTES,
                        MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
```

任一分配或 PPA 注册失败时，按逆序释放已分配槽、删除 mutex、注销已注册 PPA client，并返回真实 `esp_err_t`（分配失败为 `ESP_ERR_NO_MEM`，PPA 注册失败透传驱动错误）；`vision_start()` 透传该错误，不启动半初始化任务。

- [ ] **Step 4: 实现 PPA 1:1 复制**

`vision_stable_frame_copy_from_ref()` 校验源尺寸、长度和槽状态，并执行：

```c
ppa_srm_oper_config_t cfg = {
    .in = {
        .buffer = (void *)ref->frame.buf,
        .pic_w = VISION_UPLOAD_WIDTH,
        .pic_h = VISION_UPLOAD_HEIGHT,
        .block_w = VISION_UPLOAD_WIDTH,
        .block_h = VISION_UPLOAD_HEIGHT,
        .srm_cm = PPA_SRM_COLOR_MODE_RGB888,
    },
    .out = {
        .buffer = slot->pixels,
        .buffer_size = VISION_UPLOAD_RGB_BYTES,
        .pic_w = VISION_UPLOAD_WIDTH,
        .pic_h = VISION_UPLOAD_HEIGHT,
        .srm_cm = PPA_SRM_COLOR_MODE_RGB888,
    },
    .rotation_angle = PPA_SRM_ROTATION_ANGLE_0,
    .scale_x = 1.0f,
    .scale_y = 1.0f,
    .mode = PPA_TRANS_MODE_BLOCKING,
};
```

成功后把 `frame_id`、采集时间戳和尺寸写入 `slot->upload`。不得增加整帧 CPU memcpy 回退。

- [ ] **Step 5: 实现提交和释放**

`vision_stable_frame_submit()` clip 最多 8 个原图框到 `1024×600`，丢弃 clip 后不满足 `x1<=x2 && y1<=y2` 的框，将 score 转为 `0..1000`，把状态设为 `ENCODE_PENDING`，快照读取回调指针后在锁外调用。

- 回调不存在或返回 false：槽立即恢复 `FREE`，函数返回 false。
- 回调返回 true：保持 `ENCODE_PENDING`，函数返回 true。
- `vision_stable_frame_discard()` 只允许 `COPYING/INFERENCING → FREE`，成功返回 true；不能释放已转交的槽。
- `vision_upload_frame_begin_encoding()` 只允许 `ENCODE_PENDING → ENCODING`。
- `vision_upload_frame_release()` 只允许 `ENCODE_PENDING/ENCODING → FREE`，成功返回 true；非法状态或非法 token 返回 false。

公开 begin/release 先验证 `slot_token` 落在固定数组元素边界且 `&slot->upload == frame`，非法 token 只记录错误，不解引用任意地址。槽状态和 `upload` 元数据都只在 `s_slot_mutex` 内读写。

- [ ] **Step 6: 初始化模块并保留旧 snapshot 作为迁移桥接**

在 `vision_start()` 注册显示 PPA 后调用 `ESP_RETURN_ON_ERROR(vision_stable_frame_init(), TAG, "stable frame init failed")`。此任务暂时保留 `s_snapshot_ppa`、`s_boxed_buf`、`s_boxed_ready`、`s_boxed_mutex` 及旧接口，使 Task 3 完成后仍可构建；它们在 Task 5 新消费者接通后一次性删除。

将 `framework/vision_stable_frame.c` 加入 `components/vision/CMakeLists.txt`。

- [ ] **Step 7: 构建验证**

Run（timeout 600000）：

```bash
./agentic/idf_build.sh
```

Expected: 构建成功；迁移期暂时同时存在显示、旧 snapshot 和 stable-frame 三个 PPA client，Task 5 后旧 snapshot client 被删除。

---

### Task 4: 将检测任务迁移到稳定帧

**Files:**
- Modify: `components/vision/framework/vision_detect.c:64-258`
- Use: `components/vision/framework/vision_internal.h`
- Use: `components/vision/framework/vision_upload.h`

- [ ] **Step 1: 在每轮推理前取得稳定槽和短期帧引用**

把检测循环开头改为以下顺序：

```c
vision_stable_slot_t *slot = vision_stable_frame_acquire();
if (!slot) continue;

vision_frame_ref_t ref;
if (!vision_frame_acquire_latest(&ref)) {
    vision_stable_frame_discard(slot);
    continue;
}

esp_err_t copy_ret = vision_stable_frame_copy_from_ref(slot, &ref);
int64_t capture_timestamp_us = ref.frame.timestamp;
vision_frame_release(&ref);
if (copy_ret != ESP_OK) {
    vision_stable_frame_discard(slot);
    continue;
}

if (!vision_stable_frame_set_inferencing(slot)) {
    vision_stable_frame_discard(slot);
    continue;
}
uint8_t *infer_buf = vision_stable_frame_pixels(slot);
```

PPA 调用完成后立即 release V4L2 引用；推理、ROI 校准和上升沿上传不再读取 `ref.frame.buf`。

- [ ] **Step 2: 所有推理输入切换到稳定副本**

以下调用改用 `infer_buf`：

```c
roi_tuning_calibrate_from_rgb888(infer_buf, VISION_UPLOAD_WIDTH,
                                 VISION_UPLOAD_HEIGHT,
                                 VISION_UPLOAD_WIDTH * 3, &cal);
vision_model_run(infer_buf, VISION_UPLOAD_WIDTH, VISION_UPLOAD_HEIGHT,
                 dets, VISION_MAX_BOXES);
```

诊断 frame dump 也从稳定副本读取，避免它继续依赖 V4L2 裸指针。诊断 dump 可保留 CPU memcpy，因为它是用户手动触发的诊断路径，不是每帧固定复制路径。

- [ ] **Step 3: 保持本地 LCD 坐标映射和结果队列不变**

继续把原图 `dets[]` 映射到 preview 坐标生成 `vision_det_frame_t result`。`result.timestamp = capture_timestamp_us`，该局部值在 release V4L2 引用前从 `ref.frame.timestamp` 保存；排序提交、UI 文本和 miss 保持逻辑不变。

- [ ] **Step 4: 上升沿提交全部原图框**

将旧调用：

```c
vision_boxed_snapshot_capture(fb.buf, fb.width, fb.height, dets, n, cls, conf);
```

替换为：

```c
int primary_category = result.items[best_logo].category;
float primary_score = result.items[best_logo].score;
uint16_t primary_confidence = (uint16_t)(primary_score * 1000.0f + 0.5f);
int infer_ms = result.ev.infer_time_ms;
uint16_t infer_time_ms = (uint16_t)(infer_ms < 0 ? 0 :
                                    infer_ms > UINT16_MAX ? UINT16_MAX : infer_ms);
bool upload_accepted = vision_stable_frame_submit(
    slot, dets, n, (uint16_t)primary_category,
    primary_confidence, infer_time_ms);
SEGGER_RTT_printf(0, "[vision_det] upload frame accepted=%d boxes=%d\n",
                  upload_accepted ? 1 : 0, n);
slot = NULL;
```

`vision_stable_frame_submit()` 无论接受与否都处理槽的最终状态，因此调用后将本地指针置 NULL。同一包裹持续命中、未完整命中、检测关闭和普通 miss 分支必须在循环末尾调用 `vision_stable_frame_discard(slot)`。

- [ ] **Step 5: 保留旧快照消费者直到 Task 5 接通新链路**

Task 4 只停止检测侧调用 `vision_boxed_snapshot_capture()`，暂不删除 `vision_boxed_snapshot_take()`、旧 snapshot 资源和声明；Ethernet 仍可链接，但不会再收到新旧快照。旧资源在 Task 5 新回调、编码队列和 producer 全部接通后删除。

- [ ] **Step 6: 构建验证迁移中间态**

Run（timeout 600000）：

```bash
./agentic/idf_build.sh
```

Expected: 完整构建成功；检测已只在稳定槽上运行，旧 Ethernet 消费接口仍可链接。

---

### Task 5: Ethernet 非阻塞接管稳定帧并编码 1024×600 JPEG

**Files:**
- Modify: `components/Ethernet_app/ethernet_app.c:37-139,247-295,368-439,743-812,876-916,942-1041`
- Modify: `components/vision/framework/vision_app.c:96-353,575-627`
- Modify: `components/vision/framework/vision_internal.h:88-94`
- Modify: `components/vision/framework/vision.h:43-49`

- [ ] **Step 1: 更新图像资源常量和槽结构**

设置：

```c
#define SNAPSHOT_WIDTH       VISION_UPLOAD_WIDTH
#define SNAPSHOT_HEIGHT      VISION_UPLOAD_HEIGHT
#define JPEG_OUTBUF_BYTES    (1024 * 1024)
#define JPEG_QUALITY         85
#define IMAGE_QUEUE_DEPTH    2
```

删除 `s_snapshot_rgb`。扩展 `image_slot_t`：

```c
typedef struct {
    uint8_t *jpeg;
    size_t jpeg_len;
    int64_t created_ms;
    int encode_ms;
    esp_host_image_meta_v2_t meta;
    esp_host_image_box_v2_t boxes[ESP_HOST_IMAGE_MAX_BOXES];
    bool ready;
    bool sending;
} image_slot_t;
```

- [ ] **Step 2: 增加稳定帧指针队列和提交回调**

```c
static QueueHandle_t s_encode_queue;
static SemaphoreHandle_t s_submit_gate;

static bool enqueue_vision_upload(const vision_upload_frame_t *frame, void *ctx)
{
    (void)ctx;
    if (!s_submit_gate || xSemaphoreTake(s_submit_gate, 0) != pdTRUE) return false;
    EventBits_t bits = s_eth_events ? xEventGroupGetBits(s_eth_events) : 0;
    bool accepted = atomic_load(&s_report_image_en) && s_encode_queue &&
                    (bits & TCP_IMAGE_CONNECTED_BIT) != 0 &&
                    xQueueSend(s_encode_queue, &frame, 0) == pdTRUE;
    xSemaphoreGive(s_submit_gate);
    return accepted;
}
```

队列深度为 `IMAGE_QUEUE_DEPTH`，元素类型为 `const vision_upload_frame_t *`，只保存稳定帧指针，不复制 RGB。`s_report_image_en` 使用 C11 `atomic_bool`，回调与设置线程分别用 `atomic_load/atomic_store`，不能用普通 volatile bool 跨核同步。`s_submit_gate` 只以 0 tick 获取，视觉回调竞争失败即拒绝本帧，绝不阻塞推理。

- [ ] **Step 3: 初始化顺序保证回调只在队列就绪后注册**

把 `start_tcp_tasks()` 改为返回 `esp_err_t`。先创建 `s_image_lock`、`s_submit_gate`、`s_encode_queue` 和三个 TCP task；只有 image producer 与 image sender 两个任务都创建成功后才调用：

```c
vision_upload_set_submit_callback(enqueue_vision_upload, NULL);
return ESP_OK;
```

任一队列/任务创建失败时不注册回调并返回真实错误；`ethernet_app_start()` 使用 `ESP_RETURN_ON_ERROR(start_tcp_tasks(), TAG, "start TCP tasks failed")`。此时 vision 上升沿直接释放稳定槽，不会把帧交给无人消费的队列。

- [ ] **Step 4: 重写 JPEG 生产函数**

签名改为：

```c
static esp_err_t produce_jpeg_snapshot(image_slot_t *slot,
                                       const vision_upload_frame_t *frame)
```

流程：

1. `vision_upload_frame_begin_encoding(frame)`，失败则返回 `ESP_ERR_INVALID_STATE`；失败表示所有权状态异常，记录错误但不得再次 release。
2. 直接把 `frame->rgb888` 传给 `jpeg_enc_process()`，不复制 RGB。
3. 编码器配置为 `1024×600 RGB888`、4:4:4、quality 85。
4. 校验 `encoded > 0 && encoded <= JPEG_OUTBUF_BYTES`。
5. 填充 `slot->meta` 和 `slot->boxes[]`，执行坐标和 box_count 二次防御性检查。
6. begin 成功后的所有返回路径都调用一次 `vision_upload_frame_release(frame)`，并检查其 bool 返回值。

使用单一 cleanup 出口：begin 失败直接返回且不 release；begin 成功后，编码、长度校验和元数据复制任一步失败都设置 `ret` 后跳到 `cleanup`；只有全部成功才令 `ret = ESP_OK`。`cleanup` 必须且只能调用一次 `vision_upload_frame_release(frame)`；release 返回 false 时覆盖返回值为 `ESP_ERR_INVALID_STATE`。

- [ ] **Step 5: 改写 image_producer_task**

生产任务阻塞等待 `s_encode_queue`。每取得一个已接管 frame 后先调用 `ensure_image_resources()`；失败时在锁内增加 `encode_fail`、调用一次 `vision_upload_frame_release(frame)` 并继续，绝不能让已接管槽滞留。资源成功后再非阻塞寻找 JPEG 空槽：

```c
const vision_upload_frame_t *frame = NULL;
if (xQueueReceive(s_encode_queue, &frame, portMAX_DELAY) != pdTRUE) continue;
EventBits_t bits = xEventGroupGetBits(s_eth_events);
if (!atomic_load(&s_report_image_en) || (bits & TCP_IMAGE_CONNECTED_BIT) == 0) {
    vision_upload_frame_release(frame);
    continue;
}

image_slot_t *slot = NULL;
if (xSemaphoreTake(s_image_lock, portMAX_DELAY) == pdTRUE) {
    queue_drop_stale_locked(monotonic_ms());
    slot = queue_find_free_locked();
    xSemaphoreGive(s_image_lock);
}
if (!slot) {
    if (xSemaphoreTake(s_image_lock, portMAX_DELAY) == pdTRUE) {
        s_image_stats.dropped_backpressure++;
        xSemaphoreGive(s_image_lock);
    }
    vision_upload_frame_release(frame);
    continue;
}
esp_err_t ret = produce_jpeg_snapshot(slot, frame);
bits = xEventGroupGetBits(s_eth_events);
bool publish = ret == ESP_OK && atomic_load(&s_report_image_en) &&
               (bits & TCP_IMAGE_CONNECTED_BIT) != 0;
if (xSemaphoreTake(s_image_lock, portMAX_DELAY) == pdTRUE) {
    slot->ready = publish;
    slot->sending = false;
    if (publish) {
        s_image_stats.encoded++;
        s_image_stats.last_encode_ms = slot->encode_ms;
        s_image_stats.last_jpeg_bytes = slot->jpeg_len;
    } else {
        slot->jpeg_len = 0;
        if (ret != ESP_OK) s_image_stats.encode_fail++;
        else s_image_stats.dropped_backpressure++;
    }
    xSemaphoreGive(s_image_lock);
}
```

不得因为 JPEG 槽满等待 sender。

- [ ] **Step 6: 断连和关闭上报时排空稳定帧队列**

新增：

```c
static void drain_encode_queue(void)
{
    const vision_upload_frame_t *frame;
    while (s_encode_queue && xQueueReceive(s_encode_queue, &frame, 0) == pdTRUE) {
        vision_upload_frame_release(frame);
    }
}
```

断连/关闭路径先获取 `s_submit_gate`，在 gate 内清除连接位或执行 `atomic_store(false)`，随后调用 `drain_encode_queue()`，最后释放 gate。调用位置：

- `ETHERNET_EVENT_DISCONNECTED`；
- image sender 连接断开后；
- `ethernet_app_set_report_image_enabled(false)`。

这保证回调不可能在状态关闭与 drain 之间或 drain 之后重新入队；断连处理不在视觉任务上下文，可阻塞获取 gate。队列排空与 producer 仍可能并发，因此 producer 每次 `xQueueReceive()` 后按 Step 5 再检查一次原子开关和连接位；已出队但尚未开始编码的帧也会被释放。编码已经开始时不强行取消，编码结束后若连接位或开关已关闭则只清空 JPEG 槽、不置 `ready`。

另新增 `queue_clear_ready_locked()`，只清除 `ready` JPEG 槽，绝不改动 `sending` 槽；关闭上报时在 `s_image_lock` 内调用它，确保重新开启后不补发关闭前旧图。sender 从 ready 槽转为 sending 后、真正发送前再次检查原子开关和连接位，若已关闭则把当前槽恢复空闲而不写 socket。

- [ ] **Step 7: 删除旧快照资源和 API**

新 producer 已不再调用旧 take 后，删除：

- `vision_boxed_snapshot_capture()`；
- `vision_boxed_snapshot_take()`；
- `BOXED_SNAPSHOT_*`；
- `s_snapshot_ppa`、`s_boxed_buf`、旧 snapshot 信号量/互斥量及初始化；
- `vision.h`、`vision_internal.h` 中对应声明；
- Ethernet 的 `s_snapshot_rgb` 与 `SNAPSHOT_RGB_BYTES`。

保留 `vision_draw_boxes_rgb888()`，本地 LCD 继续使用。

- [ ] **Step 8: 构建验证旧 API 已完全移除**

Run:

```bash
rg "vision_boxed_snapshot|s_snapshot_rgb|SNAPSHOT_RGB_BYTES" components/vision components/Ethernet_app
```

Expected: 无匹配。

Run（timeout 600000）：

```bash
./agentic/idf_build.sh
```

Expected: 完整构建通过，JPEG encoder 使用 1024×600。

---

### Task 6: 按 v2 原子事务发送图像与框

**Files:**
- Modify: `components/Ethernet_app/ethernet_app.c:179-234,814-874`
- Use: `components/Ethernet_app/include/image_result_protocol.h`

- [ ] **Step 1: 保留 v1 通用发送，不影响控制协议**

现有 `send_packet()` 继续给 metrics、time sync 和 SIM_LINE 使用 `version=1`。不要把全局 `ESP_HOST_VERSION` 改成 2。

- [ ] **Step 2: 新增图像 v2 发送函数**

```c
static int send_image_result_v2(int sock, const image_slot_t *slot)
{
    uint32_t boxes_len = slot->meta.box_count * sizeof(esp_host_image_box_v2_t);
    uint32_t payload_len = sizeof(slot->meta) + boxes_len + (uint32_t)slot->jpeg_len;
    esp_host_packet_header_t header = {
        .magic = ESP_HOST_MAGIC,
        .version = ESP_HOST_IMAGE_VERSION_V2,
        .type = ESP_HOST_TYPE_IMAGE_RESULT,
        .header_size = sizeof(esp_host_packet_header_t),
        .seq = next_tx_seq(),
        .timestamp_ms = unix_time_ms(),
        .payload_len = payload_len,
        .width = ESP_HOST_IMAGE_WIDTH,
        .height = ESP_HOST_IMAGE_HEIGHT,
        .pixel_format = ESP_HOST_PIXEL_JPEG,
    };

    if (send_all_chunked(sock, &header, sizeof(header), 0) != 0) return -1;
    if (send_all_chunked(sock, &slot->meta, sizeof(slot->meta), 0) != 0) return -1;
    if (boxes_len && send_all_chunked(sock, slot->boxes, boxes_len, 0) != 0) return -1;
    return send_all_chunked(sock, slot->jpeg, slot->jpeg_len, TCP_IMAGE_SEND_CHUNK);
}
```

发送前校验：

```c
slot->meta.meta_size == sizeof(esp_host_image_meta_v2_t)
slot->meta.box_size == sizeof(esp_host_image_box_v2_t)
slot->meta.box_count <= ESP_HOST_IMAGE_MAX_BOXES
slot->meta.jpeg_len == slot->jpeg_len
```

校验失败丢弃槽，不向 socket 写部分包。

- [ ] **Step 3: sender 切换到 v2 函数**

替换旧图像调用 `send_packet(sock, ESP_HOST_TYPE_IMAGE, slot->jpeg, (uint32_t)slot->jpeg_len, SNAPSHOT_WIDTH, SNAPSHOT_HEIGHT, ESP_HOST_PIXEL_JPEG, slot->class_id, image_meta, true)`，改为：

```c
int ret = send_image_result_v2(sock, slot);
```

删除迁移期旧常量 `ESP_HOST_TYPE_IMAGE` 以及仅服务旧 header reserved 字段的 `image_meta` 局部变量。日志加入 `frame_id`、`box_count`、JPEG 长度和发送耗时；确认无其他引用后删除迁移期 `ESP_HOST_TYPE_IMAGE` 宏。

- [ ] **Step 4: 生成一条主机端解析测试向量**

使用 Python 构造两框空 JPEG 载荷，确认长度关系：

```bash
python3 -c "import struct; h=struct.pack('<IHHIIQIHHHHI',0x32505345,2,1,40,7,123456,32+2*16+4,1024,600,2,0,0); m=struct.pack('<IQIHHHHHHHH',99,555000,4,2,1,875,42,1024,600,32,16); b=struct.pack('<BBHHHHHHH',0,0,920,10,20,900,500,0,0)*2; p=h+m+b+b'JPEG'; assert len(h)==40 and len(m)==32 and len(b)==32 and len(h+m+b+b'JPEG')==108; print('v2 vector ok')"
```

Expected:

```text
v2 vector ok
```

该 format 字符串和字段顺序是上位机实现的权威最小解析向量。

- [ ] **Step 5: 完整构建**

Run（timeout 600000）：

```bash
./agentic/idf_build.sh
```

Expected: `Project build complete`，无新增 warning。

---

### Task 7: 更新可观测性并验证资源不变量

**Files:**
- Modify: `components/Ethernet_app/ethernet_app.c:110-126,309-366`
- Modify: `components/vision/framework/vision_stable_frame.c`
- Modify: `components/vision/framework/vision_app.c`

- [ ] **Step 1: 增加最小必要计数器**

vision 侧记录：

```text
frame_acquire
frame_release
frame_deferred_return
ppa_copy_ok
ppa_copy_fail
rgb_slot_drop
upload_rejected
```

Ethernet 侧复用并补充：

```text
image_encoded
image_sent
image_drop_backpressure
image_drop_stale
image_encode_fail
image_no_connection
```

vision 计数器使用 `atomic_uint_least32_t`，避免 frame ring mutex 之外的数据竞争。Ethernet 中 producer/sender 已在 `s_image_lock` 内更新的字段保持现状；提交回调里的 `image_no_connection`、队列满拒绝计数使用独立原子计数器，回调内不得获取 `s_image_lock` 或等待任何资源。metrics 快照用 `atomic_load` 合并这些原子计数。

不增加逐帧高频普通日志；仅扩展现有每帧 RTT 检测日志，加入 `frame_id`、PPA copy 耗时和 `upload_accepted`。

- [ ] **Step 2: metrics JSON 暴露上传关键状态**

在现有 metrics JSON 中保留原字段，并增加：

```json
{
  "image_frame_id": 0,
  "image_box_count": 0,
  "image_jpeg_bytes": 0,
  "image_encode_ms": 0,
  "image_send_ms": 0
}
```

在 `image_stats_t` 增加 `last_frame_id` 和 `last_box_count`；成功编码发布 ready 时与 `last_jpeg_bytes`、`last_encode_ms` 一起复制，成功发送时更新 `last_send_ms`。metrics 字段从 `snapshot_image_stats()` 的副本读取，初始化或尚无成功图像时为 0，不在锁外读取可复用 slot。`snprintf()` 后继续检查 `len > 0 && len < sizeof(json)`；本地 JSON 数组直接从 768 增至 1024 字节，不动态分配。

- [ ] **Step 3: 增加状态转换断言式校验**

stable-frame 状态转换函数对非法转换返回 false 并记录一次错误：

```text
FREE→COPYING
COPYING→INFERENCING
INFERENCING→FREE/ENCODE_PENDING
ENCODE_PENDING→ENCODING/FREE
ENCODING→FREE
```

不得通过强制写 `FREE` 掩盖非法重复 release。

- [ ] **Step 4: 完整构建和 size 检查**

Run（timeout 600000）：

```bash
./agentic/idf_build.sh
```

Run（timeout 600000）：

```bash
./agentic/idf_build.sh size
```

Expected: 构建成功；内部 SRAM 未因三个 RGB 槽增长，RGB/JPEG 大缓冲均在 PSRAM 运行时分配。

---

### Task 8: 板端基本联调

**Files:**
- Verify only; no planned source changes unless a verified defect is found.

- [ ] **Step 1: 检查目标和 OpenOCD**

Run:

```bash
python3 agentic/esp_target.py info
python3 agentic/esp_target.py health
```

Expected: ESP32-P4 配置正确，OpenOCD 响应正常。若连接失败，运行 `./agentic/esp-session-start.sh` 后重试 health。

- [ ] **Step 2: 烧录应用并运行**

Run:

```bash
python3 agentic/esp_target.py flash-and-run build/ --app-only
```

Expected: 烧录成功并由工具恢复 OpenOCD；不手动调用 `reset run`。

- [ ] **Step 3: 重启 RTT 读取器**

Run as background task:

```bash
python3 agentic/rtt_reader.py --elf build/ESP32P4_Detection.elf --output agentic/.esp-agent/rtt.log --kill-existing
```

如果实际 ELF 名不同，以 `build/` 中项目 ELF 为准。

- [ ] **Step 4: 验证启动资源**

检查 RTT：

```text
三个 stable RGB 槽分配成功
PPA copy client 注册成功
JPEG 两个 1 MiB 槽分配成功
无 Guru Meditation
```

若 PSRAM 分配失败，保持任务未启动并报告真实剩余/最大 PSRAM 块，不回退到 CPU 整帧复制。

- [ ] **Step 5: 验证静止包裹单次上升沿**

前置条件：提供已同步升级的上位机 v2 接收器，或至少提供能完整接收并校验 Task 6 测试向量的临时监听脚本；当前固件仓库不创建该脚本。若该前置条件尚未满足，本步骤保持未完成并明确报告，不能仅凭固件发送日志声称同帧 UI 验证通过。

上位机图像端口监听 v2：

1. 放入一个静止包裹。
2. 确认只收到一个 image result v2 事务。
3. 解码 JPEG 为 `1024×600`。
4. 校验 `box_count` 与 RTT 同帧日志一致。
5. 用同事务 boxes 画框，确认面单和 Logo 框位置正确。
6. 包裹持续停留时不重复发送。

- [ ] **Step 6: 验证重新武装上升沿**

移走包裹并等待现有 miss 阈值生效，再放入下一包裹。Expected: 收到新的、更大 `frame_id` 的单个 v2 事务。

- [ ] **Step 7: 验证断连和背压不阻塞**

1. 停止上位机 image socket。
2. 继续放入包裹。
3. 确认视觉 RTT 帧和本地 LCD 继续更新。
4. 重启 image socket。
5. 确认只发送后续新上升沿，不补发断连期间旧图。
6. 暂停上位机读取直到 JPEG 队列满，确认 `image_drop_backpressure` 增长且推理任务不等待。

- [ ] **Step 8: 最终验证和 diff 审查**

Run（timeout 600000）：

```bash
./agentic/idf_build.sh
```

Run:

```bash
git diff --check
git status --short
```

Expected: 构建成功、`git diff --check` 无输出；只报告本任务实际修改，不提交、不覆盖现有用户改动。

---

## 上位机后续计划入口

提供上位机仓库后，单独计划以下工作：

1. TCP 字节流按 40 字节公共头定界并校验 `version=2`。
2. 按 32 字节 metadata、`box_count×16` 字节框和 `jpeg_len` 读取完整事务。
3. 构造单个 `ImageResult(frame_id, image, boxes, classification)`。
4. JPEG 解码完成后一次性提交 UI，不把图像和框拆成两个异步事件。
5. 按实际 letterbox 图像区域缩放坐标并叠加偏移。
6. 使用 Task 6 的 Python vector 验证字段顺序和小端解析。

上位机代码未提供前，不在本固件仓库创建猜测性的接收程序或 UI 文件。
