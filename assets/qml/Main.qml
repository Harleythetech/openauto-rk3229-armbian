import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Window 2.15
import "."
import "components"

// Main.qml - Root application window
// Fullscreen layout with bottom dock navigation

ApplicationWindow {
    id: mainWindow

    visible: true
    visibility: Window.FullScreen
    //width: 1024
    //height: 600
    title: "OpenAuto - " + width + "x" + height
    color: Theme.gradientTop

    // Right-hand drive mirrors the whole local UI: dock order, side panels,
    // back arrows and the clock corner all follow the driving side. Android
    // Auto's own layout is handled separately in the service discovery.
    readonly property bool mirrored: typeof backend !== "undefined" && !backend.leftHandDrive

    LayoutMirroring.enabled: mirrored
    LayoutMirroring.childrenInherit: true

    // Restored when the remote's mute key is pressed a second time.
    property int volumeBeforeMute: 80

    // Load Readex Pro static fonts (variable font not supported on Qt 5.15)
    FontLoader {
        source: Theme.imgPath + "font/ReadexPro-ExtraLight.ttf"
    }
    FontLoader {
        source: Theme.imgPath + "font/ReadexPro-Light.ttf"
    }
    FontLoader {
        source: Theme.imgPath + "font/ReadexPro-Regular.ttf"
    }
    FontLoader {
        source: Theme.imgPath + "font/ReadexPro-Medium.ttf"
    }
    FontLoader {
        source: Theme.imgPath + "font/ReadexPro-SemiBold.ttf"
    }
    FontLoader {
        source: Theme.imgPath + "font/ReadexPro-Bold.ttf"
    }

    // Motion is centralised in Theme: subtle by default, instant when
    // Performance Mode is on in Settings -> General.

    // Main content area (above dock)
    StackView {
        id: stackView
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: bottomDock.top

        // Subtle cross-fades between pages. The retiring page stays fully
        // opaque underneath while the new one fades in, so the background
        // never flashes. Durations come from Theme, and Performance Mode
        // collapses them to 0 ms.
        pushEnter: Transition {
            NumberAnimation {
                property: "opacity"
                from: 0.0
                to: 1.0
                duration: Theme.animSlow
                easing.type: Theme.animEasing
            }
        }
        pushExit: Transition {
        }
        popEnter: Transition {
        }
        popExit: Transition {
            NumberAnimation {
                property: "opacity"
                from: 1.0
                to: 0.0
                duration: Theme.animSlow
                easing.type: Theme.animEasing
            }
        }
        replaceEnter: Transition {
            NumberAnimation {
                property: "opacity"
                from: 0.0
                to: 1.0
                duration: Theme.animSlow
                easing.type: Theme.animEasing
            }
        }
        replaceExit: Transition {
        }

        initialItem: homePageComponent

        // Sync dock indicator whenever the active page changes
        onCurrentItemChanged: {
            // A touch-driven page change invalidates any remote cursor.
            bottomDock.focusIndex = -1;
            if (!currentItem)
                return;
            switch (currentItem.objectName) {
            case "homePage":
                bottomDock.currentIndex = 0;
                break;
            case "musicPage":
                bottomDock.currentIndex = 1;
                break;
            case "fileBrowserPage":
                bottomDock.currentIndex = 1;
                break;
            case "settingsPage":
                bottomDock.currentIndex = 4;
                break;
            }
        }
    }

    // Bottom navigation dock
    BottomDock {
        id: bottomDock
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: Theme.dockHeight
        mirrored: mainWindow.mirrored

        onHomeClicked: showHomePage()
        onMusicClicked: showMusicPage()
        onAndroidAutoClicked: {
            if (typeof backend !== "undefined")
                backend.startAndroidAutoUSB();
        }
        onVolumeClicked: volumeOverlay.toggle()
        onSettingsClicked: showSettingsPage()
    }

    // Volume overlay (floats above dock)
    VolumeOverlay {
        id: volumeOverlay
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: bottomDock.top
        anchors.bottomMargin: 8
    }

    // One-line system notification. It borrows the top-right spot the pages
    // use for the clock/date, so those lines hide while it is visible. Same
    // position and type as the Music page's date line.
    Text {
        id: notificationLine
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: 16
        anchors.rightMargin: 24
        width: Math.max(0, parent.width - 48)
        horizontalAlignment: mainWindow.mirrored ? Text.AlignLeft : Text.AlignRight
        elide: Text.ElideRight
        text: typeof backend !== "undefined" ? backend.notificationText : ""
        visible: opacity > 0
        opacity: (typeof backend !== "undefined" && backend.notificationActive
                  && text !== "") ? 1.0 : 0.0
        Behavior on opacity {
            NumberAnimation {
                duration: Theme.animNormal
                easing.type: Theme.animEasing
            }
        }
        font.pixelSize: Theme.fontSizeLarge
        font.family: Theme.fontFamily
        font.weight: Font.ExtraLight
        color: Theme.textPrimary
        z: 20
    }

    // Home page component
    Component {
        id: homePageComponent
        HomePage {
            onNavigateSettings: showSettingsPage()
            onNavigateMusic: showMusicPage()
        }
    }

    // Music player page component
    Component {
        id: musicPageComponent
        MusicPage {
            onOpenFileBrowser: showFileBrowserPage()
        }
    }

    // Settings page component (loaded on demand)
    Component {
        id: settingsPageComponent
        SettingsPage {}
    }

    // File browser page component
    Component {
        id: fileBrowserPageComponent
        FileBrowserPage {}
    }

    // Functions for navigation (called from backend)
    function showHomePage() {
        if (stackView.depth > 1)
            stackView.pop(null);
    }

    function showSettingsPage() {
        if (stackView.currentItem && stackView.currentItem.objectName === "settingsPage")
            return;
        if (stackView.depth > 1)
            stackView.pop(null);
        stackView.push(settingsPageComponent);
    }

    function showMusicPage() {
        if (stackView.currentItem && stackView.currentItem.objectName === "musicPage")
            return;
        // If on FileBrowser (sub-page of Music), pop to reveal Music beneath
        if (stackView.currentItem && stackView.currentItem.objectName === "fileBrowserPage") {
            stackView.pop();
            return;
        }
        if (stackView.depth > 1)
            stackView.pop(null);
        stackView.push(musicPageComponent);
    }

    function showFileBrowserPage() {
        if (stackView.currentItem && stackView.currentItem.objectName === "fileBrowserPage")
            return;
        stackView.push(fileBrowserPageComponent);
    }

    function goBack() {
        if (stackView.depth > 1)
            stackView.pop();
    }

    // --- Remote / keyboard navigation -------------------------------------
    // ApplicationWindow is a Window, not an Item, so Keys attached properties
    // cannot live on it. They live on keySink below instead.

    function moveDockFocus(step) {
        var count = 5;
        // The dock is laid out in reverse when the UI is mirrored, so the
        // arrow that moves visually left is the opposite index step.
        if (bottomDock.mirrored)
            step = -step;
        var i = bottomDock.focusIndex;
        if (i < 0)
            i = bottomDock.currentIndex;
        bottomDock.focusIndex = (i + step + count) % count;
    }

    function activateDockFocus() {
        if (bottomDock.focusIndex < 0)
            return false;
        bottomDock.activate(bottomDock.focusIndex);
        bottomDock.focusIndex = -1;
        return true;
    }

    // Connection to handle backend signals
    Connections {
        target: typeof backend !== "undefined" ? backend : null

        function onShowSettings() {
            showSettingsPage();
        }

        function onShowHome() {
            showHomePage();
        }

        function onRequestGoBack() {
            goBack();
        }

        function onAndroidAutoStarted() {
            // Hide QML UI when Android Auto projection starts
            mainWindow.visible = false;
        }

        function onAndroidAutoStopped() {
            // Show QML UI when Android Auto projection ends
            // Don't navigate — preserve whatever page was active before AA started
            mainWindow.visible = true;
        }
    }

    // Keyboard/remote focus sink. ApplicationWindow is a Window (not an Item),
    // so Keys attached properties must be attached to an Item. This one fills
    // the window, sits behind the content (z: -1) and never accepts mouse, but
    // holds active focus so it receives every key that Android Auto did not
    // consume (InputDevice returns false for those).
    Item {
        id: keySink
        anchors.fill: parent
        z: -1
        focus: true

        Keys.onPressed: {
            // Give the visible page a chance to consume the key first (settings
            // rows, sliders, lists). Pages without a remoteKey() fall through to
            // the dock navigation below.
            var page = stackView.currentItem;
            if (page && typeof page.remoteKey === "function" && page.remoteKey(event)) {
                event.accepted = true;
                return;
            }

            switch (event.key) {
            case Qt.Key_Left:
            case Qt.Key_Up:
                mainWindow.moveDockFocus(-1);
                event.accepted = true;
                break;

            case Qt.Key_Right:
            case Qt.Key_Down:
                mainWindow.moveDockFocus(1);
                event.accepted = true;
                break;

            case Qt.Key_Return:
            case Qt.Key_Enter:
                event.accepted = mainWindow.activateDockFocus();
                break;

            case Qt.Key_Home:
                mainWindow.showHomePage();
                event.accepted = true;
                break;

            case Qt.Key_Menu:
                mainWindow.showSettingsPage();
                event.accepted = true;
                break;

            case Qt.Key_VolumeUp:
            case Qt.Key_VolumeDown:
            case Qt.Key_VolumeMute:
                if (typeof backend !== "undefined") {
                    if (event.key === Qt.Key_VolumeUp) {
                        backend.volume = Math.min(100, backend.volume + 5);
                    } else if (event.key === Qt.Key_VolumeDown) {
                        backend.volume = Math.max(0, backend.volume - 5);
                    } else if (backend.volume > 0) {
                        mainWindow.volumeBeforeMute = backend.volume;
                        backend.volume = 0;
                    } else {
                        backend.volume = mainWindow.volumeBeforeMute > 0 ? mainWindow.volumeBeforeMute : 50;
                    }
                    volumeOverlay.show();
                }
                event.accepted = true;
                break;

            case Qt.Key_Escape:
            case Qt.Key_Back:
                if (stackView.depth > 1) {
                    stackView.pop();
                } else {
                    bottomDock.focusIndex = -1;
                }
                event.accepted = true;
                break;

            default:
                event.accepted = false;
                break;
            }
        }
    }
}
