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

    // Press tint and active-page highlight all cross-fade, so moving around the
    // dock with the remote reads as motion instead of a hard cut.
    component DockButton: Rectangle {
        id: dockButton

        property int index: 0
        property string iconSource: ""
        property bool pressed: buttonMouseArea.pressed
        signal clicked

        width: root.width / 5
        height: root.height
        color: dockButton.pressed ? Qt.rgba(1, 1, 1, 0.1) : "transparent"

        Behavior on color {
            ColorAnimation {
                duration: Theme.animFast
                easing.type: Theme.animEasing
            }
        }

        Rectangle {
            anchors.top: parent.top
            anchors.horizontalCenter: parent.horizontalCenter
            width: parent.width * 0.6
            height: 3
            color: root.currentIndex === dockButton.index ? Theme.primaryColor : "transparent"

            Behavior on color {
                ColorAnimation {
                    duration: Theme.animNormal
                    easing.type: Theme.animEasing
                }
            }
        }

        Image {
            anchors.centerIn: parent
            width: Theme.dockIconSize
            height: Theme.dockIconSize
            source: dockButton.iconSource
            fillMode: Image.PreserveAspectFit
            opacity: root.currentIndex === dockButton.index ? 1.0 : 0.7
            scale: dockButton.pressed ? 0.92 : 1.0

            Behavior on opacity {
                NumberAnimation {
                    duration: Theme.animNormal
                    easing.type: Theme.animEasing
                }
            }
            Behavior on scale {
                NumberAnimation {
                    duration: Theme.animFast
                    easing.type: Theme.animEasing
                }
            }
        }

        MouseArea {
            id: buttonMouseArea
            anchors.fill: parent
            onClicked: dockButton.clicked()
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

        DockButton {
            index: 0
            iconSource: Theme.imgPath + "home-hot.png"
            onClicked: root.homeClicked()
        }

        DockButton {
            index: 1
            iconSource: Theme.imgPath + "mp3-hot.png"
            onClicked: root.musicClicked()
        }

        // Android Auto button (canvas icon - no SVG dependency)
        DockButton {
            index: 2
            iconSource: Theme.imgPath + "Android_Auto_icon.png"
            onClicked: root.androidAutoClicked()
        }

        DockButton {
            index: 3
            iconSource: Theme.imgPath + "volume-hot.png"
            onClicked: root.volumeClicked()
        }

        DockButton {
            index: 4
            iconSource: Theme.imgPath + "settings-hot.png"
            onClicked: root.settingsClicked()
        }
    }

    // Focus ring (only visible while navigating with a remote/keyboard).
    // Declared last so it draws above the buttons.
    Rectangle {
        // While the ring is hidden its slot follows the active page, so it
        // never parks off-screen and then slides in from the edge.
        readonly property int ringIndex: root.focusIndex >= 0 ? root.focusIndex : root.currentIndex

        visible: root.focusIndex >= 0
        // LayoutMirroring reverses the Row but not this manually positioned
        // ring, so mirror its slot from the right edge instead.
        x: (root.mirrored
            ? root.width - (ringIndex + 1) * (root.width / 5)
            : ringIndex * (root.width / 5)) + 4
        y: 3
        width: root.width / 5 - 8
        height: root.height - 6
        color: "transparent"
        border.color: Theme.primaryColor
        border.width: 2
        radius: 6

        // Slide between slots instead of jumping. Enabled only while the ring
        // is actually shown, so turning it on does not sweep across the dock.
        Behavior on x {
            enabled: root.focusIndex >= 0
            NumberAnimation {
                duration: Theme.animFast
                easing.type: Theme.animEasing
            }
        }
    }
}
