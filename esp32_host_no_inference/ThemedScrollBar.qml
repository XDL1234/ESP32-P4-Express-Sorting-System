import QtQuick
import QtQuick.Templates as T

T.ScrollBar {
    id: root
    property var theme

    implicitWidth: orientation === Qt.Vertical ? 12 : 100
    implicitHeight: orientation === Qt.Vertical ? 100 : 12
    padding: 3
    hoverEnabled: true
    focusPolicy: Qt.NoFocus
    minimumSize: orientation === Qt.Horizontal ? height / width : width / height
    visible: policy !== T.ScrollBar.AlwaysOff
             && (policy === T.ScrollBar.AlwaysOn || size < 1.0)

    contentItem: Rectangle {
        implicitWidth: 6
        implicitHeight: 40
        radius: 3
        color: root.theme.panelStroke
        opacity: root.enabled ? 0.82 : 0.35
    }

    background: Rectangle {
        implicitWidth: 12
        implicitHeight: 100
        radius: 6
        color: root.theme.panelBottom
        border.width: 1
        border.color: root.theme.lineSoft
        opacity: 0.9
    }
}
