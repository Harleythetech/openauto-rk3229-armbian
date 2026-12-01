import QtQuick 2.15
import QtQuick.Layouts 1.15
import "."
import "components"

// HomePage - Main screen with large centered clock and date
// Matches original OpenAuto UI design

Item {
    id: root
    objectName: "homePage"

    readonly property bool mirrored: typeof backend !== "undefined" && !backend.leftHandDrive

    // Gradient background
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop {
                position: 0.0
                color: Theme.gradientTop
            }
            GradientStop {
                position: 1.0
                color: Theme.gradientBottom
            }
        }
    }

    // Debug readout: CPU temperature, load and RAM in the top-right corner.
    // Hidden unless Debug Mode is enabled in Settings -> General.
    Text {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: 16
        anchors.rightMargin: 24
        text: typeof backend !== "undefined" ? backend.debugInfo : ""
        visible: text !== "" && !(typeof backend !== "undefined" && backend.notificationActive)
        font.pixelSize: Theme.fontSizeMedium
        font.family: Theme.fontFamily
        font.weight: Font.Light
        color: Theme.textSecondary
    }

    // Centered clock + date
    Column {
        anchors.centerIn: parent
        spacing: 8

        // Time display with AM/PM (only shows AM/PM in 12hr mode)
        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 4

            Text {
                text: typeof backend !== "undefined" ? backend.currentTimeWithSeconds : "00:00:00"
                font.pixelSize: Theme.fontSizeClock
                font.family: Theme.fontFamily
                font.weight: Font.Bold
                color: Theme.textPrimary
            }

            Text {
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 24
                text: typeof backend !== "undefined" ? backend.amPm : ""
                font.pixelSize: Theme.fontSizeXLarge
                font.family: Theme.fontFamily
                font.weight: Font.Bold
                color: Theme.textPrimary
                visible: text !== ""
            }
        }

        // Date display
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: typeof backend !== "undefined" ? backend.currentDate : "January 1, 2026"
            font.pixelSize: Theme.fontSizeXLarge
            font.family: Theme.fontFamily
            font.weight: Font.ExtraLight
            color: Theme.textPrimary
        }
    }

    // Navigation arrow - points towards the music player. It moves to the left
    // edge and points left when the UI is mirrored for right-hand drive.
    Text {
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.rightMargin: 32
        text: root.mirrored ? "‹" : "›"
        font.pixelSize: 72
        font.weight: Font.Light
        color: Theme.textPrimary
        opacity: 0.7
        scale: navMouseArea.pressed ? 0.9 : 1.0

        Behavior on scale {
            NumberAnimation {
                duration: Theme.animFast
                easing.type: Theme.animEasing
            }
        }

        MouseArea {
            id: navMouseArea
            anchors.fill: parent
            anchors.margins: -20
            onClicked: navigateMusic()
        }
    }

    signal navigateSettings
    signal navigateMusic
}
