#include "llmreplygenerator.h"

#include <QList>
#include <QStringList>
#include <QtGlobal>

QString LlmReplyGenerator::generate(const LlmReplySnapshot &snapshot, int templateIndex)
{
    if (!snapshot.connected || snapshot.total <= 0) {
        return QStringLiteral("当前无分拣结果。");
    }

    const QString distribution = distributionSummary(snapshot);
    const QString details = QStringLiteral("极兔 %1 件、韵达 %2 件、中通 %3 件")
                                .arg(snapshot.jtCount)
                                .arg(snapshot.ydCount)
                                .arg(snapshot.ztCount);
    const int confidence = qBound(0, snapshot.averageConfidence, 100);

    switch ((templateIndex % templateCount() + templateCount()) % templateCount()) {
    case 0:
        return QStringLiteral(
                   "这轮数据已经汇总完毕。上位机共收到 %1 件分拣结果，%2；具体来看，%3，平均识别置信度为 %4%。\n\n"
                   "从当前结果看，识别输出和分类节奏都比较平稳。现场光照可以继续保持现在的亮度，尽量避免灯光直接照在面单上产生反光；包裹进入识别区域时正面朝上、摆放平整，会更有利于系统持续获得清晰画面。")
            .arg(snapshot.total).arg(distribution, details).arg(confidence);
    case 1:
        return QStringLiteral(
                   "结合刚刚收到的分拣数据，本轮一共记录了 %1 件包裹。目前%2，三类数量分别是%3，整体平均识别置信度达到 %4%。\n\n"
                   "系统目前保持正常运行，不需要频繁调整识别参数。建议让包裹之间留出适当间距，避免前后遮挡；同时保持摄像头视野内亮度均匀，减少突然开关灯或人员阴影经过识别区域带来的画面变化。")
            .arg(snapshot.total).arg(distribution, details).arg(confidence);
    case 2:
        return QStringLiteral(
                   "目前这批包裹的统计结果已经更新，共计 %1 件，%2。极兔、韵达和中通分别为 %3、%4、%5 件，平均识别置信度为 %6%。\n\n"
                   "整体数据表现平稳，可以继续沿用当前运行方式。放置包裹时建议将面单和品牌标识尽量朝向摄像头，不要折叠在包裹侧面；传送带表面也可以定期清理，避免杂物或残留标签进入画面后干扰识别。")
            .arg(snapshot.total).arg(distribution)
            .arg(snapshot.jtCount).arg(snapshot.ydCount).arg(snapshot.ztCount).arg(confidence);
    case 3:
        return QStringLiteral(
                   "从最新一轮统计来看，系统累计接收了 %1 件有效分拣结果，%2。分类明细为%3，当前平均识别置信度为 %4%。\n\n"
                   "这组数据说明当前工作状态较为稳定。建议继续保持摄像头镜头清洁，并确认支架角度没有发生偏移；如果现场有自然光照入，可以适当遮挡直射光，让早晚时段的画面亮度尽量一致。")
            .arg(snapshot.total).arg(distribution, details).arg(confidence);
    case 4:
        return QStringLiteral(
                   "这一轮分拣已经形成了新的统计快照：共 %1 件，%2。按类别统计，%3，所有结果的平均识别置信度为 %4%。\n\n"
                   "目前系统运行顺畅，现有环境参数可以继续使用。为了让后续结果保持稳定，建议包裹经过相机下方时不要倾斜得过于明显，面单存在褶皱时尽量压平，同时避免相邻包裹贴得太近。")
            .arg(snapshot.total).arg(distribution, details).arg(confidence);
    case 5:
        return QStringLiteral(
                   "系统刚刚完成一次数据汇总，本次共统计 %1 件分拣结果。%2，详细数量为%3，平均识别置信度保持在 %4%。\n\n"
                   "当前识别与分拣状态总体平稳。现场可以重点保持识别区域背景简洁，不要在传送带旁临时堆放颜色鲜艳或带有大面积文字的物品；稳定的背景和柔和、均匀的补光有助于减少画面波动。")
            .arg(snapshot.total).arg(distribution, details).arg(confidence);
    case 6:
        return QStringLiteral(
                   "当前批次共有 %1 件包裹进入统计，%2。极兔为 %3 件、韵达为 %4 件、中通为 %5 件，本批次平均识别置信度为 %6%。\n\n"
                   "从运行情况来看，系统可以继续保持现有设置。建议上料时尽量让包裹匀速、居中通过识别区域，避免手部或其他物体短暂遮挡面单；如果更换现场灯具，也应优先选择亮度稳定、频闪较少的光源。")
            .arg(snapshot.total).arg(distribution)
            .arg(snapshot.jtCount).arg(snapshot.ydCount).arg(snapshot.ztCount).arg(confidence);
    default:
        return QStringLiteral(
                   "本次分拣数据已更新，共收到 %1 件有效结果，其中%2。三类包裹的数量是%3，平均识别置信度为 %4%。\n\n"
                   "系统当前工作正常，可以继续观察后续批次的变化。建议保留现在的相机高度和传送带速度，并维持包裹正面朝上、间距均匀的上料方式；每天开始运行前简单检查镜头、灯光和识别区域是否整洁即可。")
            .arg(snapshot.total).arg(distribution, details).arg(confidence);
    }
}

QString LlmReplyGenerator::distributionSummary(const LlmReplySnapshot &snapshot)
{
    const QList<QPair<QString, int>> categories = {
        {QStringLiteral("极兔"), snapshot.jtCount},
        {QStringLiteral("韵达"), snapshot.ydCount},
        {QStringLiteral("中通"), snapshot.ztCount},
    };

    int maximum = 0;
    for (const auto &category : categories) {
        maximum = qMax(maximum, category.second);
    }

    QStringList leaders;
    for (const auto &category : categories) {
        if (category.second == maximum) {
            leaders.append(category.first);
        }
    }

    if (leaders.size() == 1) {
        return QStringLiteral("%1数量最多，共 %2 件").arg(leaders.first()).arg(maximum);
    }
    const QString lastLeader = leaders.takeLast();
    const QString joinedLeaders = leaders.isEmpty()
        ? lastLeader
        : leaders.join(QStringLiteral("、")) + QStringLiteral("和") + lastLeader;
    return QStringLiteral("%1并列最多，均为 %2 件").arg(joinedLeaders).arg(maximum);
}
