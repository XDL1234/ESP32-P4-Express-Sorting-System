# ISP 设置控制设计

## 目标

在现有设置页面接通摄像头 ISP 控制：

- 对比度、饱和度、色相三个滑块显示并更新真实值；
- 对比度、饱和度支持相互独立的 Auto/Manual 模式；
- 当前曝光、当前增益、当前白平衡以 2 Hz 刷新；
- 保留 SC2336 的自动曝光、自动增益和自动白平衡；
- 本阶段不保存设置到 NVS，重启恢复自动/默认状态。

本次不新增或调整 AnyUI 布局，不实现摄像头亮度控制，不开放曝光、增益或白平衡手动设置。

## 既有条件

现有设置页已经生成以下控件：

- `scr_dashboard_slider_contrast`
- `scr_dashboard_label_contrast_value`
- `scr_dashboard_btn_contrast_auto`
- `scr_dashboard_slider_saturation`
- `scr_dashboard_label_saturation_value`
- `scr_dashboard_btn_saturation_auto`
- `scr_dashboard_slider_hue`
- `scr_dashboard_label_hue_value`
- `scr_dashboard_label_exposure_value`
- `scr_dashboard_label_gain_value`
- `scr_dashboard_label_wb_value`

摄像头链路为 SC2336 RAW8 → ESP32-P4 ISP/IPA → RGB888。对比度由 AEN、饱和度由 ACC 自动更新；直接写 V4L2 会被后续帧覆盖。因此保留自动管线，并在 IPA 最后增加按项覆盖节点。

## 架构

### UI SDK

`components/UI/sdk/ui.c` 和 `ui.h` 负责：

- 初始化三个滑块的运行时范围、步长和值；
- 更新三个滑块右侧数字标签；
- 绑定两个 Auto 按钮和三个滑块事件；
- Auto 状态下禁用对应滑块；
- 点击 Auto 按钮切换 Auto/Manual；
- 以 LVGL timer 每 500 ms 读取一次 BSP 快照并刷新六项显示；
- 通过 `ui_dashboard_handlers_t` 调用 main 注入的业务函数，不直接包含 BSP 头文件。

UI 代码不执行 `open()`、`ioctl()`，不访问 IPA 对象，也不写 NVS。

### Main 接线

`main/system_init.c` 在现有 `ui_bind_dashboard()` handler 结构中注入摄像头 ISP 的能力查询、模式切换、参数设置和状态读取函数。

摄像头必须先由 `cam_sensor_init()` 初始化，之后再创建和绑定 UI，因此首次绑定时已经可以读取驱动能力与当前状态。

### Camera BSP

摄像头配置和设备访问集中在：

- `components/bsp/bsp_cam_sensor.c`
- `components/bsp/include/bsp_cam_sensor.h`

BSP 负责：

- 保留现有 `/dev/video0` 采集 fd；
- 额外持有 `/dev/video0` Sensor 控制 fd 和 `/dev/video20` ISP 控制 fd；
- 使用 `VIDIOC_QUERY_EXT_CTRL` 查询对比度、饱和度和色相的实际范围、步长与默认值；
- 使用工作任务串行执行直接 V4L2 控制和状态采样；
- 维护线程安全的能力、目标值、已应用值、Auto/Manual 模式及只读状态快照；
- 对 UI 暴露非阻塞 setter 和快照 getter。

不复用正在取帧的采集 fd执行控制操作，不允许 LVGL 线程直接操作 fd。

### Customized IPA

项目使用 SC2336 ECO4 自定义 IPA JSON，完整复制当前官方配置，在最后追加 `esp_ipa_ui_override`。不得修改 `managed_components`。

覆盖节点在 `bsp_cam_sensor.c` 内实现并强制链接：

- 每帧读取一次受短临界区保护的纯数据快照；
- Auto 时缓存上游 AEN/ACC 最近产生的对比度和饱和度；
- Manual 时设置对应 metadata 值和 flag；
- Manual → Auto 时恢复最近自动值一次，之后交回 AEN/ACC；
- 未收到上游自动值前使用当前 ECO4 基线 Contrast=132、Saturation=136；
- 不调用 LVGL、不执行 fd 操作、不分配内存、不阻塞。

## 交互行为

### 对比度和饱和度

- 开机默认均为 Auto；
- Auto 按钮以选中/激活样式表示自动模式；
- Auto 时对应滑块禁用，并显示当前自动算法实际值；
- 点击 Auto 按钮退出 Auto 时，当前自动值成为 Manual 初值，滑块启用；
- Manual 时拖动滑块在下一帧边界应用；
- 再次点击 Auto 按钮时滑块禁用，控制权交回自动算法；
- 两项模式完全独立。

