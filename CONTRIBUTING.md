# 贡献指南

感谢你关注本项目。为了让问题容易复现、改动容易验证，请遵循以下约定。

## 提交问题

请提供：

- 使用的开发板、摄像头、显示屏和执行机构版本；
- ESP-IDF、Qt、编译器和操作系统版本；
- 可复现步骤、预期行为和实际行为；
- 必要的串口日志、上位机日志或截图，并先移除 API Key、IP 以外的个人信息。

## 提交代码

1. 一个 Pull Request 只解决一个明确问题。
2. 保持板端模块边界和 Qt 现有 C++/QML 分层，不做无关重构。
3. 修改通信协议时，同时更新板端、上位机、协议测试和 README。
4. 修改电机、传感器或 BSP 逻辑时，说明硬件接线和实际验证结果。
5. 不提交 `build/`、`managed_components/`、运行日志、历史数据库或 API Key。

Qt 上位机提交前至少运行：

```bash
cmake --build esp32_host_no_inference/build/debug
ctest --test-dir esp32_host_no_inference/build/debug --output-on-failure
```

板端提交前至少完成 `idf.py build`；涉及硬件行为的改动还需要报告板上验证结果。
