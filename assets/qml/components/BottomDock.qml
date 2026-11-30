import QtQuick 2.15
import ".."

// BottomDock - Navigation bar at bottom of screen
// 5 buttons: Home, Music, Android Auto, Volume, Settings

Rectangle {
    id: root

    signal homeClicked
    signal musicClicked
    signal androidAutoClicked
    signal volumeClicked
    signal settingsClicked

    property int currentIndex: 0
    // Remote/keyboard cursor. -1 means "no cursor": the dock just reflects the
    // active page (currentIndex). Moving with the arrow keys turns it on.
    property int focusIndex: -1
    // Set by Main.qml. The Row order itself is handled by LayoutMirroring;
    // this is only needed for the manually positioned focus ring.
    property bool mirrored: false

    height: Theme.dockHeight
    color: Theme.dockColor

    function activate(index) {
        switch (index) {
        case 0: root.homeClicked(); break;
        case 1: root.musicClicked(); break;
        case 2: root.androidAutoClicked(); break;
        case 3: root.volumeClicked(); break;
        case 4: root.settingsClicked(); break;
        }
    }

    // Top border line
    Rectangle {
        anchors.top: parent.top
        width: parent.width
        height: 1
        color: Theme.dockBorderColor
    }

    Row {
        anchors.fill: parent

        // Home button
        Rectangle {
            width: root.width / 5
            height: root.height
            color: homeMouseArea.pressed ? Qt.rgba(1, 1, 1, 0.1) : "transparent"

            Rectangle {
                anchors.top: parent.top
                anchors.horizontalCenter: parent.horizontalCenter
                width: parent.width * 0.6
                height: 3
                color: root.currentIndex === 0 ? Theme.primaryColor : "transparent"
            }

            Image {
                anchors.centerIn: parent
                width: Theme.dockIconSize
                height: Theme.dockIconSize
                source: Theme.imgPath + "home-hot.png"
                fillMode: Image.PreserveAspectFit
                opacity: root.currentIndex === 0 ? 1.0 : 0.7
            }

            MouseArea {
                id: homeMouseArea
                anchors.fill: parent
                onClicked: root.homeClicked()
            }
        }

        // Music button
        Rectangle {
            width: root.width / 5
            height: root.height
            color: musicMouseArea.pressed ? Qt.rgba(1, 1, 1, 0.1) : "transparent"

            Rectangle {
                anchors.top: parent.top
                anchors.horizontalCenter: parent.horizontalCenter
                width: parent.width * 0.6
                height: 3
                color: root.currentIndex === 1 ? Theme.primaryColor : "transparent"
            }

            Image {
                anchors.centerIn: parent
                width: Theme.dockIconSize
                height: Theme.dockIconSize
                source: Theme.imgPath + "mp3-hot.png"
                fillMode: Image.PreserveAspectFit
                opacity: root.currentIndex === 1 ? 1.0 : 0.7
            }

            MouseArea {
                id: musicMouseArea
                anchors.fill: parent
                onClicked: root.musicClicked()
            }
        }

        // Android Auto button (canvas icon - no SVG dependency)
        Rectangle {
            width: root.width / 5
            height: root.height
            color: aaMouseArea.pressed ? Qt.rgba(1, 1, 1, 0.1) : "transparent"

            Rectangle {
                anchors.top: parent.top
                anchors.horizontalCenter: parent.horizontalCenter
                width: parent.width * 0.6
                height: 3
                color: root.currentIndex === 2 ? Theme.primaryColor : "transparent"
            }

            Image {
                anchors.centerIn: parent
                width: Theme.dockIconSize
                height: Theme.dockIconSize
                source: Theme.imgPath + "Android_Auto_icon.png"
                fillMode: Image.PreserveAspectFit
                opacity: root.currentIndex === 2 ? 1.0 : 0.7
            }

            MouseArea {
                id: aaMouseArea
                anchors.fill: parent
                onClicked: root.androidAutoClicked()
            }
        }

        // Volume button
        Rectangle {
            width: root.width / 5
            height: root.height
            color: volumeMouseArea.pressed ? Qt.rgba(1, 1, 1, 0.1) : "transparent"

            Rectangle {
                anchors.top: parent.top
                anchors.horizontalCenter: parent.horizontalCenter
                width: parent.width * 0.6
                height: 3
                color: root.currentIndex === 3 ? Theme.primaryColor : "transparent"
            }

            Image {
                anchors.centerIn: parent
                width: Theme.dockIconSize
                height: Theme.dockIconSize
                source: Theme.imgPath + "volume-hot.png"
                fillMode: Image.PreserveAspectFit
                opacity: root.currentIndex === 3 ? 1.0 : 0.7
            }

            MouseArea {
                id: volumeMouseArea
                anchors.fill: parent
                onClicked: root.volumeClicked()
            }
        }

        // Settings button
        Rectangle {
            width: root.width / 5
            height: root.height
            color: settingsMouseArea.pressed ? Qt.rgba(1, 1, 1, 0.1) : "transparent"

            Rectangle {
                anchors.top: parent.top
                anchors.horizontalCenter: parent.horizontalCenter
                width: parent.width * 0.6
                height: 3
                color: root.currentIndex === 4 ? Theme.primaryColor : "transparent"
            }

            Image {
                anchors.centerIn: parent
                width: Theme.dockIconSize
                height: Theme.dockIconSize
                source: Theme.imgPath + "settings-hot.png"
                fillMode: Image.PreserveAspectFit
                opacity: root.currentIndex === 4 ? 1.0 : 0.7
            }

            MouseArea {
                id: settingsMouseArea
                anchors.fill: parent
                onClicked: root.settingsClicked()
            }
        }
    }

    // Focus ring (only visible while navigating with a remote/keyboard).
    // Declared last so it draws above the buttons.
    Rectangle {
        visible: root.focusIndex >= 0
        // LayoutMirroring reverses the Row but not this manually positioned
        // ring, so mirror its slot from the right edge instead.
        x: (root.mirrored
            ? root.width - (root.focusIndex + 1) * (root.width / 5)
            : root.focusIndex * (root.width / 5)) + 4
        y: 3
        width: root.width / 5 - 8
        height: root.height - 6
        color: "transparent"
        border.color: Theme.primaryColor
        border.width: 2
        radius: 6
    }
}
