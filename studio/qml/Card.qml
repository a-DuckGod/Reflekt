import QtQuick

Rectangle {
    default property alias content: inner.data
    property int padding: Theme.s4
    radius: Theme.radiusCard
    color: Theme.surfaceSolid
    border.width: 1
    border.color: Theme.border
    implicitHeight: inner.childrenRect.height + 2 * padding
    Item {
        id: inner
        anchors.fill: parent
        anchors.margins: parent.padding
    }
}
