import QtQuick 2.15
import QtQuick.Controls 2.15
import ".."

// TileButton - Large touch-friendly button with icon and label
// Used for main menu navigation in Automotive HMI style

Rectangle {
    id: root

    // Public properties
    property string iconSource: ""
    property string label: ""
    property color buttonColor: Theme.cardColor

    signal clicked()

    width: 160
    height: 140
    radius: Theme.buttonRadius
    color: mouseArea.pressed ? Qt.darker(buttonColor, 1.2) : buttonColor
    border.width: Theme.borderWidth
    border.color: Theme.borderColor

    scale: mouseArea.pressed ? 0.97 : 1.0

    Behavior on color {
        ColorAnimation {
            duration: Theme.animFast
            easing.type: Theme.animEasing
        }
    }
    Behavior on scale {
        NumberAnimation {
            duration: Theme.animFast
            easing.type: Theme.animEasing
        }
    }

    Column {
        anchors.centerIn: parent
        spacing: Theme.spacingSmall

        // Icon (plain Image — no QtGraphicalEffects dependency)
        Image {
            anchors.horizontalCenter: parent.horizontalCenter
            width: Theme.iconSize
            height: Theme.iconSize
            source: root.iconSource
            fillMode: Image.PreserveAspectFit
            visible: root.iconSource !== ""
        }

        // Fallback icon placeholder if no source
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            width: Theme.iconSize
            height: Theme.iconSize
            radius: 8
            color: "transparent"
            border.width: 2
            border.color: Theme.primaryColor
            visible: root.iconSource === ""

            Text {
                anchors.centerIn: parent
                text: root.label.length > 0 ? root.label.charAt(0).toUpperCase() : "?"
                font.pixelSize: Theme.fontSizeLarge
                font.family: Theme.fontFamily
                font.bold: true
                color: Theme.primaryColor
            }
        }

        // Label
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: root.label
            font.pixelSize: Theme.fontSizeMedium
            font.family: Theme.fontFamily
            color: Theme.textPrimary
            horizontalAlignment: Text.AlignHCenter
        }
    }

    MouseArea {
        id: mouseArea
        anchors.fill: parent
        onClicked: root.clicked()
    }
}