### 色相

- 不设 Auto 模式；
- 范围、步长和初始值来自运行时查询；
- 拖动时立即更新标签和 BSP 目标值；
- BSP 工作任务只保留并应用最新目标，避免拖动产生 ioctl 堆积；
- 用户松手时保证提交最终值。

### 状态方块

- 曝光显示毫秒，例如 `12.3 ms`；Sensor 的 V4L2 曝光单位为 100 µs；
- 增益通过 `VIDIOC_G_EXT_CTRLS` 取得 integer-menu 索引，再用 `VIDIOC_QUERYMENU` 映射为真实增益，显示例如 `4.00x`；
- 白平衡读取 ISP 红、蓝增益，并按驱动分母换算，显示例如 `R 1.25 / B 1.08`；
- 未取得第一份有效数据或读取失败且没有历史值时显示 `--`；
- 后台状态采样频率为 2 Hz。

## API 设计

BSP 对外提供以下类别接口，具体命名在实施时遵循现有 `cam_sensor_*` 风格：

- ISP 控件能力结构：minimum、maximum、step、default、supported；
- ISP 状态快照：模式、目标值、已应用值、曝光、增益、红/蓝增益及有效标志；
- 获取能力与快照；
- 设置色相目标；
- 设置对比度 Auto/Manual 及 Manual 值；
- 设置饱和度 Auto/Manual 及 Manual 值。

所有 UI 可调用 setter 均不得等待 ioctl 完成。BSP 对输入按运行时范围限制并按 step 对齐。

## 并发与数据一致性

- BSP 工作任务独占控制 fd；
- UI 与工作任务共享状态通过 mutex 或短临界区复制完整快照；
- IPA 节点只访问独立的固定大小 override 快照，使用 `portMUX_TYPE` 保护；
- 工作任务不得调用 LVGL；
- LVGL timer 在 LVGL 线程刷新控件；
- UI 只显示 BSP 已确认值或带有效标志的实时自动值，不把排队中的目标冒充已应用值。

## 错误处理

- `/dev/video20` 打开失败或控件查询失败时，将对应能力标记为 unsupported，控件保持禁用，标签显示 `--`；
- V4L2 写入失败时保留上次已应用值并记录一次带控件名和 errno 的错误；
- 单次状态读取失败保留上次有效快照，避免 UI 闪回 `--`；
- gain menu 映射失败时仅将增益标记无效，不影响其他状态；
- 摄像头反初始化时停止控制任务、关闭额外 fd，再执行现有停流和 `esp_video_deinit()`。

## 构建配置

- 从当前官方 `sc2336_default_p4_eco4.json` 派生项目自有完整 JSON；
- 通过 `CONFIG_CAMERA_SC2336_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE` 和路径配置选择自定义文件；
- 将 `esp_ipa_ui_override` 放在 JSON 最后；
- BSP 组件链接 `esp_ipa`、`esp_video`，并用 `-u __esp_ipa_detect_fn_esp_ipa_ui_override` 防止注册符号被裁剪；
- UI 继续通过 handler 注入解耦 BSP，不给 UI 组件新增 BSP 依赖。

## 验证

### 构建期

- 完整构建成功且无新增警告；
- 生成的 `esp_video_ipa_config.c` 保留六个官方节点，并以 `esp_ipa_ui_override` 结尾；
- 链接产物包含 override 注册符号。

### 设备运行

- 启动后三个滑块范围与驱动查询一致；
- 对比度和饱和度默认 Auto 且滑块禁用；
- 点击 Auto 可独立进入 Manual，滑块从当前自动值开始；
- Manual 值在环境明暗变化后不会被 AEN/ACC 覆盖；
- 切回 Auto 后数值继续随自动算法更新；
- 色相最小、中间、最大值均能稳定应用；
- 快速拖动色相时 UI 不阻塞，最终值正确；
- 曝光、增益、白平衡约每 500 ms 更新且单位正确；
- 重启后对比度/饱和度回到 Auto，色相回到驱动默认值；
- 预览与检测链路持续运行，无持续闪烁、参数争用或明显帧率下降。

### 回归

在标准光、暗光和不同色温环境下确认 AE/AWB 仍能收敛，并对典型目标比较修改前后的检测置信度、误检和帧率。极端设置若明显破坏模型输入，应后续基于测试结果收窄 UI 范围，而不是在本次实现中主观限制驱动范围。
