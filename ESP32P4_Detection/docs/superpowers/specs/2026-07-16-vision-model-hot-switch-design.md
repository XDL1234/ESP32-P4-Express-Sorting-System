# 视觉模型热切换设计

## 目标与范围

在不停止采集和预览的情况下，支持分别切换面单检测模型与 Logo 检测模型。模型由固件内注册表提供稳定 ID，切换成功后保存到 NVS，设备下次启动自动恢复上一次有效选择。

本阶段只实现 vision 软件接口、后台切换、状态查询、NVS 持久化和日志，不创建或修改 UI 控件。后续 UI 通过 `ui_dashboard_handlers_t` 注入异步请求接口，并通过视觉模型状态事件刷新界面。

## 模型注册表

注册表作为 `components/vision/detector/vision_model.cpp` 的私有静态数据，不新增配置模块。面单与 Logo 使用独立注册表，禁止跨阶段选择。

每个条目包含：

- 稳定模型 ID
- 所属阶段
- 显示名称
- SPIFFS ASCII 文件名
- 该模型的 NMS 默认值

头文件只暴露模型 ID、只读描述、注册表查询接口和切换接口，不暴露内部数组或可写文件名。

## 对外接口

软件层提供以下能力：

```c
esp_err_t vision_model_request_switch(
    vision_stage_t stage,
    vision_model_id_t model_id);

esp_err_t vision_model_get_switch_status(
    vision_model_switch_status_t *out_status);
vision_model_id_t vision_model_get_active_id(
    vision_stage_t stage);

const vision_model_entry_t *vision_model_registry_get(
    vision_stage_t stage,
    size_t *count);
```

`vision_model_request_switch()` 只完成参数校验和请求投递，不执行模型加载，因此可由 LVGL 事件 handler 调用。返回 `ESP_OK` 表示请求已接受，不表示切换已经成功。

长度为 1 的请求队列只允许一个待处理请求。已有请求处于 `QUEUED` 或 `SWITCHING` 时拒绝新请求并返回 `ESP_ERR_INVALID_STATE`，不覆盖旧请求。

请求当前已激活模型 ID 时直接视为成功，不重复释放和加载模型。

## 并发与任务归属

模型加载、释放和活动句柄替换只允许由视觉推理任务执行。推理任务每完成一整帧两级级联后检查切换队列，因此不会在面单模型完成后、Logo 模型运行前替换任一模型。

`vision_model_run()` 的模型互斥范围覆盖完整两级推理。阈值 setter 使用同一模型互斥锁更新后处理器，保证阈值修改与推理、切换互斥。

切换期间：

- 采集任务继续运行；
- 显示和预览任务继续运行；
- 推理任务进入 `SWITCHING`，暂不处理新帧；
- 切换完成后推理任务自然消费最新帧，无需重启视觉链路的其他任务。

## 低内存切换流程

面单与 Logo 独立切换，未选择阶段的模型句柄保持不变。

目标阶段按以下顺序切换：

1. 保存旧模型 ID。
2. 释放目标阶段旧模型。
3. 使用注册表条目的文件名、当前 score threshold 和该条目的 NMS 默认值加载新模型。
4. 新模型成功时先提交 NVS；提交成功后再发布活动句柄和 ID。
5. 新模型失败时重新加载旧模型，活动 ID 与 NVS 均保持不变。
6. 如果旧模型也无法恢复，目标阶段保持不可用；预览继续，后续允许再次提交有效切换请求。

该流程不同时持有新旧模型，降低 PSRAM 峰值，代价是切换期间存在短暂推理空窗。

## 模型有效性

`PicoDetect` 必须提供显式有效性判断。模型只有在以下条件全部满足时才视为加载成功：

- 模型对象创建成功；
- 输入张量数量符合要求；
- 图像前处理器创建成功；
- 检测后处理器创建成功。

