import QtQuick 2.15
import ".."

// OnScreenKeyboard - modal character pad for the head unit.
//
// The stock remote only has a d-pad and there is no virtual keyboard package on
// the image, so entering a WiFi passphrase needs its own grid. The component is
// driven either by touch (every key is a MouseArea) or by the remote, through
// handleKey() called from the page that owns it.

Item {
    id: keyboard

    property string prompt: ""
    property string text: ""
    property string hint: ""
    property bool shifted: false
    property bool symbols: false

    // Focus position. row === rows.length addresses the action row.
    property int row: 0
    property int col: 0

    readonly property var letterRows: [
        ["q", "w", "e", "r", "t", "y", "u", "i", "o", "p"],
        ["a", "s", "d", "f", "g", "h", "j", "k", "l", "\u21E7"],
        ["z", "x", "c", "v", "b", "n", "m", "\u232B", "_", "-"]
    ]
    readonly property var symbolRows: [
        ["1", "2", "3", "4", "5", "6", "7", "8", "9", "0"],
        ["-", "_", ".", "@", "#", "$", "%", "&", "+", "="],
        [":", ";", ",", "!", "?", "/", "*", "(", ")", "'"],
        ["\"", "<", ">", "|", "~", "^", "[", "]", "{", "}"]
    ]
    readonly property var rows: symbols ? symbolRows : letterRows

    // Index into the action row.
    readonly property var actions: symbols
                                    ? ["ABC", "\u232B", "Space", "Cancel", "Connect"]
                                    : ["\u21E7", "123", "\u232B", "Space", "Cancel", "Connect"]

    signal accepted(string value)
    signal cancelled()

    // `active` gates remote input the moment the pad starts closing, while
    // `visible` stays true until its fade-out reaches zero.
    property bool active: false

    visible: opacity > 0
    opacity: 0
    z: 300

    Behavior on opacity {
        NumberAnimation {
            duration: Theme.animNormal
            easing.type: Theme.animEasing
        }
    }

    function open(initialText, promptText, hintText) {
        text = initialText || "";
        prompt = promptText || "";
        hint = hintText || "";
        shifted = false;
        symbols = false;
        row = 0;
        col = 0;
        active = true;
        opacity = 1;
    }

    function close() {
        active = false;
        opacity = 0;
    }

    function charLabel(character) {
        if (shifted && character.length === 1 && character.toLowerCase() !== character.toUpperCase())
            return character.toUpperCase();
        return character;
    }

    function appendCharacter(character) {
        text += (shifted ? character.toUpperCase() : character);
        // Shift is one-shot: a passphrase rarely has several capitals in a row.
        shifted = false;
    }

    function activate() {
        if (row < rows.length) {
            appendCharacter(rows[row][col]);
            return;
        }
        switch (actions[col]) {
        case "\u21E7":
            shifted = !shifted;
            break;
        case "123":
            setSymbols(true);
            break;
        case "ABC":
            setSymbols(false);
            break;
        case "\u232B":
            text = text.substring(0, Math.max(0, text.length - 1));
            break;
        case "Space":
            text += " ";
            break;
        case "Cancel":
            cancel();
            break;
        case "Connect":
            accept();
            break;
        }
    }

    function setSymbols(enabled) {
        symbols = enabled;
        shifted = false;
        row = Math.min(row, rows.length - 1);
        col = Math.min(col, rows[row].length - 1);
    }

    function accept() {
        var value = text;
        close();
        accepted(value);
    }

    function cancel() {
        close();
        cancelled();
    }

    function moveRow(delta) {
        var maxRow = rows.length;  // the action row
        var next = row + delta;
        if (next < 0)
            next = 0;
        if (next > maxRow)
            next = maxRow;
        row = next;
        col = Math.min(col, row < rows.length ? rows[row].length - 1
                                              : actions.length - 1);
    }

    function moveColumn(delta) {
        var length = row < rows.length ? rows[row].length : actions.length;
        col = (col + delta + length) % length;
    }

    function handleKey(event) {
        switch (event.key) {
        case Qt.Key_Up:
            moveRow(-1);
            return true;
        case Qt.Key_Down:
            moveRow(1);
            return true;
        case Qt.Key_Left:
            moveColumn(-1);
            return true;
        case Qt.Key_Right:
            moveColumn(1);
            return true;
        case Qt.Key_Return:
        case Qt.Key_Enter:
            activate();
            return true;
        case Qt.Key_Backspace:
            text = text.substring(0, Math.max(0, text.length - 1));
            return true;
        case Qt.Key_Escape:
        case Qt.Key_Back:
            cancel();
            return true;
        default:
            // A real keyboard (desktop / development) types straight in.
            if (event.text && event.text.length === 1
                    && event.text.charCodeAt(0) >= 32) {
                text += event.text;
                return true;
            }
            return true;
        }
    }

    // Dim the page behind the pad and swallow stray taps.
    Rectangle {
        anchors.fill: parent
        color: Qt.rgba(0, 0, 0, 0.72)
        MouseArea {
            anchors.fill: parent
        }
    }

    Rectangle {
        id: panel
        anchors.centerIn: parent
        width: 780
        height: panelColumn.height + 40
        radius: 16
        color: "#141A28"
        border.width: 1
        border.color: Qt.rgba(1, 1, 1, 0.18)

        Column {
            id: panelColumn
            anchors.top: parent.top
            anchors.topMargin: 20
            anchors.horizontalCenter: parent.horizontalCenter
            width: parent.width - 40
            spacing: 12

            Text {
                width: parent.width
                text: keyboard.prompt
                font.pixelSize: Theme.fontSizeSmall
                font.family: Theme.fontFamily
                font.weight: Font.Medium
                color: Theme.textPrimary
                elide: Text.ElideRight
            }

            Rectangle {
                width: parent.width
                height: 52
                radius: 8
                color: Qt.rgba(1, 1, 1, 0.08)
                border.width: keyboard.row < keyboard.rows.length ? 1 : 2
                border.color: Theme.primaryColor
                opacity: keyboard.row < keyboard.rows.length ? 0.75 : 1.0

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 12
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    // Keep the caret end visible while the passphrase grows.
                    text: keyboard.text + "|"
                    horizontalAlignment: Text.AlignLeft
                    elide: Text.ElideLeft
                    font.pixelSize: Theme.fontSizeSmall
                    font.family: Theme.fontFamily
                    color: Theme.textPrimary
                }
            }

            // Character grid: fixed ten columns keeps the row/column maths
            // trivial for the d-pad.
            Grid {
                columns: 10
                columnSpacing: 6
                rowSpacing: 6

                Repeater {
                    model: keyboard.rows.length * 10

                    Rectangle {
                        property int gridRow: Math.floor(index / 10)
                        property int gridCol: index % 10
                        property string character: (gridCol < keyboard.rows[gridRow].length)
                                                   ? keyboard.rows[gridRow][gridCol] : ""
                        property bool focused: keyboard.row === gridRow && keyboard.col === gridCol

                        visible: character !== ""
                        width: 66
                        height: 50
                        radius: 8
                        color: keyArea.pressed ? Qt.rgba(1, 1, 1, 0.28)
                               : (focused ? Theme.primaryColor : Qt.rgba(1, 1, 1, 0.1))
                        border.width: focused ? 2 : 0
                        border.color: "#FFFFFF"

                        Text {
                            anchors.centerIn: parent
                            text: keyboard.charLabel(character)
                            font.pixelSize: character === "\u21E7" || character === "\u232B"
                                            ? 24 : Theme.fontSizeSmall
                            font.family: Theme.fontFamily
                            color: Theme.textPrimary
                        }

                        MouseArea {
                            id: keyArea
                            anchors.fill: parent
                            onClicked: {
                                keyboard.row = gridRow;
                                keyboard.col = gridCol;
                                keyboard.activate();
                            }
                        }
                    }
                }
            }

            Row {
                spacing: 6

                Repeater {
                    model: keyboard.actions.length

                    Rectangle {
                        property bool focused: keyboard.row === keyboard.rows.length
                                               && keyboard.col === index
                        property bool destructive: {
                            var label = keyboard.actions[index];
                            return label === "Cancel";
                        }

                        width: 118
                        height: 50
                        radius: 8
                        color: actionArea.pressed ? Qt.rgba(1, 1, 1, 0.28)
                               : (focused ? Theme.primaryColor
                                          : (destructive ? Qt.rgba(0.8, 0.2, 0.2, 0.35)
                                                         : Qt.rgba(1, 1, 1, 0.1)))
                        border.width: focused ? 2 : 0
                        border.color: "#FFFFFF"

                        Text {
                            anchors.centerIn: parent
                            text: keyboard.actions[index]
                            font.pixelSize: Theme.fontSizeXSmall
                            font.family: Theme.fontFamily
                            color: Theme.textPrimary
                        }

                        MouseArea {
                            id: actionArea
                            anchors.fill: parent
                            onClicked: {
                                keyboard.row = keyboard.rows.length;
                                keyboard.col = index;
                                keyboard.activate();
                            }
                        }
                    }
                }
            }

            Text {
                width: parent.width
                visible: keyboard.hint !== ""
                text: keyboard.hint
                font.pixelSize: Theme.fontSizeXSmall
                font.family: Theme.fontFamily
                color: Theme.textSecondary
                elide: Text.ElideRight
            }
        }
    }
}
