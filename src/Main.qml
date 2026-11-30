import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1080
    height: 720
    minimumWidth: 640
    minimumHeight: 480
    visible: true
    title: (backend.dirty ? "● " : "") + backend.documentName + " — Omasheet"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property bool keysTaken: formula.activeFocus || help.opened || confirm.opened
    readonly property int cellW: 112
    readonly property int cellH: 30
    readonly property int headW: 52
    property string pendingAction: ""
    property bool waitingForSave: false
    property bool discardConfirmed: false
    property bool choosing: false

    function wash(alpha) {
        return theme.light ? Qt.rgba(0, 0, 0, alpha) : Qt.rgba(1, 1, 1, alpha)
    }

    function marked(source) {
        const i = source.indexOf("&")
        return i >= 0 && i + 1 < source.length ? source.charAt(i + 1).toUpperCase() : ""
    }

    function plain(source) {
        return source.replace("&", "")
    }

    function underlined(source) {
        const i = source.indexOf("&")
        if (i < 0 || i + 1 >= source.length)
            return source
        return source.slice(0, i) + "<u>" + source.slice(i + 1, i + 2) + "</u>" + source.slice(i + 2)
    }

    function commitPending() {
        if (backend.editing)
            backend.commit(formula.text)
    }

    function editCurrent() {
        formula.text = backend.rawText
        formula.forceActiveFocus()
        formula.cursorPosition = formula.length
        backend.setEditing(true)
    }

    function replaceEdit(seed) {
        formula.text = seed
        formula.forceActiveFocus()
        formula.cursorPosition = formula.length
        backend.setEditing(true)
    }

    function commitAndMove(dRow, dCol) {
        backend.commit(formula.text)
        backend.move(dRow, dCol)
        keys.forceActiveFocus()
    }

    function cancelEdit() {
        backend.setEditing(false)
        formula.text = backend.rawText
        keys.forceActiveFocus()
    }

    function reveal() {
        if (table.width < 40 || table.columns <= backend.currentColumn || table.rows <= backend.currentRow)
            return
        table.positionViewAtCell(Qt.point(backend.currentColumn, backend.currentRow), TableView.Contain)
    }

    function request(action) {
        commitPending()
        if (backend.dirty && !discardConfirmed) {
            pendingAction = action
            confirm.open()
            return
        }
        finish(action)
    }

    function finish(action) {
        const next = action
        pendingAction = ""
        if (next === "quit") {
            discardConfirmed = true
            Qt.quit()
        } else if (next === "new") {
            discardConfirmed = false
            backend.newSheet()
            formula.text = ""
            keys.forceActiveFocus()
        } else if (next === "open") {
            discardConfirmed = false
            filePicker.openSheet()
        }
    }

    function save() {
        commitPending()
        if (backend.ownsFile)
            backend.save()
        else
            filePicker.saveSheet(backend.suggestedSaveUrl)
    }

    function saveAs() {
        commitPending()
        filePicker.saveSheet(backend.suggestedSaveUrl)
    }

    function choose(choice) {
        choosing = true
        confirm.close()
        if (choice === "save") {
            if (!backend.ownsFile) {
                waitingForSave = true
                filePicker.saveSheet(backend.suggestedSaveUrl)
            } else if (backend.save()) {
                finish(pendingAction)
            }
        } else if (choice === "discard") {
            discardConfirmed = pendingAction === "quit"
            finish(pendingAction)
        } else {
            pendingAction = ""
            keys.forceActiveFocus()
        }
    }

    onClosing: function(close) {
        if (backend.dirty && !discardConfirmed) {
            close.accepted = false
            request("quit")
        }
    }

    Shortcut { sequence: "Up"; enabled: !win.keysTaken; onActivated: backend.move(-1, 0) }
    Shortcut { sequence: "Down"; enabled: !win.keysTaken; onActivated: backend.move(1, 0) }
    Shortcut { sequence: "Left"; enabled: !win.keysTaken; onActivated: backend.move(0, -1) }
    Shortcut { sequence: "Right"; enabled: !win.keysTaken; onActivated: backend.move(0, 1) }
    Shortcut { sequence: "Shift+Up"; enabled: !win.keysTaken; onActivated: backend.extend(-1, 0) }
    Shortcut { sequence: "Shift+Down"; enabled: !win.keysTaken; onActivated: backend.extend(1, 0) }
    Shortcut { sequence: "Shift+Left"; enabled: !win.keysTaken; onActivated: backend.extend(0, -1) }
    Shortcut { sequence: "Shift+Right"; enabled: !win.keysTaken; onActivated: backend.extend(0, 1) }
    Shortcut { sequence: "Ctrl+D"; enabled: !win.keysTaken; onActivated: backend.fillDown() }
    Shortcut { sequence: "Ctrl+R"; enabled: !win.keysTaken; onActivated: backend.fillRight() }
    Shortcut { sequence: "Ctrl+Shift+="; enabled: !win.keysTaken; onActivated: backend.insertRows() }
    Shortcut { sequence: "Ctrl+-"; enabled: !win.keysTaken; onActivated: backend.deleteRows() }
    Shortcut { sequence: "Ctrl+Alt+="; enabled: !win.keysTaken; onActivated: backend.insertColumns() }
    Shortcut { sequence: "Ctrl+Alt+-"; enabled: !win.keysTaken; onActivated: backend.deleteColumns() }
    Shortcut { sequence: "Return"; enabled: !win.keysTaken; onActivated: backend.move(1, 0) }
    Shortcut { sequence: "Enter"; enabled: !win.keysTaken; onActivated: backend.move(1, 0) }
    Shortcut { sequence: "Tab"; enabled: !win.keysTaken; onActivated: backend.move(0, 1) }
    Shortcut { sequence: "Shift+Tab"; enabled: !win.keysTaken; onActivated: backend.move(0, -1) }
    Shortcut { sequence: "Shift+Return"; enabled: !win.keysTaken; onActivated: backend.move(-1, 0) }
    Shortcut { sequence: "Space"; enabled: !win.keysTaken; onActivated: Qt.callLater(win.editCurrent) }
    Shortcut { sequence: "F2"; enabled: !win.keysTaken; onActivated: win.editCurrent() }
    Shortcut { sequence: "Escape"; enabled: formula.activeFocus; onActivated: win.cancelEdit() }
    Shortcut { sequence: "Delete"; enabled: !win.keysTaken; onActivated: backend.clearCurrent() }
    Shortcut { sequence: "Backspace"; enabled: !win.keysTaken; onActivated: backend.clearCurrent() }
    Shortcut { sequences: [StandardKey.Undo]; enabled: !win.keysTaken; onActivated: backend.undo() }
    Shortcut { sequences: [StandardKey.Redo]; enabled: !win.keysTaken; onActivated: backend.redo() }
    Shortcut { sequences: [StandardKey.Copy]; enabled: !win.keysTaken; onActivated: backend.copy() }
    Shortcut { sequences: [StandardKey.Cut]; enabled: !win.keysTaken; onActivated: backend.cut() }
    Shortcut { sequences: [StandardKey.Paste]; enabled: !win.keysTaken; onActivated: backend.paste() }
    Shortcut { sequences: [StandardKey.Save]; enabled: !confirm.opened; onActivated: win.save() }
    Shortcut { sequences: [StandardKey.SaveAs]; enabled: !confirm.opened; onActivated: win.saveAs() }
    Shortcut { sequences: [StandardKey.Open]; enabled: !win.keysTaken; onActivated: win.request("open") }
    Shortcut { sequences: [StandardKey.New]; enabled: !win.keysTaken; onActivated: win.request("new") }
    // A string, not StandardKey: the offscreen look compares Shortcut.sequence,
    // and on Linux Quit is Ctrl+Q.
    Shortcut { sequence: "Ctrl+Q"; enabled: !confirm.opened; onActivated: win.request("quit") }
    Shortcut { sequence: "Ctrl+Home"; enabled: !win.keysTaken; onActivated: backend.setCurrent(0, 0) }
    Shortcut { sequence: "Ctrl+A"; enabled: !win.keysTaken; onActivated: backend.selectAll() }
    Shortcut { sequence: "Ctrl+T"; enabled: !win.keysTaken; onActivated: backend.addSheet() }
    Shortcut { sequence: "Ctrl+Tab"; enabled: !win.keysTaken; onActivated: backend.setActiveSheet((backend.activeSheet + 1) % backend.sheetNames.length) }
    Shortcut { sequence: "Ctrl+Shift+Tab"; enabled: !win.keysTaken; onActivated: backend.setActiveSheet((backend.activeSheet + backend.sheetNames.length - 1) % backend.sheetNames.length) }
    Shortcut { sequence: "?"; enabled: !formula.activeFocus && !confirm.opened; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "F1"; enabled: !formula.activeFocus && !confirm.opened; onActivated: help.opened ? help.close() : help.open() }

    // Letter keys start a cell, so quit is Ctrl+Q rather than Q. The dialog's
    // own letters are shortcuts only while it is open.
    Shortcut { sequence: win.marked(qsTr("&Save")); enabled: confirm.opened; onActivated: win.choose("save") }
    Shortcut { sequence: "Alt+" + win.marked(qsTr("&Save")); enabled: confirm.opened; onActivated: win.choose("save") }
    Shortcut { sequence: win.marked(qsTr("&Discard")); enabled: confirm.opened; onActivated: win.choose("discard") }
    Shortcut { sequence: "Alt+" + win.marked(qsTr("&Discard")); enabled: confirm.opened; onActivated: win.choose("discard") }
    Shortcut { sequence: win.marked(qsTr("&Cancel")); enabled: confirm.opened; onActivated: win.choose("cancel") }
    Shortcut { sequence: "Alt+" + win.marked(qsTr("&Cancel")); enabled: confirm.opened; onActivated: win.choose("cancel") }

    Connections {
        target: backend
        function onCurrentChanged() {
            if (!backend.editing)
                formula.text = backend.rawText
            win.reveal()
        }
        function onRawTextChanged() {
            if (!backend.editing && !formula.activeFocus)
                formula.text = backend.rawText
        }
    }

    Connections {
        target: filePicker
        function onOpenSelected(url) {
            win.discardConfirmed = false
            backend.openUrl(url)
            formula.text = backend.rawText
            keys.forceActiveFocus()
        }
        function onSaveSelected(url) {
            if (!backend.saveUrl(url))
                return
            win.waitingForSave = false
            if (win.pendingAction.length > 0)
                win.finish(win.pendingAction)
        }
        function onCancelled() {
            win.waitingForSave = false
            win.pendingAction = ""
            keys.forceActiveFocus()
        }
        function onFailed(message) {
            backend.report(message)
            win.waitingForSave = false
            win.pendingAction = ""
        }
    }

    Item {
        id: keys
        objectName: "gridKeys"
        focus: true
        Keys.onPressed: function(event) {
            if (win.keysTaken || formula.activeFocus)
                return
            const text = event.text
            if (text.length !== 1)
                return
            if ((event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)) !== 0)
                return
            if (text === " " || text === "?")
                return
            win.replaceEdit(text)
            event.accepted = true
        }
    }

    Component.onCompleted: {
        formula.text = backend.rawText
        keys.forceActiveFocus()
        Qt.callLater(win.reveal)
    }

    // The formula bar and status follow the language. The grid does not:
    // A1 is a coordinate, and mirroring the columns puts A on the right
    // while the headers stay put.
    Item {
        anchors.fill: parent

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 56
                LayoutMirroring.enabled: win.rightToLeft
                LayoutMirroring.childrenInherit: true

            RowLayout {
                anchors.fill: parent
                anchors.margins: 10
                spacing: 8

                Rectangle {
                    Layout.preferredWidth: 76
                    Layout.preferredHeight: 36
                    radius: Math.min(4, theme.radius)
                    color: win.wash(0.08)
                    Label {
                        objectName: "address"
                        anchors.centerIn: parent
                        text: backend.address
                        color: theme.accent
                        font.bold: true
                        font.pixelSize: 14
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 36
                    radius: Math.min(4, theme.radius)
                    color: win.wash(0.05)
                    border.width: formula.activeFocus ? 2 : 1
                    border.color: formula.activeFocus ? theme.accent : win.wash(0.18)

                    Label {
                        anchors.fill: formula
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        visible: formula.text.length === 0 && !formula.activeFocus
                        text: qsTr("Value or =formula")
                        color: theme.colors.muted || theme.foreground
                        opacity: 0.75
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                        font.pixelSize: 14
                    }

                    TextInput {
                        id: formula
                        objectName: "formula"
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        verticalAlignment: Text.AlignVCenter
                        color: theme.foreground
                        selectionColor: theme.accent
                        selectedTextColor: theme.accentForeground
                        font.pixelSize: 14
                        clip: true
                        selectByMouse: true
                        onAccepted: win.commitAndMove(1, 0)
                        Keys.onTabPressed: function(event) { win.commitAndMove(0, 1); event.accepted = true }
                        Keys.onBacktabPressed: function(event) { win.commitAndMove(0, -1); event.accepted = true }
                        Keys.onEscapePressed: function(event) { win.cancelEdit(); event.accepted = true }
                    }
                }
            }
            }

            // The table is anchored, not a layout child. A TableView's implicit
            // width is its content, and a layout then gives it that width and
            // pushes the columns off the window.
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                // A coordinate grid. Mirroring is off even when the desktop is
                // right to left, so column A stays on the left.
                LayoutMirroring.enabled: false
                LayoutMirroring.childrenInherit: false

                Item {
                    id: rowHead
                    width: win.headW
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        height: win.cellH
                        color: win.wash(0.08)
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                win.commitPending()
                                backend.selectAll()
                                keys.forceActiveFocus()
                            }
                        }
                    }

                    Flickable {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.topMargin: win.cellH
                        anchors.bottom: parent.bottom
                        contentY: table.contentY
                        contentHeight: Math.max(backend.gridRows * win.cellH, table.contentHeight)
                        interactive: false
                        clip: true

                        Column {
                            Repeater {
                                model: backend.gridRows
                                delegate: Rectangle {
                                    required property int index
                                    objectName: index === 0 ? "rowHead0" : ""
                                    width: win.headW
                                    height: win.cellH
                                    readonly property bool current: index === backend.currentRow
                                    readonly property bool inSelection: index >= Math.min(backend.anchorRow, backend.currentRow)
                                            && index <= Math.max(backend.anchorRow, backend.currentRow)
                                            && backend.anchorColumn !== backend.currentColumn
                                    color: current ? theme.accent : inSelection ? (theme.colors.selection || win.wash(0.16)) : win.wash(0.06)
                                    Label {
                                        anchors.centerIn: parent
                                        text: index + 1
                                        font.pixelSize: 12
                                        color: current ? theme.accentForeground : theme.foreground
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: {
                                            win.commitPending()
                                            backend.selectRow(index)
                                            keys.forceActiveFocus()
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                Flickable {
                    id: colHead
                    anchors.left: rowHead.right
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: win.cellH
                    contentX: table.contentX
                    contentWidth: backend.viewEpoch >= 0 ? backend.gridWidth() : width
                    interactive: false
                    clip: true

                    Row {
                        Repeater {
                            model: backend.gridColumns
                            delegate: Rectangle {
                                required property int index
                                readonly property int epoch: backend.viewEpoch
                                width: epoch >= 0 ? backend.columnWidth(index) : win.cellW
                                height: win.cellH
                                readonly property bool current: index === backend.currentColumn
                                readonly property bool inSelection: index >= Math.min(backend.anchorColumn, backend.currentColumn)
                                        && index <= Math.max(backend.anchorColumn, backend.currentColumn)
                                        && backend.anchorRow !== backend.currentRow
                                color: current ? theme.accent : inSelection ? (theme.colors.selection || win.wash(0.16)) : win.wash(0.08)
                                Label {
                                    anchors.centerIn: parent
                                    text: backend.columnName(index)
                                    font.pixelSize: 12
                                    font.bold: true
                                    color: current ? theme.accentForeground : theme.foreground
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: {
                                        win.commitPending()
                                        backend.selectColumn(index)
                                        keys.forceActiveFocus()
                                    }
                                }
                            }
                        }
                    }
                }

                TableView {
                    id: table
                    objectName: "grid"
                    anchors.left: rowHead.right
                    anchors.right: parent.right
                    anchors.top: colHead.bottom
                    anchors.bottom: parent.bottom
                    implicitWidth: 0
                    implicitHeight: 0
                    clip: true
                    onWidthChanged: if (width > 40) win.reveal()
                        model: backend
                        reuseItems: true
                        columnWidthProvider: function(column) { return backend.viewEpoch >= 0 ? backend.columnWidth(column) : win.cellW }
                        rowHeightProvider: function(row) { return win.cellH }
                        delegate: Rectangle {
                            required property int row
                            required property int column
                            required property string display
                            required property bool numeric
                            required property bool fault

                            readonly property bool selected: row === backend.currentRow && column === backend.currentColumn
                            readonly property bool inSelection: row >= Math.min(backend.anchorRow, backend.currentRow)
                                    && row <= Math.max(backend.anchorRow, backend.currentRow)
                                    && column >= Math.min(backend.anchorColumn, backend.currentColumn)
                                    && column <= Math.max(backend.anchorColumn, backend.currentColumn)
                            readonly property bool editingThis: selected && backend.editing

                            color: selected ? theme.accent : inSelection ? (theme.colors.selection || win.wash(0.18)) : theme.background

                            Label {
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                verticalAlignment: Text.AlignVCenter
                                horizontalAlignment: numeric && !editingThis ? Text.AlignRight : Text.AlignLeft
                                elide: Text.ElideRight
                                font.pixelSize: 14
                                color: selected ? theme.accentForeground
                                                : fault ? (theme.colors.red || "#f7768e")
                                                        : theme.foreground
                                text: editingThis ? formula.text : display
                            }

                            Rectangle {
                                width: 1
                                height: parent.height
                                anchors.right: parent.right
                                color: selected ? theme.accent : win.wash(0.12)
                            }
                            Rectangle {
                                height: 1
                                width: parent.width
                                anchors.bottom: parent.bottom
                                color: selected ? theme.accent : win.wash(0.12)
                            }

                            MouseArea {
                                anchors.fill: parent
                                onClicked: function(mouse) {
                                    win.commitPending()
                                    if (mouse.modifiers & Qt.ShiftModifier)
                                        backend.extendTo(row, column)
                                    else
                                        backend.setCurrent(row, column)
                                    keys.forceActiveFocus()
                                }
                                onDoubleClicked: win.editCurrent()
                            }
                        }
                    }
                }

            Flickable {
                Layout.fillWidth: true
                Layout.preferredHeight: 32
                contentWidth: sheetTabs.width
                flickableDirection: Flickable.HorizontalFlick
                clip: true
                Row {
                    id: sheetTabs
                    spacing: 4
                    Repeater {
                        model: backend.sheetNames
                        delegate: Rectangle {
                            required property string modelData
                            required property int index
                            width: Math.max(72, tabLabel.implicitWidth + 20)
                            height: 28
                            radius: Math.min(4, theme.radius)
                            color: index === backend.activeSheet ? theme.accent : win.wash(0.08)
                            Label {
                                id: tabLabel
                                anchors.centerIn: parent
                                text: modelData
                                font.pixelSize: 12
                                color: index === backend.activeSheet ? theme.accentForeground : theme.foreground
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: backend.setActiveSheet(index)
                            }
                        }
                    }
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 28
                LayoutMirroring.enabled: win.rightToLeft
                LayoutMirroring.childrenInherit: true

                Rectangle {
                    anchors.fill: parent
                    color: win.wash(0.05)
                    Label {
                        objectName: "status"
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        verticalAlignment: Text.AlignVCenter
                        horizontalAlignment: Text.AlignLeft
                        elide: Text.ElideRight
                        font.pixelSize: 12
                        color: backend.statusIsError ? (theme.colors.red || "#f7768e") : (theme.colors.muted || theme.foreground)
                        text: backend.status
                    }
                }
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 22
        width: Math.min(564, win.width - 48)
        height: Math.min(helpColumn.implicitHeight + 48, win.height - 48)
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        enter: Transition {}
        exit: Transition {}
        Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.55) }
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection || win.wash(0.2)
            border.width: 1
            radius: theme.radius
        }

        contentItem: Flickable {
            clip: true
            contentWidth: width
            contentHeight: helpColumn.implicitHeight
            flickableDirection: Flickable.VerticalFlick

            ColumnLayout {
                id: helpColumn
                width: help.availableWidth
                spacing: 8
                LayoutMirroring.enabled: win.rightToLeft
                LayoutMirroring.childrenInherit: true

                Label {
                    text: qsTr("Shortcuts")
                    font.pixelSize: 18
                    font.bold: true
                    color: theme.foreground
                    bottomPadding: 4
                }

                Repeater {
                    model: [
                        { keys: "↑ ↓ ← →", action: qsTr("Move between cells") },
                        { keys: "Shift+↑ ↓ ← →", action: qsTr("Extend the selection") },
                        { keys: "Enter", action: qsTr("Move down") },
                        { keys: "Shift+Enter", action: qsTr("Move up") },
                        { keys: "Tab", action: qsTr("Move right") },
                        { keys: "Shift+Tab", action: qsTr("Move left") },
                        { keys: "Space", action: qsTr("Edit the cell") },
                        { keys: "F2", action: qsTr("Edit the cell") },
                        { keys: "Delete", action: qsTr("Clear the selection") },
                        { keys: "Ctrl+D", action: qsTr("Fill down") },
                        { keys: "Ctrl+R", action: qsTr("Fill right") },
                        { keys: "Ctrl+Shift+=", action: qsTr("Insert a row") },
                        { keys: "Ctrl+-", action: qsTr("Delete the selected rows") },
                        { keys: "Ctrl+Alt+=", action: qsTr("Insert a column") },
                        { keys: "Ctrl+Alt+-", action: qsTr("Delete the selected columns") },
                        { keys: "Escape", action: qsTr("Cancel editing") },
                        { keys: "Ctrl+Z", action: qsTr("Undo") },
                        { keys: "Ctrl+Shift+Z", action: qsTr("Redo") },
                        { keys: "Ctrl+C", action: qsTr("Copy") },
                        { keys: "Ctrl+X", action: qsTr("Cut") },
                        { keys: "Ctrl+V", action: qsTr("Paste") },
                        { keys: "Ctrl+S", action: qsTr("Save") },
                        { keys: "Ctrl+Shift+S", action: qsTr("Save as") },
                        { keys: "Ctrl+O", action: qsTr("Open") },
                        { keys: "Ctrl+N", action: qsTr("New sheet") },
                        { keys: "Ctrl+T", action: qsTr("Add a sheet") },
                        { keys: "Ctrl+Tab", action: qsTr("Next sheet") },
                        { keys: "Ctrl+Shift+Tab", action: qsTr("Previous sheet") },
                        { keys: "Ctrl+Home", action: qsTr("Go to A1") },
                        { keys: "Ctrl+A", action: qsTr("Select everything") },
                        { keys: qsTr("Header"), action: qsTr("Select the row or column") },
                        { keys: "?  F1", action: qsTr("Show or hide the shortcuts") },
                        { keys: "Ctrl+Q", action: qsTr("Quit") }
                    ]
                    delegate: RowLayout {
                        required property var modelData
                        spacing: 16
                        Layout.fillWidth: true
                        Label {
                            Layout.preferredWidth: 128
                            text: modelData.keys
                            color: theme.accent
                            font.bold: true
                            font.pixelSize: 13
                        }
                        Label {
                            Layout.fillWidth: true
                            text: modelData.action
                            wrapMode: Text.Wrap
                            color: theme.foreground
                            font.pixelSize: 13
                        }
                    }
                }
            }
        }
    }

    Popup {
        id: confirm
        objectName: "confirm"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 22
        width: Math.min(460, win.width - 48)
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        enter: Transition {}
        exit: Transition {}
        Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.55) }
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection || win.wash(0.2)
            border.width: 1
            radius: theme.radius
        }
        onOpened: saveButton.forceActiveFocus()
        onClosed: {
            if (!win.choosing && win.pendingAction.length > 0)
                win.pendingAction = ""
            win.choosing = false
        }

        contentItem: ColumnLayout {
            implicitWidth: 400
            spacing: 14
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                Layout.fillWidth: true
                text: qsTr("Save changes?")
                font.pixelSize: 18
                font.bold: true
                color: theme.foreground
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: theme.foreground
                text: win.pendingAction === "open"
                      ? qsTr("Save changes to %1 before opening another file?").arg(backend.documentName)
                      : qsTr("Save changes to %1 before closing?").arg(backend.documentName)
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: 8
                Button {
                    id: cancelButton
                    objectName: "cancelButton"
                    text: win.plain(qsTr("&Cancel"))
                    flat: true
                    Material.roundedScale: theme.radius
                    onClicked: win.choose("cancel")
                    contentItem: Label {
                        text: win.underlined(qsTr("&Cancel"))
                        textFormat: Text.StyledText
                        color: theme.foreground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                Button {
                    id: discardButton
                    objectName: "discardButton"
                    text: win.plain(qsTr("&Discard"))
                    flat: true
                    Material.roundedScale: theme.radius
                    onClicked: win.choose("discard")
                    contentItem: Label {
                        text: win.underlined(qsTr("&Discard"))
                        textFormat: Text.StyledText
                        color: theme.foreground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                Button {
                    id: saveButton
                    objectName: "saveButton"
                    text: win.plain(qsTr("&Save"))
                    highlighted: true
                    Material.roundedScale: theme.radius
                    onClicked: win.choose("save")
                    contentItem: Label {
                        text: win.underlined(qsTr("&Save"))
                        textFormat: Text.StyledText
                        color: theme.accentForeground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }
    }
}