当前构造函数在输入数量异常时提前返回但外层仍可能得到非空句柄，热切换实现必须消除该误判。无效模型不得成为活动模型，也不得写入 NVS。

## 状态模型

切换状态包括：

```text
IDLE
QUEUED
SWITCHING
SUCCEEDED
FAILED_RESTORED
FAILED_UNAVAILABLE
```

- `SUCCEEDED`：目标模型已经激活并持久化。
- `FAILED_RESTORED`：目标模型加载失败，但旧模型已恢复。
- `FAILED_UNAVAILABLE`：目标模型和旧模型均无法加载，该阶段不可推理。

状态查询同时返回请求阶段、请求 ID、当前活动 ID和最近一次错误码所需的信息，供未来 UI 显示结果。状态读写必须跨任务安全。

## NVS 持久化

使用固定 NVS 命名空间 `vision_model`，分别保存：

- `waybill_id`
- `logo_id`

启动时先挂载模型 SPIFFS，再读取两个 ID并在对应注册表中校验：

- 键不存在时使用该阶段默认项；
- ID 不在对应注册表时使用默认项；
- 已选模型文件无法加载时尝试默认项；
- 默认项加载成功后修正并提交 NVS；
- 任一阶段最终无可用模型时，视觉启动返回失败，保持当前启动语义。

运行时仅在新模型成功加载后更新并提交目标阶段 ID。加载失败及旧模型恢复均不修改 NVS。

## SDK 后续接入

现有 SDK 的交互路径是 LVGL 回调调用 `ui_dashboard_handlers_t` 中由 main 注入的业务 handler。未来增加模型控件时：

```text
LVGL 控件事件
→ 注入的 model_switch handler
→ vision_model_request_switch(stage, model_id)
→ 推理任务执行切换
→ 模型状态事件
→ UI 更新选择值和结果提示
```

模型加载不得直接发生在 LVGL handler。状态事件后续可扩展 `EVT_VISION` 或增加独立视觉模型事件；本阶段没有实际模型控件，不修改 UI SDK 事件表。

## 错误处理

- 阶段无效、ID 不属于该阶段：同步返回 `ESP_ERR_INVALID_ARG`。
- 队列未初始化或模型系统未启动：返回 `ESP_ERR_INVALID_STATE`。
- 已有待处理请求：返回 `ESP_ERR_INVALID_STATE`。
- 请求队列写入失败：返回对应错误，状态不变。
- 新模型加载失败：恢复旧模型并记录 `FAILED_RESTORED`。
- 新旧模型均加载失败：记录 `FAILED_UNAVAILABLE`，目标阶段句柄置空。
- NVS 提交失败：本次切换事务失败，释放新模型并重新加载旧模型，记录 `FAILED_RESTORED`；活动 ID 与持久化 ID均保持旧值。若旧模型也无法恢复，则记录 `FAILED_UNAVAILABLE`。

## 验证

1. 查询两个阶段注册表时只返回对应类型模型。
2. 非法阶段、非法 ID 和跨阶段 ID 被同步拒绝。
3. 请求当前活动 ID 不触发重新加载。
4. 推理过程中提交请求，切换只发生在完整两级推理结束后。
5. 切换期间采集与预览持续运行。
6. 面单模型切换不替换 Logo 句柄，反之亦然。
7. 新模型加载成功后后续推理使用新句柄，活动 ID 和 NVS 同步更新。
8. 新模型加载失败后旧模型恢复，活动 ID 和 NVS 保持不变。
9. 新旧模型均失败时进入 `FAILED_UNAVAILABLE`，不访问空句柄。
10. 重启后恢复两个阶段上一次成功选择。
11. 无效 NVS ID 回退默认模型并修正 NVS。
12. 连续重复提交时，队列忙期间的新请求被拒绝且不覆盖原请求。
13. 模型有效性检查能拒绝输入张量异常或前后处理器未建立的模型。
14. 完成固件构建，并通过 RTT 日志验证请求、切换、恢复和 NVS 提交路径。
