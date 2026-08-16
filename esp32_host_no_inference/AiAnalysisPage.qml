pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    property var theme
    property var host
    readonly property bool compactLayout: width < 1050
    opacity: StackLayout.isCurrentItem ? 1 : 0
    Behavior on opacity { NumberAnimation { duration: 180 } }

    function submitQuestion() {
        const question = questionInput.text.trim()
        if (!question || host.aiLoading)
            return
        host.askDeepSeek(question)
        questionInput.clear()
    }

    Dialog {
        id: apiConfigDialog
        anchors.centerIn: parent
        modal: true
        title: qsTr("DeepSeek 配置")
        standardButtons: Dialog.Ok | Dialog.Cancel
        palette.window: theme.panelTop
        palette.windowText: theme.text
        palette.base: theme.highlightSoft
        palette.text: theme.text
        palette.button: theme.highlightSoft
        palette.buttonText: theme.text
        onOpened: {
            apiUrlField.text = host.deepSeekApiUrl
            apiKeyField.text = host.deepSeekApiKey
            apiKeyField.forceActiveFocus()
        }
        onAccepted: host.configureDeepSeek(apiKeyField.text, apiUrlField.text)

        background: Rectangle {
            radius: 8
            color: theme.panelTop
            border.width: 1
            border.color: theme.panelStroke
        }

        contentItem: ColumnLayout {
            width: 420
            spacing: 10

            Text {
                text: qsTr("API Key")
                color: theme.text
                font.pixelSize: 12
                font.weight: Font.Bold
            }
            TextField {
                id: apiKeyField
                Layout.fillWidth: true
                Layout.preferredHeight: 40
                placeholderText: qsTr("sk-...")
                echoMode: TextInput.Normal
                color: theme.text
                placeholderTextColor: theme.faint
                selectByMouse: true
                background: Rectangle {
                    radius: 6
                    color: theme.highlightSoft
                    border.width: 1
                    border.color: apiKeyField.activeFocus ? theme.accent : theme.lineSoft
                }
            }
            Text {
                text: qsTr("请求地址")
                color: theme.text
                font.pixelSize: 12
                font.weight: Font.Bold
            }
            TextField {
                id: apiUrlField
                Layout.fillWidth: true
                Layout.preferredHeight: 40
                placeholderText: qsTr("https://api.deepseek.com/chat/completions")
                color: theme.text
                placeholderTextColor: theme.faint
                selectByMouse: true
                background: Rectangle {
                    radius: 6
                    color: theme.highlightSoft
                    border.width: 1
                    border.color: apiUrlField.activeFocus ? theme.accent : theme.lineSoft
                }
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("API Key 和请求地址将保存到本机设置")
                color: theme.faint
                font.pixelSize: 10
            }
        }
    }

    Dialog {
        id: clearHistoryDialog
        anchors.centerIn: parent
        modal: true
        title: qsTr("清空会话历史")
        standardButtons: Dialog.Ok | Dialog.Cancel
        palette.window: theme.panelTop
        palette.windowText: theme.text
        palette.button: theme.highlightSoft
        palette.buttonText: theme.text
        onAccepted: host.clearAiConversationHistory()

        background: Rectangle {
            radius: 8
            color: theme.panelTop
            border.width: 1
            border.color: theme.panelStroke
        }

        contentItem: Text {
            text: qsTr("将删除全部本地问答记录，分拣统计数据不会删除。")
            color: theme.text
            wrapMode: Text.Wrap
            width: 360
        }
    }

    Connections {
        target: host
        function onAiConversationChanged() {
            Qt.callLater(function() { conversationList.positionViewAtEnd() })
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 14

        PremiumPanel {
            Layout.preferredWidth: root.compactLayout ? 220 : 280
            Layout.fillHeight: true
            Layout.minimumWidth: 200
            radius: 8
            theme: root.theme
            topColor: theme.panelTop
            bottomColor: theme.panelBottom
            overlayColor: theme.glassOverlay
            borderColor: theme.panelStroke
            elevated: false

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 14
                spacing: 10

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("历史会话")
                        color: theme.text
                        font.pixelSize: 17
                        font.weight: Font.Black
                    }
                    PillButton {
                        Layout.preferredWidth: 64
                        theme: root.theme
                        accent: theme.accent
                        text: qsTr("新建")
                        enabled: !host.aiLoading
                        onClicked: host.startNewAiConversation()
                    }
                }

                TextField {
                    id: historyFilter
                    Layout.fillWidth: true
                    Layout.preferredHeight: 38
                    placeholderText: qsTr("日期或标题")
                    color: theme.text
                    placeholderTextColor: theme.faint
                    selectByMouse: true
                    leftPadding: 12
                    rightPadding: 12
                    background: Rectangle {
                        radius: 6
                        color: theme.highlightSoft
                        border.width: 1
                        border.color: historyFilter.activeFocus ? theme.accent : theme.lineSoft
                    }
                }

                ListView {
                    id: sessionList
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 6
                    model: host.aiSessions
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ThemedScrollBar {
                        theme: root.theme
                        policy: ScrollBar.AsNeeded
                    }

                    delegate: Item {
                        required property var modelData
                        readonly property bool matches: historyFilter.text.length === 0
                                                        || modelData.date.indexOf(historyFilter.text) >= 0
                                                        || modelData.title.toLowerCase().indexOf(historyFilter.text.toLowerCase()) >= 0
                        width: ListView.view.width
                        height: matches ? 72 : 0
                        visible: matches

                        Rectangle {
                            anchors.fill: parent
                            radius: 6
                            color: modelData.sessionId === host.currentAiSessionId
                                   ? theme.accentWash : sessionMouse.containsMouse ? theme.highlightSoft : "transparent"
                            border.width: modelData.sessionId === host.currentAiSessionId ? 1 : 0
                            border.color: theme.accent
                        }
                        Column {
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 4
                            Text {
                                width: parent.width
                                text: modelData.title
                                color: theme.text
                                font.pixelSize: 12
                                font.weight: Font.Bold
                                elide: Text.ElideRight
                            }
                            Text {
                                width: parent.width
                                text: modelData.displayTime + qsTr(" · %1轮").arg(modelData.turnCount)
                                color: theme.faint
                                font.pixelSize: 10
                                elide: Text.ElideRight
                            }
                        }
                        MouseArea {
                            id: sessionMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: host.resumeAiConversation(modelData.sessionId)
                        }
                    }

                    Text {
                        anchors.centerIn: parent
                        visible: host.aiSessions.length === 0
                        text: qsTr("暂无会话")
                        color: theme.faint
                        font.pixelSize: 12
                    }
                }

                PillButton {
                    Layout.fillWidth: true
                    theme: root.theme
                    accent: theme.danger
                    text: qsTr("清空历史")
                    enabled: host.aiSessions.length > 0 && !host.aiLoading
                    onClicked: clearHistoryDialog.open()
                }
            }
        }

        PremiumPanel {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumWidth: 0
            radius: 8
            theme: root.theme
            topColor: theme.panelTop
            bottomColor: theme.panelBottom
            overlayColor: theme.glassOverlay
            borderColor: theme.panelStroke
            accentColor: theme.accent
            accented: true

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 16
                spacing: 12

                RowLayout {
                    Layout.fillWidth: true
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        Text {
                            Layout.fillWidth: true
                            text: qsTr("DeepSeek 数据分析")
                            color: theme.text
                            font.pixelSize: 20
                            font.weight: Font.Black
                        }
                        Text {
                            Layout.fillWidth: true
                            text: host.aiModel
                            color: theme.faint
                            font.pixelSize: 10
                            elide: Text.ElideRight
                        }
                    }
                    PillButton {
                        Layout.preferredWidth: 64
                        theme: root.theme
                        accent: theme.accent2
                        text: qsTr("配置")
                        enabled: !host.aiLoading
                        onClicked: apiConfigDialog.open()
                    }
                    StatusPill {
                        theme: root.theme
                        text: !host.deepSeekConfigured ? qsTr("未配置") : host.aiStatusText
                        fillColor: host.deepSeekConfigured ? theme.statusBg : theme.warnWash
                        strokeColor: host.deepSeekConfigured ? theme.accent : theme.warn
                        textColor: host.deepSeekConfigured ? theme.statusText : theme.warnText
                        textSize: 10
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: theme.lineSoft
                }

                ListView {
                    id: conversationList
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 260
                    clip: true
                    spacing: 12
                    model: host.aiConversation
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ThemedScrollBar {
                        theme: root.theme
                        policy: ScrollBar.AsNeeded
                    }

                    delegate: Item {
                        required property var modelData
                        width: ListView.view.width
                        height: turnContent.implicitHeight + 12

                        Column {
                            id: turnContent
                            width: parent.width
                            spacing: 8

                            Row {
                                width: parent.width
                                spacing: 8
                                Text {
                                    text: qsTr("用户")
                                    color: theme.accent2
                                    font.pixelSize: 11
                                    font.weight: Font.Bold
                                }
                                Text {
                                    text: modelData.timestamp
                                    color: theme.faint
                                    font.pixelSize: 10
                                }
                            }
                            Text {
                                width: parent.width
                                text: modelData.question
                                color: theme.text
                                font.pixelSize: 13
                                wrapMode: Text.Wrap
                            }
                            Text {
                                width: parent.width
                                text: modelData.status === "success" ? qsTr("DeepSeek") : qsTr("请求状态")
                                color: modelData.status === "success" ? theme.accent : theme.danger
                                font.pixelSize: 11
                                font.weight: Font.Bold
                            }
                            Text {
                                width: parent.width
                                text: modelData.status === "success" ? modelData.answer : modelData.error
                                color: modelData.status === "success" ? theme.muted : theme.danger
                                font.pixelSize: 13
                                lineHeight: 1.35
                                wrapMode: Text.Wrap
                            }
                            Rectangle {
                                width: parent.width
                                height: 1
                                color: theme.lineSoft
                            }
                        }
                    }

                    footer: Item {
                        width: conversationList.width
                        height: host.aiLoading ? 44 : 0
                        visible: host.aiLoading
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("DeepSeek 正在读取数据并生成回答…")
                            color: theme.accent2
                            font.pixelSize: 12
                        }
                    }

                    Text {
                        anchors.centerIn: parent
                        visible: host.aiConversation.length === 0 && !host.aiLoading
                        text: host.deepSeekConfigured ? qsTr("输入问题开始分析") : qsTr("请先配置 DEEPSEEK_API_KEY")
                        color: theme.faint
                        font.pixelSize: 13
                    }
                }

                Text {
                    Layout.fillWidth: true
                    visible: host.aiError.length > 0
                    text: host.aiError
                    color: theme.danger
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 112
                    radius: 7
                    color: theme.highlightSoft
                    border.width: 1
                    border.color: questionInput.activeFocus ? theme.accent : theme.lineSoft

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 6

                        TextArea {
                            id: questionInput
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            placeholderText: qsTr("询问当前分拣情况、指定日期数据或历史对比")
                            color: theme.text
                            placeholderTextColor: theme.faint
                            wrapMode: TextEdit.Wrap
                            selectByMouse: true
                            background: null
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Item { Layout.fillWidth: true }
                            PillButton {
                                Layout.preferredWidth: 72
                                theme: root.theme
                                accent: theme.warn
                                text: qsTr("停止")
                                visible: host.aiLoading
                                onClicked: host.cancelDeepSeekRequest()
                            }
                            PillButton {
                                Layout.preferredWidth: 84
                                theme: root.theme
                                accent: theme.accent
                                text: host.aiLoading ? qsTr("处理中") : qsTr("发送")
                                enabled: !host.aiLoading && questionInput.text.trim().length > 0
                                onClicked: root.submitQuestion()
                            }
                        }
                    }
                }
            }
        }
    }
}
