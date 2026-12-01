import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import "."
import "components"

// SettingsPage - Complete settings with all original tabs
// Left sidebar with categories, right panel with scrollable content

Item {
    id: root
    objectName: "settingsPage"

    property int selectedCategory: 0
    readonly property bool mirrored: typeof backend !== "undefined" && !backend.leftHandDrive
    property var baseCategories: ["General", "Video", "Audio", "Input", "Bluetooth", "WiFi", "System", "About"]
    // The Debug category only exists while debug mode is on, so the switch in
    // General really gates the diagnostics UI.
    property var categories: (typeof backend !== "undefined" && backend.debugMode)
                             ? baseCategories.concat(["Debug"])
                             : baseCategories

    // Turning debug mode off while sitting on its category shrinks the list.
    // Fall back to the last valid category instead of showing nothing.
    onCategoriesChanged: {
        if (selectedCategory >= categories.length)
            selectedCategory = categories.length - 1;
    }

    // --- Remote / keyboard navigation -------------------------------------
    // navZone: 0 = category sidebar, 1 = settings content.
    // navItems is rebuilt from the loaded category so navigation follows
    // whatever controls that category actually contains.
    property int navZone: 1
    property int navRow: 0
    property var navItems: []

    // A category change swaps the content; start at its first control instead
    // of keeping a row index that belonged to the previous category.
    onSelectedCategoryChanged: navRow = 0

    function collectNav(item, out) {
        if (!item)
            return;
        if (typeof item.remoteActivate === "function")
            out.push(item);
        var kids = item.children;
        if (!kids)
            return;
        for (var i = 0; i < kids.length; ++i)
            collectNav(kids[i], out);
    }

    function refreshNavItems() {
        var out = [];
        collectNav(contentLoader.item, out);
        navItems = out;
        if (navRow >= out.length)
            navRow = out.length - 1;
        if (navRow < 0)
            navRow = 0;
        applyNavFocus();
    }

    function applyNavFocus() {
        for (var i = 0; i < navItems.length; ++i) {
            if (navItems[i].remoteFocus !== undefined)
                navItems[i].remoteFocus = (navZone === 1 && i === navRow);
        }
    }

    function ensureNavVisible(item) {
        if (!item)
            return;
        var pos = item.mapToItem(contentLoader, 0, 0);
        var top = pos.y;
        var bottom = pos.y + item.height;
        var viewTop = contentFlickable.contentY;
        var viewBottom = viewTop + contentFlickable.height;
        if (top < viewTop)
            contentFlickable.contentY = Math.max(0, top - 8);
        else if (bottom > viewBottom)
            contentFlickable.contentY = Math.min(contentFlickable.contentHeight - contentFlickable.height, bottom - contentFlickable.height + 8);
    }

    function remoteMove(step) {
        if (navZone === 0) {
            var next = selectedCategory + step;
            if (next < 0)
                next = categories.length - 1;
            else if (next >= categories.length)
                next = 0;
            selectedCategory = next;
            return true;
        }
        if (navItems.length === 0)
            return true;
        var stride = navItems[navRow].navStride || 1;
        var target = navRow + step * stride;
        // A grid is two columns; when the step would leave the grid, fall back
        // to single-row movement so the list stays reachable.
        if (stride > 1 && (target < 0 || target >= navItems.length || (navItems[target].navStride || 1) !== stride))
            target = navRow + step;
        navRow = (target + navItems.length) % navItems.length;
        applyNavFocus();
        ensureNavVisible(navItems[navRow]);
        return true;
    }

    function navColumnOf(index) {
        var stride = navItems[index].navStride || 1;
        if (stride <= 1)
            return -1;
        var col = 0;
        for (var i = index - 1; i >= 0 && (navItems[i].navStride || 1) === stride; --i)
            col = (col + 1) % stride;
        return col;
    }

    // Move sideways inside the loaded category. Returns false when there is no
    // control to take the step, so the caller can decide about the sidebar.
    function contentStepLeft() {
        if (navItems.length === 0)
            return false;
        var item = navItems[navRow];
        if (typeof item.remoteAdjust === "function") {
            // Sliders are mirrored by Qt, so their visual direction flips;
            // dropdowns keep their logical order.
            var sliderMirrored = root.mirrored && item.mirrored === true;
            item.remoteAdjust(sliderMirrored ? 1 : -1);
            return true;
        }
        var col = navColumnOf(navRow);
        var stride = item.navStride || 1;
        if (root.mirrored) {
            // In a mirrored grid the first item is on the right, so the
            // visually left neighbour is the next logical column.
            if (col >= 0 && col < stride - 1 && navRow + 1 < navItems.length
                    && (navItems[navRow + 1].navStride || 1) === stride) {
                navRow += 1;
                applyNavFocus();
                ensureNavVisible(navItems[navRow]);
                return true;
            }
        } else if (col > 0) {
            navRow -= 1;
            applyNavFocus();
            ensureNavVisible(navItems[navRow]);
            return true;
        }
        return false;
    }

    function contentStepRight() {
        if (navItems.length === 0)
            return false;
        var item = navItems[navRow];
        if (typeof item.remoteAdjust === "function") {
            var sliderMirrored = root.mirrored && item.mirrored === true;
            item.remoteAdjust(sliderMirrored ? -1 : 1);
            return true;
        }
        var col = navColumnOf(navRow);
        var stride = item.navStride || 1;
        if (root.mirrored) {
            // Visually right is the previous logical column.
            if (col > 0) {
                navRow -= 1;
                applyNavFocus();
                ensureNavVisible(navItems[navRow]);
                return true;
            }
        } else if (col >= 0 && col < stride - 1 && navRow + 1 < navItems.length
                   && (navItems[navRow + 1].navStride || 1) === stride) {
            navRow += 1;
            applyNavFocus();
            ensureNavVisible(navItems[navRow]);
            return true;
        }
        return false;
    }

    function remoteLeft() {
        if (navZone === 0) {
            // Sidebar is on the left in LHD and on the right in RHD.
            if (root.mirrored) {
                navZone = 1;
                applyNavFocus();
                ensureNavVisible(navItems[navRow]);
            }
            return true;
        }
        if (contentStepLeft())
            return true;
        // In LHD the sidebar is the left neighbour of the content.
        if (!root.mirrored) {
            navZone = 0;
            applyNavFocus();
        }
        return true;
    }

    function remoteRight() {
        if (navZone === 0) {
            if (!root.mirrored) {
                navZone = 1;
                applyNavFocus();
                ensureNavVisible(navItems[navRow]);
            }
            return true;
        }
        if (contentStepRight())
            return true;
        // In RHD the sidebar is the right neighbour of the content.
        if (root.mirrored) {
            navZone = 0;
            applyNavFocus();
        }
        return true;
    }

    function remoteActivate() {
        if (navZone === 0) {
            navZone = 1;
            applyNavFocus();
            ensureNavVisible(navItems[navRow]);
            return true;
        }
        if (navItems.length > 0)
            navItems[navRow].remoteActivate();
        return true;
    }

    // Returns false for keys this page does not handle (volume, Home, Back),
    // so Main.qml can fall through to its global handling.
    function remoteKey(event) {
        // The passphrase pad is modal: while it is open every key belongs to
        // it, including Back (which cancels the dialog).
        if (wifiKeyboard.active)
            return wifiKeyboard.handleKey(event);
        switch (event.key) {
        case Qt.Key_Up:
            return remoteMove(-1);
        case Qt.Key_Down:
            return remoteMove(1);
        case Qt.Key_Left:
            return remoteLeft();
        case Qt.Key_Right:
            return remoteRight();
        case Qt.Key_Return:
        case Qt.Key_Enter:
            return remoteActivate();
        default:
            return false;
        }
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.settingsBackground
    }

    // Left sidebar
    Rectangle {
        id: sidebar
        width: Theme.sidebarWidth
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        color: Theme.settingsBackground

        Rectangle {
            anchors.right: parent.right
            width: 1
            height: parent.height
            color: Theme.dockBorderColor
        }

        Column {
            anchors.fill: parent
            anchors.topMargin: Theme.spacing
            spacing: 0

            Rectangle {
                width: parent.width
                height: 64
                color: returnMouseArea.pressed ? Qt.rgba(1, 1, 1, 0.1) : "transparent"

                Row {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.spacing
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 8

                    Text {
                        text: root.mirrored ? "›" : "‹" // This is NOT the keyboard "<". It is Alt+0139/0155
                        font.pixelSize: 48 // Make it larger than the text so it stands out
                        font.family: Theme.fontFamily
                        font.weight: Font.Thin
                        color: Theme.textPrimary

                        // This forces the arrow to center perfectly with the word "Return"
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.verticalCenterOffset: -4 // Slight lift because fonts usually render this glyph low
                    }

                    Text {
                        text: "Return"
                        font.pixelSize: Theme.fontSizeLarge
                        font.family: Theme.fontFamily
                        font.weight: Font.Normal
                        color: Theme.textPrimary
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }

                MouseArea {
                    id: returnMouseArea
                    anchors.fill: parent
                    onClicked: {
                        if (root.StackView.view)
                            root.StackView.view.pop();
                    }
                }
            }

            Item {
                width: 1
                height: 16
            }

            Repeater {
                model: root.categories

                Rectangle {
                    width: parent.width
                    height: 60
                    color: categoryMouseArea.pressed ? Qt.rgba(1, 1, 1, 0.18)
                           : (root.selectedCategory === index ? Qt.rgba(1, 1, 1, 0.1) : "transparent")
                    // Remote focus ring: shown while the arrow keys are driving
                    // the category sidebar instead of the settings rows.
                    border.width: root.navZone === 0 && root.selectedCategory === index ? 2 : 0
                    border.color: Theme.primaryColor

                    Behavior on color {
                        ColorAnimation {
                            duration: Theme.animFast
                            easing.type: Theme.animEasing
                        }
                    }

                    Rectangle {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: 4
                        height: parent.height * 0.6
                        color: root.selectedCategory === index ? Theme.primaryColor : "transparent"
                        radius: 2

                        Behavior on color {
                            ColorAnimation {
                                duration: Theme.animNormal
                                easing.type: Theme.animEasing
                            }
                        }
                    }

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing
                        anchors.verticalCenter: parent.verticalCenter
                        text: modelData
                        font.pixelSize: Theme.fontSizeLarge
                        font.family: Theme.fontFamily
                        font.weight: root.selectedCategory === index ? Font.Medium : Font.Light
                        color: Theme.textPrimary
                    }

                    MouseArea {
                        id: categoryMouseArea
                        anchors.fill: parent
                        onClicked: root.selectedCategory = index
                    }
                }
            }
        }
    }

    // Right content panel
    Item {
        id: contentPanel
        anchors.left: sidebar.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom

        Item {
            id: contentHeader
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.margins: Theme.spacing
            height: 56

            Text {
                id: headerTitle
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: root.categories[root.selectedCategory]
                font.pixelSize: Theme.fontSizeXLarge
                font.family: Theme.fontFamily
                font.weight: Font.Normal
                color: Theme.textPrimary
            }

            Text {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                // Keep clear of the title now that the body font is larger.
                width: Math.max(0, parent.width - headerTitle.width - Theme.spacing)
                horizontalAlignment: root.mirrored ? Text.AlignLeft : Text.AlignRight
                elide: Text.ElideRight
                text: {
                    var dateStr = typeof backend !== "undefined" ? backend.currentDate : "February 1, 2026";
                    var timeStr = typeof backend !== "undefined" ? backend.currentTime : "00:00";
                    var ampmStr = typeof backend !== "undefined" ? backend.amPm : "";
                    var dbgStr = typeof backend !== "undefined" ? backend.debugInfo : "";
                    var line = dateStr + " | " + timeStr;
                    if (ampmStr !== "")
                        line += " " + ampmStr;
                    if (dbgStr !== "")
                        line += "  |  " + dbgStr;
                    return line;
                }
                visible: !(typeof backend !== "undefined" && backend.notificationActive)
                font.pixelSize: Theme.fontSizeMedium
                font.family: Theme.fontFamily
                font.weight: Font.ExtraLight
                color: Theme.textPrimary
            }
        }

        Flickable {
            id: contentFlickable
            anchors.top: contentHeader.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: Theme.spacing
            anchors.topMargin: Theme.spacingSmall
            contentHeight: contentLoader.height
            clip: true

            // There is no page cue in this layout; without a bar it is
            // impossible to tell that a category has more rows below.
            ScrollBar.vertical: ScrollBar {
                width: 10
                policy: ScrollBar.AsNeeded
                background: Rectangle {
                    color: "transparent"
                }
                contentItem: Rectangle {
                    implicitWidth: 10
                    radius: 5
                    color: Theme.textSecondary
                    opacity: 0.55
                }
            }

            Loader {
                id: contentLoader
                // Leave the right-hand gutter to the scroll bar.
                width: parent.width - 12
                opacity: 1
                // Category contents differ in height and in which controls they
                // contain; rebuild the remote-navigation list whenever they swap.
                onItemChanged: {
                    root.refreshNavItems()
                    if (Theme.animationsEnabled) {
                        contentLoader.opacity = 0
                        contentFade.restart()
                    } else {
                        contentLoader.opacity = 1
                    }
                }
                // A short fade masks the instant component swap.
                NumberAnimation {
                    id: contentFade
                    target: contentLoader
                    property: "opacity"
                    from: 0
                    to: 1
                    duration: Theme.animSlow
                    easing.type: Theme.animEasing
                }
                sourceComponent: {
                    // Select by name: the Debug category appears and
                    // disappears, which shifts the numeric indexes.
                    switch (root.categories[root.selectedCategory]) {
                    case "General":
                        return generalContent;
                    case "Video":
                        return videoContent;
                    case "Audio":
                        return audioContent;
                    case "Input":
                        return inputContent;
                    case "Bluetooth":
                        return bluetoothContent;
                    case "WiFi":
                        return wifiContent;
                    case "System":
                        return systemContent;
                    case "Debug":
                        return debugContent;
                    case "About":
                        return aboutContent;
                    default:
                        return generalContent;
                    }
                }
            }
        }
    }

    // ========== GENERAL ==========
    Component {
        id: generalContent
        Column {
            spacing: Theme.spacingSmall
            width: parent.width

            SettingToggle {
                label: "24-Hour Time Format"
                checked: typeof backend !== "undefined" ? backend.use24HourFormat : true
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setUse24HourFormat(value);
                }
            }
            SettingToggle {
                label: "Show Cursor"
                checked: typeof backend !== "undefined" ? backend.showCursor : false
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setShowCursor(value);
                }
            }
            SettingToggle {
                label: "Debug Mode"
                checked: typeof backend !== "undefined" ? backend.debugMode : false
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setDebugMode(value);
                }
            }
            SettingToggle {
                label: "Performance Mode"
                checked: typeof backend !== "undefined" ? backend.performanceMode : false
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setPerformanceMode(value);
                }
            }
            Text {
                width: parent.width
                text: "Turns off the UI animations. Enable it if the interface feels sluggish."
                font.pixelSize: Theme.fontSizeSmall
                font.family: Theme.fontFamily
                color: Theme.textSecondary
            }

            Item {
                width: 1
                height: Theme.spacing
            }

            Text {
                text: "UI Layout"
                font.pixelSize: Theme.fontSizeSmall
                font.family: Theme.fontFamily
                color: Theme.textSecondary
            }
            Column {
                width: parent.width
                spacing: Theme.spacingSmall
                SettingRadio {
                    text: "LHD"
                    checked: typeof backend !== "undefined" ? backend.leftHandDrive : true
                    onClicked: {
                        if (typeof backend !== "undefined")
                            backend.setLeftHandDrive(true);
                    }
                }
                SettingRadio {
                    text: "RHD"
                    checked: typeof backend !== "undefined" ? !backend.leftHandDrive : false
                    onClicked: {
                        if (typeof backend !== "undefined")
                            backend.setLeftHandDrive(false);
                    }
                }
            }

            Text {
                text: "Driving side is sent to Android Auto and applied when it next connects."
                font.pixelSize: Theme.fontSizeSmall
                font.family: Theme.fontFamily
                color: Theme.textSecondary
            }

            Item {
                width: 1
                height: Theme.spacing
            }

            Text {
                text: "Notifications"
                font.pixelSize: Theme.fontSizeSmall
                font.family: Theme.fontFamily
                color: Theme.textSecondary
            }
            SettingToggle {
                label: "Bluetooth Connected / Disconnected"
                checked: typeof backend !== "undefined" ? backend.notifyBluetoothConnections : true
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setNotifyBluetoothConnections(value);
                }
            }
            SettingToggle {
                label: "Bluetooth Media Started / Paused"
                checked: typeof backend !== "undefined" ? backend.notifyBluetoothMedia : true
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setNotifyBluetoothMedia(value);
                }
            }
            SettingToggle {
                label: "USB Drive Inserted / Removed"
                checked: typeof backend !== "undefined" ? backend.notifyUsbDrives : true
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setNotifyUsbDrives(value);
                }
            }
            SettingToggle {
                label: "Android Auto Ended"
                checked: typeof backend !== "undefined" ? backend.notifyAndroidAuto : true
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setNotifyAndroidAuto(value);
                }
            }

            Text {
                text: "On-screen Duration: " + (typeof backend !== "undefined" ? backend.notificationDuration : 5) + " s"
                font.pixelSize: Theme.fontSizeSmall
                font.family: Theme.fontFamily
                color: Theme.textSecondary
            }
            RemoteSlider {
                id: notificationDurationSlider
                width: parent.width
                from: 2
                to: 15
                stepSize: 1
                value: typeof backend !== "undefined" ? backend.notificationDuration : 5
                onMoved: {
                    if (typeof backend !== "undefined")
                        backend.setNotificationDuration(Math.round(value));
                }
                onRemoteValueChanged: {
                    if (typeof backend !== "undefined")
                        backend.setNotificationDuration(Math.round(value));
                }
                Connections {
                    target: typeof backend !== "undefined" ? backend : null
                    function onSettingsChanged() {
                        notificationDurationSlider.value = backend.notificationDuration;
                    }
                }
            }

            SettingToggle {
                label: "Show Latest After Android Auto"
                checked: typeof backend !== "undefined" ? backend.notifyQueueDuringAndroidAuto : false
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setNotifyQueueDuringAndroidAuto(value);
                }
            }

            SettingButton {
                width: parent.width
                label: "Test Notification"
                onClicked: {
                    if (typeof backend !== "undefined")
                        backend.testNotification();
                }
            }
        }
    }

    // ========== VIDEO ==========
    Component {
        id: videoContent
        Column {
            spacing: Theme.spacingSmall
            width: parent.width

            Text {
                text: "Resolution"
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.textSecondary
            }
            Column {
                width: parent.width
                spacing: Theme.spacingSmall
                SettingRadio {
                    text: "480p"
                    checked: typeof backend !== "undefined" && backend.videoResolution === "800x480"
                    onClicked: {
                        if (typeof backend !== "undefined")
                            backend.setVideoResolution("800x480");
                    }
                }
                SettingRadio {
                    text: "720p"
                    checked: typeof backend !== "undefined" && backend.videoResolution === "1280x720"
                    onClicked: {
                        if (typeof backend !== "undefined")
                            backend.setVideoResolution("1280x720");
                    }
                }
                SettingRadio {
                    text: "1080p"
                    checked: typeof backend !== "undefined" && backend.videoResolution === "1920x1080"
                    onClicked: {
                        if (typeof backend !== "undefined")
                            backend.setVideoResolution("1920x1080");
                    }
                }
            }

            Item {
                width: 1
                height: Theme.spacing
            }

            Text {
                text: "Frame Rate"
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.textSecondary
            }
            Column {
                width: parent.width
                spacing: Theme.spacingSmall
                SettingRadio {
                    text: "30 FPS"
                    checked: typeof backend !== "undefined" && backend.videoFPS === 30
                    onClicked: {
                        if (typeof backend !== "undefined")
                            backend.setVideoFPS(30);
                    }
                }
                SettingRadio {
                    text: "60 FPS"
                    checked: typeof backend !== "undefined" && backend.videoFPS === 60
                    onClicked: {
                        if (typeof backend !== "undefined")
                            backend.setVideoFPS(60);
                    }
                }
            }

            Item {
                width: 1
                height: Theme.spacing
            }

            Text {
                text: "Screen DPI: " + (typeof backend !== "undefined" ? backend.screenDPI : 160)
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.textSecondary
            }
            RemoteSlider {
                id: screenDPISlider
                width: parent.width
                from: 100
                to: 300
                stepSize: 10
                value: typeof backend !== "undefined" ? backend.screenDPI : 160
                onMoved: {
                    if (typeof backend !== "undefined")
                        backend.setScreenDPI(value);
                }
                onRemoteValueChanged: {
                    if (typeof backend !== "undefined")
                        backend.setScreenDPI(value);
                }
                // Re-sync when the value changes elsewhere (e.g. Reset), which
                // also repairs the binding broken by the assignments above.
                Connections {
                    target: typeof backend !== "undefined" ? backend : null
                    function onSettingsChanged() {
                        screenDPISlider.value = backend.screenDPI;
                    }
                }
            }
        }
    }

    // ========== AUDIO ==========
    Component {
        id: audioContent
        Column {
            spacing: Theme.spacingSmall
            width: parent.width

            Text {
                text: "Output Device"
                font.pixelSize: Theme.fontSizeSmall
                font.family: Theme.fontFamily
                color: Theme.textSecondary
            }
            Rectangle {
                property bool remoteFocus: false

                // A popup is awkward with a d-pad, so Left/Right steps through
                // the device list in place.
                function remoteAdjust(delta) {
                    if (typeof backend === "undefined")
                        return;
                    var list = backend.audioOutputDevices;
                    if (!list || list.length === 0)
                        return;
                    var i = list.indexOf(backend.audioOutputDevice);
                    if (i < 0)
                        i = 0;
                    i = (i + delta + list.length) % list.length;
                    backend.setAudioOutputDevice(list[i]);
                }

                function remoteActivate() {
                    remoteAdjust(1);
                }

                width: parent.width
                height: 72
                radius: 8
                color: Qt.rgba(1, 1, 1, 0.1)
                border.width: remoteFocus ? 2 : 1
                border.color: remoteFocus ? Theme.primaryColor : Qt.rgba(1, 1, 1, 0.2)

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    text: typeof backend !== "undefined" ? backend.audioOutputDevice : "Default"
                    font.pixelSize: Theme.fontSizeSmall
                    font.family: Theme.fontFamily
                    color: Theme.textPrimary
                }
                Text {
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    text: "▼"
                    font.pixelSize: 18
                    color: Theme.textSecondary
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: outputDeviceMenu.open()
                }

                // Dropdown menu
                Popup {
                    id: outputDeviceMenu
                    y: parent.height + 2
                    width: parent.width
                    padding: 0
                    background: Rectangle {
                        color: "#1A1F2E"
                        radius: 8
                        border.width: 1
                        border.color: Qt.rgba(1, 1, 1, 0.2)
                    }
                    contentItem: Column {
                        Repeater {
                            model: typeof backend !== "undefined" ? backend.audioOutputDevices : ["Default"]
                            Rectangle {
                                width: outputDeviceMenu.width
                                height: 64
                                color: odMouseArea.pressed ? Qt.rgba(1, 1, 1, 0.15) : "transparent"
                                Text {
                                    anchors.left: parent.left
                                    anchors.leftMargin: 12
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: modelData
                                    font.pixelSize: Theme.fontSizeSmall
                                    font.family: Theme.fontFamily
                                    color: Theme.textPrimary
                                }
                                MouseArea {
                                    id: odMouseArea
                                    anchors.fill: parent
                                    onClicked: {
                                        if (typeof backend !== "undefined")
                                            backend.setAudioOutputDevice(modelData);
                                        outputDeviceMenu.close();
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Item {
                width: 1
                height: Theme.spacingSmall
            }

            Text {
                text: "Input Device"
                font.pixelSize: Theme.fontSizeSmall
                font.family: Theme.fontFamily
                color: Theme.textSecondary
            }
            Rectangle {
                property bool remoteFocus: false

                function remoteAdjust(delta) {
                    if (typeof backend === "undefined")
                        return;
                    var list = backend.audioInputDevices;
                    if (!list || list.length === 0)
                        return;
                    var i = list.indexOf(backend.audioInputDevice);
                    if (i < 0)
                        i = 0;
                    i = (i + delta + list.length) % list.length;
                    backend.setAudioInputDevice(list[i]);
                }

                function remoteActivate() {
                    remoteAdjust(1);
                }

                width: parent.width
                height: 72
                radius: 8
                color: Qt.rgba(1, 1, 1, 0.1)
                border.width: remoteFocus ? 2 : 1
                border.color: remoteFocus ? Theme.primaryColor : Qt.rgba(1, 1, 1, 0.2)

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    text: typeof backend !== "undefined" ? backend.audioInputDevice : "Default"
                    font.pixelSize: Theme.fontSizeSmall
                    font.family: Theme.fontFamily
                    color: Theme.textPrimary
                }
                Text {
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    text: "▼"
                    font.pixelSize: 18
                    color: Theme.textSecondary
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: inputDeviceMenu.open()
                }

                Popup {
                    id: inputDeviceMenu
                    y: parent.height + 2
                    width: parent.width
                    padding: 0
                    background: Rectangle {
                        color: "#1A1F2E"
                        radius: 8
                        border.width: 1
                        border.color: Qt.rgba(1, 1, 1, 0.2)
                    }
                    contentItem: Column {
                        Repeater {
                            model: typeof backend !== "undefined" ? backend.audioInputDevices : ["Default"]
                            Rectangle {
                                width: inputDeviceMenu.width
                                height: 64
                                color: idMouseArea.pressed ? Qt.rgba(1, 1, 1, 0.15) : "transparent"
                                Text {
                                    anchors.left: parent.left
                                    anchors.leftMargin: 12
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: modelData
                                    font.pixelSize: Theme.fontSizeSmall
                                    font.family: Theme.fontFamily
                                    color: Theme.textPrimary
                                }
                                MouseArea {
                                    id: idMouseArea
                                    anchors.fill: parent
                                    onClicked: {
                                        if (typeof backend !== "undefined")
                                            backend.setAudioInputDevice(modelData);
                                        inputDeviceMenu.close();
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Item {
                width: 1
                height: Theme.spacing
            }

            Text {
                text: "Volume: " + (typeof backend !== "undefined" ? backend.volume : 80) + "%"
                font.pixelSize: Theme.fontSizeSmall
                font.family: Theme.fontFamily
                color: Theme.textSecondary
            }
            RemoteSlider {
                id: volumeSliderSetting
                width: parent.width
                from: 0
                to: 100
                stepSize: 1
                value: typeof backend !== "undefined" ? backend.volume : 80
                // onMoved fires only on user interaction; onValueChanged would
                // also fire during initial binding evaluation.
                onMoved: {
                    if (typeof backend !== "undefined")
                        backend.setVolume(Math.round(value));
                }
                // Left/Right on the remote drive the slider without a drag.
                onRemoteValueChanged: {
                    if (typeof backend !== "undefined")
                        backend.setVolume(Math.round(value));
                }
                // Keep the visual in sync when volume is changed elsewhere
                // (dock button, remote keys, overlay slider).
                Connections {
                    target: typeof backend !== "undefined" ? backend : null
                    function onVolumeChanged() {
                        volumeSliderSetting.value = backend.volume;
                    }
                }
            }

            Item {
                width: 1
                height: Theme.spacing
            }

            Text {
                text: "Audio Channels"
                font.pixelSize: Theme.fontSizeMedium
                font.family: Theme.fontFamily
                font.bold: true
                color: Theme.textPrimary
            }
            SettingToggle {
                label: "Music Channel"
                checked: typeof backend !== "undefined" ? backend.musicChannelEnabled : true
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setMusicChannelEnabled(value);
                }
            }
            SettingToggle {
                label: "Guidance/Speech Channel"
                checked: typeof backend !== "undefined" ? backend.guidanceChannelEnabled : true
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setGuidanceChannelEnabled(value);
                }
            }
            SettingToggle {
                label: "Telephony Channel"
                checked: typeof backend !== "undefined" ? backend.telephonyChannelEnabled : true
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setTelephonyChannelEnabled(value);
                }
            }
        }
    }

    // ========== INPUT ==========
    Component {
        id: inputContent
        Column {
            spacing: Theme.spacingSmall
            width: parent.width

            SettingToggle {
                label: "Enable Touchscreen"
                checked: typeof backend !== "undefined" ? backend.touchscreenEnabled : true
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setTouchscreenEnabled(value);
                }
            }
            SettingToggle {
                label: "Player Button Control"
                checked: typeof backend !== "undefined" ? backend.playerButtonControl : false
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setPlayerButtonControl(value);
                }
            }

            Item {
                width: 1
                height: Theme.spacing
            }

            Text {
                text: "Button Codes"
                font.pixelSize: Theme.fontSizeMedium
                font.bold: true
                color: Theme.textPrimary
            }

            GridLayout {
                columns: 2
                columnSpacing: Theme.spacing
                rowSpacing: 4
                width: parent.width

                SettingToggle {
                    label: "Play"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("media_play") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("media_play", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Pause"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("media_pause") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("media_pause", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Play/Pause Toggle"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("media_play_pause") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("media_play_pause", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Next Track"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("media_next") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("media_next", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Previous Track"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("media_previous") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("media_previous", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Home"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("home") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("home", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Phone"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("call") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("call", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Call End"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("endcall") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("endcall", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Voice Command"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("search") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("search", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Navigation"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("navigation") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("navigation", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Back"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("back") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("back", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Enter"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("enter") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("enter", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Left"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("left") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("left", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Right"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("right") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("right", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Up"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("up") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("up", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Down"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("down") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("down", value);
                    }
                    Layout.fillWidth: true
                }
                SettingToggle {
                    label: "Scroll Wheel"
                    navStride: 2
                    checked: typeof backend !== "undefined" && backend.enabledButtonCodes.indexOf("rotary") !== -1
                    onToggled: function (value) {
                        if (typeof backend !== "undefined")
                            backend.setButtonCodeEnabled("rotary", value);
                    }
                    Layout.fillWidth: true
                }
            }
        }
    }

    // ========== BLUETOOTH ==========
    Component {
        id: bluetoothContent
        Column {
            id: bluetoothColumn
            spacing: Theme.spacingSmall
            width: parent.width

            // "Forget" needs two taps: removing a bond is not undoable, and
            // the stock remote has no long-press handling.
            property string pendingForget: ""
            property bool unpairArmed: false

            Timer {
                id: forgetReset
                interval: 4000
                onTriggered: bluetoothColumn.pendingForget = ""
            }

            Timer {
                id: unpairReset
                interval: 4000
                onTriggered: bluetoothColumn.unpairArmed = false
            }

            // Paired/discovered rows appear and disappear at runtime, so the
            // remote-navigation list has to be rebuilt when that happens.
            Connections {
                target: backend
                function onBluetoothChanged() {
                    root.refreshNavItems();
                }
            }

            function toggleConnection(device) {
                if (typeof backend === "undefined" || !backend.bluetoothPowered)
                    return;
                if (device.connected)
                    backend.disconnectBluetoothDevice(device.address);
                else
                    backend.connectBluetoothDevice(device.address);
            }

            Text {
                text: "ADAPTER"
                font.pixelSize: Theme.fontSizeXSmall
                font.family: Theme.fontFamily
                font.weight: Font.Medium
                font.letterSpacing: 2
                color: Theme.textSecondary
            }

            SettingToggle {
                label: "Bluetooth"
                checked: typeof backend !== "undefined" ? backend.bluetoothPowered : false
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setBluetoothPowered(value);
                }
            }

            // The stock remote has no keyboard, so the name cycles through a
            // short list instead of opening a text field.
            Rectangle {
                id: nameRow
                property bool remoteFocus: false
                readonly property var presets: ["OpenAuto", "OpenAuto Car", "OpenAuto Head Unit", "RK3229 Auto"]

                function remoteAdjust(delta) {
                    var list = presets;
                    var current = (typeof backend !== "undefined") ? backend.bluetoothName : "";
                    var idx = list.indexOf(current);
                    if (idx < 0)
                        idx = 0;
                    idx = (idx + delta + list.length) % list.length;
                    if (typeof backend !== "undefined")
                        backend.setBluetoothAdapterName(list[idx]);
                }

                function remoteActivate() {
                    remoteAdjust(1);
                }

                width: parent.width
                height: 68
                radius: 6
                color: nameMouseArea.pressed ? Qt.rgba(1, 1, 1, 0.18)
                       : (remoteFocus ? Qt.rgba(1, 1, 1, 0.12) : "transparent")
                border.width: remoteFocus ? 2 : 0
                border.color: Theme.primaryColor
                opacity: (typeof backend !== "undefined" && backend.bluetoothPowered) ? 1.0 : 0.5

                Text {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: "Device Name"
                    font.pixelSize: Theme.fontSizeSmall
                    font.family: Theme.fontFamily
                    font.weight: Font.Light
                    color: Theme.textPrimary
                }

                Row {
                    anchors.right: parent.right
                    anchors.rightMargin: 4
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 10

                    Text {
                        text: typeof backend !== "undefined" ? backend.bluetoothName : "OpenAuto"
                        font.pixelSize: Theme.fontSizeSmall
                        font.family: Theme.fontFamily
                        font.weight: Font.Light
                        color: Theme.textPrimary
                    }

                    Text {
                        // Advertises that left/right (or tap) cycles the name.
                        text: "‹ ›"
                        font.pixelSize: Theme.fontSizeMedium
                        color: Theme.primaryColor
                    }
                }

                MouseArea {
                    id: nameMouseArea
                    anchors.fill: parent
                    onClicked: {
                        if (typeof backend !== "undefined" && backend.bluetoothPowered)
                            nameRow.remoteAdjust(1);
                    }
                }
            }

            SettingRow {
                label: "Adapter Address"
                value: typeof backend !== "undefined" ? backend.bluetoothAddress : "N/A"
            }

            SettingToggle {
                label: "Discoverable"
                checked: typeof backend !== "undefined" ? backend.bluetoothDiscoverable : false
                enabled: typeof backend !== "undefined" && backend.bluetoothPowered
                opacity: enabled ? 1.0 : 0.45
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setBluetoothDiscoverable(value);
                }
            }

            SettingToggle {
                label: "Pairable"
                checked: typeof backend !== "undefined" ? backend.bluetoothPairable : false
                enabled: typeof backend !== "undefined" && backend.bluetoothPowered
                opacity: enabled ? 1.0 : 0.45
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setBluetoothPairable(value);
                }
            }

            // Result of the last action ("Paired with…", "Scan stopped", …).
            Text {
                width: parent.width
                visible: text !== ""
                text: typeof backend !== "undefined" ? backend.bluetoothStatusMessage : ""
                font.pixelSize: Theme.fontSizeXSmall
                font.family: Theme.fontFamily
                color: Theme.textSecondary
                elide: Text.ElideRight
            }

            Item {
                width: 1
                height: Theme.spacingSmall
            }

            Row {
                width: parent.width
                spacing: Theme.spacingSmall

                Text {
                    text: "PAIRED DEVICES"
                    font.pixelSize: Theme.fontSizeXSmall
                    font.family: Theme.fontFamily
                    font.weight: Font.Medium
                    font.letterSpacing: 2
                    color: Theme.textSecondary
                }

                Text {
                    text: typeof backend !== "undefined" ? "(" + backend.bluetoothPairedDevices.length + ")" : ""
                    font.pixelSize: Theme.fontSizeXSmall
                    font.family: Theme.fontFamily
                    color: Theme.textSecondary
                }
            }

            Text {
                width: parent.width
                visible: typeof backend !== "undefined" && backend.bluetoothPairedDevices.length === 0
                text: (typeof backend !== "undefined" && backend.bluetoothAvailable)
                      ? "No paired devices yet. Pair from your phone's Bluetooth menu."
                      : "Bluetooth adapter not available."
                font.pixelSize: Theme.fontSizeSmall
                font.family: Theme.fontFamily
                font.weight: Font.Light
                color: Theme.textSecondary
            }

            Repeater {
                model: typeof backend !== "undefined" ? backend.bluetoothPairedDevices : []

                delegate: Rectangle {
                    id: pairedRow
                    property var device: modelData
                    width: bluetoothColumn.width
                    height: 80
                    radius: 6
                    color: Qt.rgba(1, 1, 1, 0.03)

                    Rectangle {
                        anchors.left: parent.left
                        anchors.leftMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        width: 12
                        height: 12
                        radius: 6
                        color: pairedRow.device.connected ? Theme.successColor : Theme.textSecondary
                    }

                    Column {
                        anchors.left: parent.left
                        anchors.leftMargin: 36
                        anchors.right: pairedButtons.left
                        anchors.rightMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2

                        Text {
                            width: parent.width
                            text: pairedRow.device.name
                            font.pixelSize: Theme.fontSizeMedium
                            font.family: Theme.fontFamily
                            font.weight: Font.Normal
                            color: Theme.textPrimary
                            elide: Text.ElideRight
                        }

                        Text {
                            width: parent.width
                            text: pairedRow.device.address
                            font.pixelSize: Theme.fontSizeXSmall
                            font.family: Theme.fontFamily
                            color: pairedRow.device.connected ? Theme.successColor : Theme.textSecondary
                            elide: Text.ElideRight
                        }
                    }

                    Row {
                        id: pairedButtons
                        anchors.right: parent.right
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 8

                        SettingButton {
                            width: 140
                            height: 56
                            label: pairedRow.device.connected ? "Disconnect" : "Connect"
                            enabled: typeof backend !== "undefined" && backend.bluetoothPowered
                            onClicked: bluetoothColumn.toggleConnection(pairedRow.device)
                        }

                        SettingButton {
                            width: 140
                            height: 56
                            label: bluetoothColumn.pendingForget === pairedRow.device.address ? "Confirm?" : "Forget"
                            destructive: true
                            enabled: typeof backend !== "undefined" && backend.bluetoothPowered
                            onClicked: {
                                if (typeof backend === "undefined")
                                    return;
                                if (bluetoothColumn.pendingForget === pairedRow.device.address) {
                                    backend.removeBluetoothDevice(pairedRow.device.address);
                                    bluetoothColumn.pendingForget = "";
                                } else {
                                    bluetoothColumn.pendingForget = pairedRow.device.address;
                                    forgetReset.restart();
                                }
                            }
                        }
                    }
                }
            }

            SettingButton {
                width: bluetoothColumn.width
                label: bluetoothColumn.unpairArmed ? "Confirm Unpair All" : "Unpair All"
                destructive: true
                enabled: typeof backend !== "undefined" && backend.bluetoothPowered
                         && backend.bluetoothPairedDevices.length > 0
                onClicked: {
                    if (typeof backend === "undefined")
                        return;
                    if (bluetoothColumn.unpairArmed) {
                        backend.unpairAll();
                        bluetoothColumn.unpairArmed = false;
                    } else {
                        bluetoothColumn.unpairArmed = true;
                        unpairReset.restart();
                    }
                }
            }
        }
    }

    // ========== WIFI ==========
    Component {
        id: wifiContent
        Column {
            id: wifiColumn
            spacing: Theme.spacingSmall
            width: parent.width

            // "Forget" needs two taps, same as Bluetooth: deleting a profile
            // loses the stored passphrase.
            property string pendingForget: ""

            readonly property bool wifiReady: typeof wifi !== "undefined" && wifi.available
            readonly property bool wifiOn: wifiReady && wifi.enabled

            Timer {
                id: wifiForgetReset
                interval: 4000
                onTriggered: wifiColumn.pendingForget = ""
            }

            // Rows appear and disappear with the scan, so the remote list has
            // to follow the model instead of the other way round.
            Connections {
                target: typeof wifi !== "undefined" ? wifi : null
                function onNetworksChanged() {
                    root.refreshNavItems();
                }
            }

            function signalText(strength) {
                if (strength < 0)
                    return "out of range";
                if (strength >= 75)
                    return "strong";
                if (strength >= 50)
                    return "good";
                if (strength >= 25)
                    return "fair";
                return "weak";
            }

            function networkDetail(network) {
                if (network.active)
                    return "Connected";
                if (!network.inRange)
                    return network.saved ? "Saved \u00b7 out of range" : "out of range";
                var security = network.secured ? network.security : "Open";
                var detail = security + " \u00b7 " + signalText(network.signal);
                if (network.saved)
                    detail += " \u00b7 Saved";
                return detail;
            }

            function connectNetwork(network) {
                if (typeof wifi === "undefined" || !wifiOn || wifi.busy)
                    return;
                if (network.active) {
                    wifi.disconnectNetwork();
                } else if (network.saved) {
                    wifi.connectSaved(network.ssid);
                } else if (!network.secured) {
                    wifi.connectTo(network.ssid, "", "");
                } else {
                    wifiKeyboard.targetSSID = network.ssid;
                    wifiKeyboard.targetSecurity = network.security;
                    wifiKeyboard.open("", "Password for " + network.ssid,
                                      "Network key, at least 8 characters");
                }
            }

            Text {
                text: "WIFI ADAPTER"
                font.pixelSize: Theme.fontSizeXSmall
                font.family: Theme.fontFamily
                font.weight: Font.Medium
                font.letterSpacing: 2
                color: Theme.textSecondary
            }

            SettingToggle {
                label: "WiFi"
                checked: wifiColumn.wifiReady ? wifi.enabled : false
                enabled: wifiColumn.wifiReady && !(wifi.busy)
                opacity: enabled ? 1.0 : 0.45
                onToggled: function (value) {
                    if (typeof wifi !== "undefined")
                        wifi.setEnabled(value);
                }
            }

            SettingToggle {
                label: "Enable Wireless Projection"
                checked: typeof backend !== "undefined" ? backend.wirelessProjectionEnabled : true
                onToggled: function (value) {
                    if (typeof backend !== "undefined")
                        backend.setWirelessProjectionEnabled(value);
                }
            }

            SettingRow {
                label: "Status"
                value: {
                    if (typeof wifi === "undefined")
                        return "Unavailable";
                    if (!wifi.available)
                        return "No WiFi device";
                    if (!wifi.enabled)
                        return "Off";
                    if (wifi.connected)
                        return "Connected to " + wifi.connectedSSID;
                    return wifi.scanning ? "Scanning..." : "Not connected";
                }
                valueColor: (typeof wifi !== "undefined" && wifi.connected)
                            ? Theme.successColor : Theme.textSecondary
            }

            SettingRow {
                label: "IP Address"
                value: (typeof wifi !== "undefined" && wifi.ipAddress !== "")
                       ? wifi.ipAddress : "N/A"
            }

            Text {
                width: parent.width
                visible: text !== ""
                text: typeof wifi !== "undefined" ? wifi.statusMessage : ""
                font.pixelSize: Theme.fontSizeXSmall
                font.family: Theme.fontFamily
                color: Theme.textSecondary
                elide: Text.ElideRight
            }

            Row {
                width: parent.width
                spacing: Theme.spacingSmall

                SettingButton {
                    width: (parent.width - parent.spacing) / 2
                    label: wifiColumn.wifiReady && wifi.scanning ? "Scanning..." : "Scan"
                    enabled: wifiColumn.wifiOn && !(wifi.busy)
                    onClicked: {
                        if (typeof wifi !== "undefined")
                            wifi.scan();
                    }
                }

                SettingButton {
                    width: (parent.width - parent.spacing) / 2
                    label: "Hidden Network"
                    enabled: wifiColumn.wifiOn && !(wifi.busy)
                    onClicked: root.beginHiddenNetwork()
                }
            }

            Item {
                width: 1
                height: Theme.spacingSmall
            }

            Row {
                width: parent.width
                spacing: Theme.spacingSmall

                Text {
                    text: "NETWORKS"
                    font.pixelSize: Theme.fontSizeXSmall
                    font.family: Theme.fontFamily
                    font.weight: Font.Medium
                    font.letterSpacing: 2
                    color: Theme.textSecondary
                }

                Text {
                    text: typeof wifi !== "undefined" ? "(" + wifi.networks.length + ")" : ""
                    font.pixelSize: Theme.fontSizeXSmall
                    font.family: Theme.fontFamily
                    color: Theme.textSecondary
                }
            }

            Text {
                width: parent.width
                visible: typeof wifi !== "undefined" && wifi.networks.length === 0
                text: {
                    if (typeof wifi === "undefined" || !wifi.available)
                        return "WiFi adapter not available.";
                    if (!wifi.enabled)
                        return "Turn WiFi on to look for networks.";
                    return wifi.scanning ? "Scanning for networks..."
                                         : "No networks found. Press Scan to try again.";
                }
                font.pixelSize: Theme.fontSizeSmall
                font.family: Theme.fontFamily
                font.weight: Font.Light
                color: Theme.textSecondary
            }

            Repeater {
                model: typeof wifi !== "undefined" ? wifi.networks : []

                delegate: Rectangle {
                    id: wifiRow
                    property var network: modelData
                    width: wifiColumn.width
                    height: 80
                    radius: 6
                    color: Qt.rgba(1, 1, 1, network.active ? 0.08 : 0.03)

                    Rectangle {
                        anchors.left: parent.left
                        anchors.leftMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        width: 12
                        height: 12
                        radius: 6
                        color: wifiRow.network.active ? Theme.successColor
                               : (wifiRow.network.inRange ? Theme.textSecondary
                                                          : Qt.rgba(1, 1, 1, 0.15))
                    }

                    Column {
                        anchors.left: parent.left
                        anchors.leftMargin: 36
                        anchors.right: wifiRowButtons.left
                        anchors.rightMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2

                        Text {
                            width: parent.width
                            text: wifiRow.network.ssid
                            font.pixelSize: Theme.fontSizeMedium
                            font.family: Theme.fontFamily
                            font.weight: Font.Normal
                            color: wifiRow.network.inRange ? Theme.textPrimary
                                                           : Theme.textSecondary
                            elide: Text.ElideRight
                        }

                        Text {
                            width: parent.width
                            text: wifiColumn.networkDetail(wifiRow.network)
                            font.pixelSize: Theme.fontSizeXSmall
                            font.family: Theme.fontFamily
                            color: wifiRow.network.active ? Theme.successColor
                                                          : Theme.textSecondary
                            elide: Text.ElideRight
                        }
                    }

                    Row {
                        id: wifiRowButtons
                        anchors.right: parent.right
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 8

                        SettingButton {
                            width: 150
                            height: 56
                            label: wifiRow.network.active ? "Disconnect" : "Connect"
                            enabled: wifiColumn.wifiOn && !(wifi.busy)
                            onClicked: wifiColumn.connectNetwork(wifiRow.network)
                        }

                        SettingButton {
                            width: 130
                            height: 56
                            label: wifiColumn.pendingForget === wifiRow.network.ssid ? "Confirm?" : "Forget"
                            destructive: true
                            enabled: wifiRow.network.saved && wifiColumn.wifiOn && !(wifi.busy)
                            onClicked: {
                                if (typeof wifi === "undefined")
                                    return;
                                if (wifiColumn.pendingForget === wifiRow.network.ssid) {
                                    wifi.forget(wifiRow.network.ssid);
                                    wifiColumn.pendingForget = "";
                                } else {
                                    wifiColumn.pendingForget = wifiRow.network.ssid;
                                    wifiForgetReset.restart();
                                }
                            }
                        }
                    }
                }
            }

            Item {
                width: 1
                height: Theme.spacing
            }
        }
    }

    // ========== SYSTEM ==========
    Component {
        id: systemContent
        Column {
            spacing: Theme.spacingSmall
            width: parent.width

            SettingRow {
                label: "Free Memory"
                value: typeof backend !== "undefined" ? backend.freeMemory : "N/A"
            }
            SettingRow {
                label: "CPU Frequency"
                value: typeof backend !== "undefined" ? backend.cpuFrequency : "N/A"
            }
            SettingRow {
                label: "CPU Temperature"
                value: typeof backend !== "undefined" ? backend.cpuTemperature : "N/A"
            }

            Item {
                width: 1
                height: Theme.spacing
            }

            // Save/Reset keep their colours and pairing but fill the content
            // row so they are easy to hit from the driver's seat.
            Row {
                width: parent.width
                spacing: Theme.spacing

                Rectangle {
                    property bool remoteFocus: false

                    function remoteActivate() {
                        if (typeof backend !== "undefined")
                            backend.saveSettings();
                    }

                    width: (parent.width - parent.spacing) / 2
                    height: 72
                    radius: Theme.buttonRadius
                    color: saveMouseArea.pressed ? Qt.darker("#2A5F8F", 1.2) : "#2A5F8F"
                    border.width: remoteFocus ? 2 : 0
                    border.color: Theme.primaryColor

                    Text {
                        anchors.centerIn: parent
                        text: "Save"
                        font.pixelSize: Theme.fontSizeMedium
                        font.family: Theme.fontFamily
                        color: "#FFFFFF"
                    }

                    MouseArea {
                        id: saveMouseArea
                        anchors.fill: parent
                        onClicked: {
                            if (typeof backend !== "undefined")
                                backend.saveSettings();
                        }
                    }
                }

                Rectangle {
                    property bool remoteFocus: false

                    function remoteActivate() {
                        if (typeof backend !== "undefined")
                            backend.resetSettings();
                    }

                    width: (parent.width - parent.spacing) / 2
                    height: 72
                    radius: Theme.buttonRadius
                    color: resetMouseArea.pressed ? Qt.darker("#3A3A4A", 1.2) : "#3A3A4A"
                    border.width: remoteFocus ? 2 : 0
                    border.color: Theme.primaryColor

                    Text {
                        anchors.centerIn: parent
                        text: "Reset"
                        font.pixelSize: Theme.fontSizeMedium
                        font.family: Theme.fontFamily
                        color: "#FFFFFF"
                    }

                    MouseArea {
                        id: resetMouseArea
                        anchors.fill: parent
                        onClicked: {
                            if (typeof backend !== "undefined")
                                backend.resetSettings();
                        }
                    }
                }
            }
        }
    }

    // ========== DEBUG ==========
    // Only reachable while Debug Mode is enabled (see categories above).
    // Everything here is a pull snapshot: refreshDiagnostics() reads sysfs,
    // procfs, Qt and the live managers once, and the model stays still while
    // the user scrolls through it.
    Component {
        id: debugContent
        Column {
            spacing: Theme.spacingSmall
            width: parent.width

            // Pull a fresh snapshot when the category opens; the values are
            // deliberately not rebuilt by the 5-second system timer.
            Component.onCompleted: {
                if (typeof backend !== "undefined")
                    backend.refreshDiagnostics();
            }

            Text {
                width: parent.width
                wrapMode: Text.WordWrap
                text: "Diagnostic snapshot for this device. Press Refresh after changing hardware, storage or network."
                font.pixelSize: Theme.fontSizeXSmall
                font.family: Theme.fontFamily
                color: Theme.textSecondary
            }

            SettingButton {
                label: "Refresh"
                onClicked: {
                    if (typeof backend !== "undefined") {
                        backend.refreshDiagnostics();
                        // The model resets when the snapshot is replaced, so
                        // rebuild the remote-navigation list from the new
                        // delegates instead of keeping stale references.
                        root.refreshNavItems();
                    }
                }
            }

            Item {
                width: 1
                height: Theme.spacingSmall
            }

            // Live counters. They are outside the snapshot model on purpose:
            // updating two labels must not reset the Flickable or the remote
            // focus list every second.
            Item {
                id: liveFpsItem
                width: parent.width
                height: liveFpsBody.height
                property bool remoteFocus: false

                function remoteActivate() {}

                Rectangle {
                    anchors.fill: parent
                    radius: Theme.cardRadius
                    color: liveFpsItem.remoteFocus ? Qt.rgba(1, 1, 1, 0.06) : "transparent"
                    border.width: liveFpsItem.remoteFocus ? 2 : 0
                    border.color: Theme.primaryColor
                }

                Column {
                    id: liveFpsBody
                    width: parent.width
                    spacing: 0

                    Text {
                        width: parent.width
                        bottomPadding: Theme.spacingSmall
                        text: "Live"
                        font.pixelSize: Theme.fontSizeSmall
                        font.family: Theme.fontFamily
                        font.bold: true
                        color: Theme.primaryColor
                    }

                    SettingRow {
                        label: "UI FPS"
                        value: (typeof backend !== "undefined" ? backend.uiFps : 0) + " fps"
                    }
                    SettingRow {
                        label: "AA FPS"
                        value: (typeof backend !== "undefined" ? backend.aaFps : 0) + " fps"
                    }
                }
            }

            Repeater {
                model: typeof backend !== "undefined" ? backend.diagnosticItems : []

                // A new snapshot replaces the delegates; recollect them so the
                // IR focus list never points at destroyed items.
                onCountChanged: root.refreshNavItems()

                // Each entry is a remote-navigation stop so a long snapshot can
                // be scrolled with the IR remote. Entries are read-only, so
                // activating one deliberately does nothing.
                delegate: Item {
                    id: diagItem
                    width: parent.width
                    height: diagBody.height
                    property bool remoteFocus: false

                    function remoteActivate() {}

                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.cardRadius
                        color: diagItem.remoteFocus ? Qt.rgba(1, 1, 1, 0.06) : "transparent"
                        border.width: diagItem.remoteFocus ? 2 : 0
                        border.color: Theme.primaryColor
                    }

                    Column {
                        id: diagBody
                        width: parent.width
                        spacing: 0

                        // Section heading.
                        Text {
                            visible: modelData.kind === "header"
                            width: parent.width
                            topPadding: index === 0 ? 0 : Theme.spacing
                            bottomPadding: Theme.spacingSmall
                            text: modelData.text || ""
                            font.pixelSize: Theme.fontSizeSmall
                            font.family: Theme.fontFamily
                            font.bold: true
                            color: Theme.primaryColor
                        }

                        // Label / value pair.
                        SettingRow {
                            visible: modelData.kind === "row"
                            label: modelData.label || ""
                            value: modelData.value || "N/A"
                        }

                        // Multi-line block for lists, paths and cmdline output.
                        Rectangle {
                            visible: modelData.kind === "note"
                            width: parent.width
                            height: noteLabel.height + noteValue.height + Theme.spacingSmall * 2
                            radius: Theme.cardRadius
                            color: Qt.rgba(1, 1, 1, 0.04)

                            Text {
                                id: noteLabel
                                x: Theme.spacingSmall
                                y: Theme.spacingSmall
                                text: modelData.label || ""
                                font.pixelSize: Theme.fontSizeXSmall
                                font.family: Theme.fontFamily
                                color: Theme.textSecondary
                            }

                            Text {
                                id: noteValue
                                x: Theme.spacingSmall
                                y: noteLabel.height + Theme.spacingSmall
                                width: parent.width - Theme.spacingSmall * 2
                                text: modelData.text || "N/A"
                                wrapMode: Text.WrapAnywhere
                                font.pixelSize: Theme.fontSizeXSmall
                                font.family: Theme.fontFamily
                                color: Theme.textPrimary
                            }
                        }
                    }
                }
            }
        }
    }

    // ========== ABOUT ==========
    Component {
        id: aboutContent
        Column {
            spacing: Theme.spacingSmall
            width: parent.width

            Text {
                text: "OpenAuto"
                font.pixelSize: Theme.fontSizeXLarge
                font.bold: true
                color: Theme.textPrimary
            }
            Text {
                text: "for RK3229 Armbian"
                font.pixelSize: Theme.fontSizeMedium
                color: Theme.textSecondary
            }

            Item {
                width: 1
                height: Theme.spacing
            }

            SettingRow {
                label: "Version"
                value: typeof backend !== "undefined" ? backend.versionString : "0.0.0"
            }
            SettingRow {
                label: "Build Date"
                value: typeof backend !== "undefined" ? backend.buildDate : "Unknown"
            }
            SettingRow {
                label: "Qt Version"
                value: typeof backend !== "undefined" ? backend.qtVersion : "5.15"
            }
            SettingRow {
                label: "Devs, Contributors"
                value: "f1x.studio, Opencardev, Harleythetech, ilmich, jock"
            }

            Item {
                width: 1
                height: Theme.spacingLarge
            }

            Text {
                text: "Based on f1x.studio OpenAuto Modified for RK3229 SoC"
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.textSecondary
                lineHeight: 1.4
            }
        }
    }

    // Passphrase entry for the WiFi page. Declared at the page root so it
    // covers the sidebar and the scrolling content instead of scrolling with
    // them.
    //
    // A hidden network needs two prompts (SSID, then key), so the dialog uses
    // a tiny state machine: 0 = none, 1 = collecting the SSID, 2 = key.
    property int wifiDialogStep: 0
    property string pendingHiddenSSID: ""

    function beginHiddenNetwork() {
        if (typeof wifi === "undefined")
            return;
        pendingHiddenSSID = "";
        wifiDialogStep = 1;
        wifiKeyboard.open("", "Hidden network name (SSID)",
                          "Type the exact SSID, including capitals");
    }

    OnScreenKeyboard {
        id: wifiKeyboard
        anchors.fill: parent
        property string targetSSID: ""
        property string targetSecurity: ""

        onAccepted: function (value) {
            if (typeof wifi === "undefined")
                return;
            if (root.wifiDialogStep === 1) {
                if (value === "")
                    return;
                root.pendingHiddenSSID = value;
                root.wifiDialogStep = 2;
                wifiKeyboard.open("", "Password for " + value,
                                  "Leave empty for an open network");
                return;
            }
            if (root.wifiDialogStep === 2) {
                root.wifiDialogStep = 0;
                wifi.connectHidden(root.pendingHiddenSSID, value);
                root.pendingHiddenSSID = "";
                return;
            }
            if (targetSSID === "")
                return;
            wifi.connectTo(targetSSID, value, targetSecurity);
            targetSSID = "";
            targetSecurity = "";
        }
        onCancelled: {
            targetSSID = "";
            targetSecurity = "";
            root.wifiDialogStep = 0;
            root.pendingHiddenSSID = "";
        }
    }

    // ========== Reusable Components ==========

    component SettingRow: Rectangle {
        property string label: ""
        property string value: ""
        property color valueColor: Theme.textPrimary

        width: parent.width
        height: 64
        color: "transparent"

        Text {
            id: rowLabel
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            text: label
            font.pixelSize: Theme.fontSizeSmall
            font.family: Theme.fontFamily
            font.weight: Font.Light
            color: Theme.textPrimary
        }

        Text {
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            // Long values (device addresses, paths) must not run under the label.
            width: Math.max(0, parent.width - rowLabel.width - 24)
            horizontalAlignment: Text.AlignRight
            elide: Text.ElideRight
            text: value
            font.pixelSize: Theme.fontSizeSmall
            font.family: Theme.fontFamily
            font.weight: Font.Light
            color: valueColor
        }
    }

    component SettingToggle: Rectangle {
        property string label: ""
        property bool checked: false
        property bool remoteFocus: false
        property int navStride: 1
        signal toggled(bool value)

        // Do not assign `checked` here: most call sites bind it to a backend
        // property, and a local write would permanently break that binding.
        // The emitted signal lets the backend update the property, which
        // notifies settingsChanged and refreshes the binding.
        function remoteActivate() {
            if (enabled)
                toggled(!checked);
        }

        width: parent.width
        height: 68
        color: !enabled ? "transparent"
               : (toggleMouseArea.pressed ? Qt.rgba(1, 1, 1, 0.18)
                  : (remoteFocus ? Qt.rgba(1, 1, 1, 0.12) : "transparent"))
        radius: 6
        border.width: remoteFocus ? 2 : 0
        border.color: Theme.primaryColor

        Behavior on color {
            ColorAnimation {
                duration: Theme.animFast
                easing.type: Theme.animEasing
            }
        }

        // Whole-row click target (covers label + switch)
        MouseArea {
            id: toggleMouseArea
            anchors.fill: parent
            onClicked: {
                if (enabled)
                    toggled(!checked);
            }
        }

        Text {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            text: label
            font.pixelSize: Theme.fontSizeSmall
            font.family: Theme.fontFamily
            font.weight: Font.Light
            color: Theme.textPrimary
        }

        Rectangle {
            anchors.right: parent.right
            anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            width: 60
            height: 32
            radius: 16
            color: checked ? Theme.primaryColor : Qt.rgba(1, 1, 1, 0.2)

            Behavior on color {
                ColorAnimation {
                    duration: Theme.animNormal
                    easing.type: Theme.animEasing
                }
            }

            Rectangle {
                // Mirror the knob too: manual x is not touched by
                // LayoutMirroring, and the Row/anchors around it are.
                x: (checked !== root.mirrored) ? parent.width - width - 3 : 3
                anchors.verticalCenter: parent.verticalCenter
                width: 26
                height: 26
                radius: 13
                color: "#FFFFFF"

                Behavior on x {
                    NumberAnimation {
                        duration: Theme.animNormal
                        easing.type: Theme.animEasing
                    }
                }
            }
            // No MouseArea here — parent Rectangle handles all clicks
        }
    }

    component SettingRadio: Rectangle {
        property string text: ""
        property bool checked: false
        property bool remoteFocus: false
        signal clicked

        function remoteActivate() {
            clicked();
        }

        width: parent.width
        height: 64
        radius: 32
        color: checked ? (radioMouseArea.pressed ? Qt.darker(Theme.primaryColor, 1.15) : Theme.primaryColor)
                       : Qt.rgba(1, 1, 1, radioMouseArea.pressed ? 0.22 : 0.1)
        border.width: remoteFocus ? 2 : 1
        border.color: remoteFocus ? Theme.primaryColor : (checked ? Theme.primaryColor : Qt.rgba(1, 1, 1, 0.2))

        scale: radioMouseArea.pressed ? 0.98 : 1.0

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

        Text {
            id: radioText
            anchors.centerIn: parent
            text: parent.text
            font.pixelSize: Theme.fontSizeSmall
            font.family: Theme.fontFamily
            font.weight: Font.Normal
            color: Theme.textPrimary
        }

        MouseArea {
            id: radioMouseArea
            anchors.fill: parent
            onClicked: parent.clicked()
        }
    }

    // Compact action button used by the Bluetooth device lists. Width is set by
    // the call site so "Confirm Forget" can grow without clipping.
    component SettingButton: Rectangle {
        id: settingButton
        property string label: ""
        property bool destructive: false
        property bool remoteFocus: false
        signal clicked

        function remoteActivate() {
            if (enabled)
                clicked();
        }

        width: Math.max(140, buttonLabel.implicitWidth + 48)
        height: 60
        radius: Theme.buttonRadius
        color: !enabled ? Qt.rgba(1, 1, 1, 0.03)
               : (buttonMouseArea.pressed ? Qt.rgba(1, 1, 1, 0.18) : Qt.rgba(1, 1, 1, 0.08))
        border.width: remoteFocus ? 2 : 1
        border.color: remoteFocus ? Theme.primaryColor
                      : (destructive ? Theme.dangerColor : Qt.rgba(1, 1, 1, 0.12))
        opacity: enabled ? 1.0 : 0.45

        scale: enabled && buttonMouseArea.pressed ? 0.98 : 1.0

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

        Text {
            id: buttonLabel
            anchors.centerIn: parent
            text: settingButton.label
            font.pixelSize: Theme.fontSizeSmall
            font.family: Theme.fontFamily
            font.weight: Font.Medium
            color: settingButton.destructive ? Theme.dangerColor : Theme.textPrimary
        }

        MouseArea {
            id: buttonMouseArea
            anchors.fill: parent
            onClicked: {
                if (settingButton.enabled)
                    settingButton.clicked();
            }
        }
    }

    // Slider the remote can drive with Left/Right. Assigning `value` from QML
    // does not emit Slider.moved, so remote changes are reported separately and
    // the call sites keep onMoved for pointer drags.
    component RemoteSlider: Slider {
        id: remoteSlider
        property bool remoteFocus: false
        signal remoteValueChanged(real value)

        function remoteAdjust(delta) {
            var step = remoteSlider.stepSize > 0 ? remoteSlider.stepSize : 1;
            var next = Math.max(remoteSlider.from, Math.min(remoteSlider.to, remoteSlider.value + delta * step));
            if (next !== remoteSlider.value) {
                remoteSlider.value = next;
                remoteSlider.remoteValueChanged(next);
            }
        }

        function remoteActivate() {
        }

        Rectangle {
            anchors.fill: parent
            anchors.margins: -6
            radius: 8
            color: "transparent"
            border.width: 2
            border.color: Theme.primaryColor
            visible: remoteSlider.remoteFocus
        }
    }
}
