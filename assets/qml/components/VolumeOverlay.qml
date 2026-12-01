import QtQuick 2.15
import QtQuick.Controls 2.15
import ".."

// VolumeOverlay - Horizontal volume bar that appears at the bottom
// Auto-hides after 3 seconds of inactivity

Rectangle {
    id: root

    property int currentVolume: typeof backend !== "undefined" ? backend.volume : 80
    property bool showing: false

    visible: opacity > 0
    opacity: showing ? 1.0 : 0.0
    // Fade instead of popping in and out. Performance Mode sets the duration
    // to 0 ms, which restores the old instant behaviour.
    Behavior on opacity {
        NumberAnimation {
            duration: Theme.animNormal
            easing.type: Theme.animEasing
        }
    }
    // Width/height only — anchors are set by the parent (Main.qml) to avoid
    // double-anchoring conflicts which produce QML binding warnings.
    width: parent ? parent.width * 0.6 : 400
    height: 56
    radius: 12
    color: Qt.rgba(0.1, 0.12, 0.18, 0.95)
    border.width: 1
    border.color: Qt.rgba(1, 1, 1, 0.15)

    Timer {
        id: hideTimer
        interval: 3000
        onTriggered: root.showing = false
    }

    function show() {
        showing = true;
        hideTimer.restart();
    }

    function toggle() {
        if (showing) {
            showing = false;
            hideTimer.stop();
        } else {
            show();
        }
    }

    Row {
        anchors.fill: parent
        anchors.leftMargin: 16
        anchors.rightMargin: 16
        spacing: 12

        // Volume icon
        Image {
            anchors.verticalCenter: parent.verticalCenter
            width: 28
            height: 28
            source: Theme.imgPath + "volume-hot.png"
            fillMode: Image.PreserveAspectFit
        }

        // Volume slider
        Slider {
            id: volumeSlider
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width - 28 - 50 - 36
            // The custom track draws visualPosition as a left-to-right width,
            // so keep the slider itself unmirrored; the Row still mirrors.
            LayoutMirroring.enabled: false
            from: 0
            to: 100
            stepSize: 1
            value: root.currentVolume

            onMoved: {
                hideTimer.restart();
                if (typeof backend !== "undefined" && backend !== null)
                    backend.setVolume(Math.round(value));
            }

            background: Rectangle {
                x: volumeSlider.leftPadding
                y: volumeSlider.topPadding + volumeSlider.availableHeight / 2 - height / 2
                width: volumeSlider.availableWidth
                height: 6
                radius: 3
                color: Qt.rgba(1, 1, 1, 0.2)

                Rectangle {
                    width: volumeSlider.visualPosition * parent.width
                    height: parent.height
                    radius: 3
                    color: Theme.primaryColor
                }
            }

            handle: Rectangle {
                x: volumeSlider.leftPadding + volumeSlider.visualPosition * (volumeSlider.availableWidth - width)
                y: volumeSlider.topPadding + volumeSlider.availableHeight / 2 - height / 2
                width: 18
                height: 18
                radius: 9
                color: "#FFFFFF"
            }
        }

        // Percentage text
        Text {
            anchors.verticalCenter: parent.verticalCenter
            width: 50
            text: Math.round(volumeSlider.value) + "%"
            font.pixelSize: Theme.fontSizeSmall
            font.family: Theme.fontFamily
            font.weight: Font.Normal
            color: Theme.textPrimary
            horizontalAlignment: Text.AlignRight
        }
    }

    // Update from backend changes
    Connections {
        target: typeof backend !== "undefined" ? backend : null
        function onVolumeChanged() {
            volumeSlider.value = backend.volume;
        }
    }
}
