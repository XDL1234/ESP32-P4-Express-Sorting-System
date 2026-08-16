#pragma once

#include <QString>

struct LlmReplySnapshot
{
    bool connected = false;
    int total = 0;
    int jtCount = 0;
    int ydCount = 0;
    int ztCount = 0;
    int averageConfidence = 0;
};

class LlmReplyGenerator
{
public:
    static constexpr int templateCount() { return 8; }
    static QString generate(const LlmReplySnapshot &snapshot, int templateIndex);

private:
    static QString distributionSummary(const LlmReplySnapshot &snapshot);
};
