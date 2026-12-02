import QtCore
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
    readonly property bool keysTaken: formula.activeFocus || help.opened || confirm.opened || findField.activeFocus
            || formatPopup.opened || chart.opened || deleteSheet.opened || renamingSheet >= 0
    readonly property int cellW: 112
    readonly property int cellH: 30
    readonly property int headW: 52
    readonly property int frozenH: backend.freezeRows * cellH
    readonly property int frozenW: {
        const epoch = backend.viewEpoch
        let width = 0
        const count = Math.min(backend.freezeColumns, backend.gridColumns)
        for (let column = 0; column < count; ++column)
            width += backend.columnWidth(column)
        return epoch >= 0 ? width : 0
    }
    // Off until asked for. The choice is kept, so the next open stays as you left it.
    Settings {
        id: prefs
        property bool showStatus: false
    }
    property bool finding: false
    property int renamingSheet: -1
    // Where the scroll was parked the last time the pin moved. Unpinning from
    // the top brings row 1 back; a scrolled sheet stays where it was.
    property int parkedY: 0
    property int parkedX: 0
    property string pendingAction: ""
    property bool waitingForSave: false
    property bool discardConfirmed: false
    property bool choosing: false

    function wash(alpha) {
        return theme.light ? Qt.rgba(0, 0, 0, alpha) : Qt.rgba(1, 1, 1, alpha)
    }

    // Strong enough to read as a cell edge on a near-black theme, still quiet
    // on a light one. A 12% white line vanished in the screenshot.
    function gridLine() {
        return theme.light ? Qt.rgba(0, 0, 0, 0.16) : Qt.rgba(1, 1, 1, 0.24)
    }

    function chartColor(index) {
        // Accent is often blue, so the next series must not also be blue.
        const keys = ["green", "yellow", "magenta", "red", "cyan", "orange"]
        const fallback = ["#9ece6a", "#e0af68", "#bb9af7", "#f7768e", "#7dcfff", "#ff9e64"]
        const palette = [theme.accent]
        function near(a, b) {
            return Math.abs(a.r - b.r) + Math.abs(a.g - b.g) + Math.abs(a.b - b.b) < 0.45
        }
        for (let i = 0; i < keys.length && palette.length < 6; ++i) {
            const color = theme.colors[keys[i]] || fallback[i]
            let used = false
            for (let j = 0; j < palette.length; ++j) {
                if (near(color, palette[j]))
                    used = true
            }
            if (!used)
                palette.push(color)
        }
        while (palette.length < 6)
            palette.push(fallback[palette.length % fallback.length])
        return palette[index % palette.length]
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

    function openFind() {
        finding = true
        Qt.callLater(function() {
            findField.forceActiveFocus()
            findField.selectAll()
        })
    }

    function closeFind() {
        finding = false
        keys.forceActiveFocus()
    }

    function startRename() {
        renamingSheet = backend.activeSheet
    }

    function finishRename(text) {
        if (backend.renameSheet(text))
            renamingSheet = -1
    }

    function requestDeleteSheet() {
        if (backend.sheetNames.length < 2 || backend.sheetIsEmpty()) {
            backend.deleteSheet()
            return
        }
        deleteSheet.open()
    }

    function applyFormat(code) {
        backend.formatSelection(code)
        formatPopup.close()
        keys.forceActiveFocus()
    }

    // The pin is a strip above the grid, not a cover on top of it. The scroll
    // origin is the first unpinned row, so that row is not drawn twice and a
    // later row is not hidden under the pin.
    function pinOriginY() {
        return backend.freezeRows * cellH
    }

    function pinOriginX() {
        return frozenW
    }

    function followPin() {
        const originY = pinOriginY()
        const originX = pinOriginX()
        const movedY = originY !== parkedY
        const movedX = originX !== parkedX
        if (movedY && (table.contentY <= parkedY || table.contentY < originY))
            table.contentY = originY
        else if (table.contentY < originY)
            table.contentY = originY
        if (movedX && (table.contentX <= parkedX || table.contentX < originX))
            table.contentX = originX
        else if (table.contentX < originX)
            table.contentX = originX
        parkedY = originY
        parkedX = originX
    }

    function columnEdge(column) {
        let x = 0
        const epoch = backend.viewEpoch
        for (let i = 0; i < column; ++i)
            x += epoch >= 0 ? backend.columnWidth(i) : cellW
        return x
    }

    // positionViewAtCell lands on a fraction of a row, which slices the cell
    // under the pin. Scroll by whole rows ourselves, and put it back if a
    // layout pass moves it.
    function place(x, y) {
        table.contentX = x
        table.contentY = y
        Qt.callLater(function() {
            if (Math.abs(table.contentX - x) > 0.5)
                table.contentX = x
            if (Math.abs(table.contentY - y) > 0.5)
                table.contentY = y
        })
    }

    function reveal() {
        if (table.width < 40 || table.columns <= backend.currentColumn || table.rows <= backend.currentRow)
            return
        const originY = pinOriginY()
        const originX = pinOriginX()
        const row = backend.currentRow
        const column = backend.currentColumn
        let y = table.contentY
        if (row < backend.freezeRows) {
            y = originY
        } else {
            const rowTop = row * cellH
            const rowBottom = rowTop + cellH
            if (rowBottom > y + table.height)
                y = rowBottom - table.height
            if (rowTop < y)
                y = rowTop
            y = Math.max(originY, y)
            const snapped = Math.ceil(y / cellH) * cellH
            if (rowTop >= snapped - 0.5 && rowBottom <= snapped + table.height + 0.5)
                y = snapped
        }
        let x = table.contentX
        if (column < backend.freezeColumns) {
            x = originX
        } else {
            const left = columnEdge(column)
            const right = left + (backend.viewEpoch >= 0 ? backend.columnWidth(column) : cellW)
            if (right > x + table.width)
                x = right - table.width
            if (left < x)
                x = left
            x = Math.max(originX, x)
        }
        place(x, y)
    }

    // A wide monitor shows the last column sliced at the edge, with nothing
    // after it. Keep the grid one column and a couple of rows past the window.
    function fillGrid() {
        if (table.width < 40 || table.height < 40)
            return
        const across = table.width + frozenW + cellW
        let used = 0
        let columns = 0
        while (columns < 256 && used < across) {
            used += backend.columnWidth(columns)
            columns++
        }
        const rows = Math.min(10000, Math.ceil((table.height + frozenH) / cellH) + 2)
        backend.ensureGrid(rows, columns)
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
    Shortcut { sequence: "Ctrl+F"; enabled: !confirm.opened && !formatPopup.opened; onActivated: win.openFind() }
    Shortcut { sequence: "Ctrl+Shift+F"; enabled: !win.keysTaken; onActivated: backend.toggleFreeze() }
    Shortcut { sequence: "Ctrl+Shift+L"; enabled: !win.keysTaken; onActivated: prefs.showStatus = !prefs.showStatus }
    Shortcut { sequence: "Ctrl+Shift+C"; enabled: !win.keysTaken; onActivated: { win.commitPending(); chart.open() } }
    Shortcut { sequence: "Ctrl+1"; enabled: !win.keysTaken; onActivated: formatPopup.open() }
    Shortcut { sequence: "Ctrl+Alt+R"; enabled: !win.keysTaken; onActivated: win.startRename() }
    Shortcut { sequence: "Ctrl+Alt+W"; enabled: !win.keysTaken; onActivated: win.requestDeleteSheet() }
    Shortcut { sequence: "Ctrl+T"; enabled: !win.keysTaken; onActivated: backend.addSheet() }
    Shortcut { sequence: "Ctrl+Tab"; enabled: !win.keysTaken; onActivated: backend.setActiveSheet((backend.activeSheet + 1) % backend.sheetNames.length) }
    Shortcut { sequence: "Ctrl+Shift+Tab"; enabled: !win.keysTaken; onActivated: backend.setActiveSheet((backend.activeSheet + backend.sheetNames.length - 1) % backend.sheetNames.length) }
    Shortcut { sequence: "?"; enabled: !formula.activeFocus && !confirm.opened; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "F1"; enabled: !formula.activeFocus && !confirm.opened; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Down"; enabled: help.opened; onActivated: helpFlick.contentY = Math.min(helpFlick.contentY + 48, Math.max(0, helpFlick.contentHeight - helpFlick.height)) }
    Shortcut { sequence: "Up"; enabled: help.opened; onActivated: helpFlick.contentY = Math.max(0, helpFlick.contentY - 48) }

    // Letter keys start a cell, so quit is Ctrl+Q rather than Q. The dialog's
    // own letters are shortcuts only while it is open.
    Shortcut { sequence: win.marked(qsTr("&Save")); enabled: confirm.opened; onActivated: win.choose("save") }
    Shortcut { sequence: "Alt+" + win.marked(qsTr("&Save")); enabled: confirm.opened; onActivated: win.choose("save") }
    Shortcut { sequence: win.marked(qsTr("&Discard")); enabled: confirm.opened; onActivated: win.choose("discard") }
    Shortcut { sequence: "Alt+" + win.marked(qsTr("&Discard")); enabled: confirm.opened; onActivated: win.choose("discard") }
    Shortcut { sequence: win.marked(qsTr("&Cancel")); enabled: confirm.opened; onActivated: win.choose("cancel") }
    Shortcut { sequence: win.marked(qsTr("&Delete")); enabled: deleteSheet.opened; onActivated: { backend.deleteSheet(); deleteSheet.close() } }
    Shortcut { sequence: win.marked(qsTr("&Cancel")); enabled: deleteSheet.opened; onActivated: deleteSheet.close() }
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
        function onViewChanged() {
            table.forceLayout()
            frozenTop.forceLayout()
            frozenSide.forceLayout()
            frozenCorner.forceLayout()
            Qt.callLater(win.followPin)
            Qt.callLater(win.fillGrid)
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
        Qt.callLater(function() {
            win.reveal()
            win.parkedY = win.pinOriginY()
            win.parkedX = win.pinOriginX()
        })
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
                Layout.preferredHeight: 40
                LayoutMirroring.enabled: win.rightToLeft
                LayoutMirroring.childrenInherit: true

                // The address sits in the same column as the row numbers, and the
                // formula starts where column A starts. No floating gap.
                RowLayout {
                    anchors.fill: parent
                    spacing: 0

                    Rectangle {
                        Layout.preferredWidth: win.headW
                        Layout.fillHeight: true
                        color: win.wash(0.08)
                        Label {
                            objectName: "address"
                            anchors.fill: parent
                            anchors.leftMargin: 4
                            anchors.rightMargin: 4
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                            text: backend.address
                            color: theme.accent
                            font.bold: true
                            font.pixelSize: 13
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        color: formula.activeFocus ? win.wash(0.06) : "transparent"

                        Rectangle {
                            visible: formula.activeFocus
                            width: 2
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            color: theme.accent
                        }

                        Label {
                            anchors.fill: formula
                            visible: formula.text.length === 0 && !formula.activeFocus
                            text: qsTr("Value or =formula")
                            LayoutMirroring.enabled: false
                            horizontalAlignment: win.rightToLeft ? Text.AlignRight : Text.AlignLeft
                            color: theme.colors.muted || theme.foreground
                            opacity: 0.7
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                            font.pixelSize: 14
                        }

                        TextInput {
                            id: formula
                            objectName: "formula"
                            anchors.fill: parent
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            verticalAlignment: Text.AlignVCenter
                            // Mirroring would flip this back to the left. The address
                            // sits on the right in Arabic, so the text starts there too.
                            LayoutMirroring.enabled: false
                            horizontalAlignment: win.rightToLeft ? Text.AlignRight : Text.AlignLeft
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

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: win.wash(0.14)
                }
            }

            Rectangle {
                visible: win.finding
                Layout.fillWidth: true
                Layout.preferredHeight: win.finding ? 36 : 0
                color: win.wash(0.05)
                clip: true

                // Same columns as the formula bar, so Find does not float over
                // the letters. The caret stays against the word, in either direction.
                RowLayout {
                    anchors.fill: parent
                    spacing: 0
                    LayoutMirroring.enabled: win.rightToLeft
                    LayoutMirroring.childrenInherit: true

                    Item {
                        Layout.preferredWidth: win.headW
                        Layout.fillHeight: true
                        Label {
                            anchors.fill: parent
                            anchors.leftMargin: 4
                            anchors.rightMargin: 4
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            text: qsTr("Find")
                            color: theme.accent
                            font.pixelSize: 12
                            font.bold: true
                        }
                    }
                    TextInput {
                        id: findField
                        objectName: "findField"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        leftPadding: 8
                        rightPadding: 8
                        verticalAlignment: Text.AlignVCenter
                        LayoutMirroring.enabled: false
                        horizontalAlignment: win.rightToLeft ? Text.AlignRight : Text.AlignLeft
                        color: theme.foreground
                        selectionColor: theme.accent
                        selectedTextColor: theme.accentForeground
                        font.pixelSize: 14
                        clip: true
                        selectByMouse: true
                        Keys.onEscapePressed: function(event) { win.closeFind(); event.accepted = true }
                        Keys.onReturnPressed: function(event) {
                            backend.findNext(text, !(event.modifiers & Qt.ShiftModifier))
                            event.accepted = true
                        }
                        Keys.onEnterPressed: function(event) {
                            backend.findNext(text, !(event.modifiers & Qt.ShiftModifier))
                            event.accepted = true
                        }
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: theme.accent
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
                        Rectangle {
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            width: 1
                            color: win.gridLine()
                        }
                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 1
                            color: win.gridLine()
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                win.commitPending()
                                backend.selectAll()
                                keys.forceActiveFocus()
                            }
                        }
                    }

                    Column {
                        visible: backend.freezeRows > 0
                        z: 3
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.topMargin: win.cellH
                        Repeater {
                            model: backend.freezeRows
                            delegate: Rectangle {
                                required property int index
                                width: win.headW
                                height: win.cellH
                                readonly property bool current: index === backend.currentRow
                                color: current ? theme.accent : theme.background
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
                                Rectangle {
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.bottom: parent.bottom
                                    width: 1
                                    color: win.gridLine()
                                }
                                Rectangle {
                                    visible: index === backend.freezeRows - 1
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    height: 2
                                    color: theme.accent
                                }
                            }
                        }
                    }

                    // A list, not one item per row. A sheet can be 10000 rows, and a
                    // Repeater would build every number before the first paint.
                    ListView {
                        id: rowHeads
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.topMargin: win.cellH + win.frozenH
                        anchors.bottom: parent.bottom
                        model: backend.gridRows
                        interactive: false
                        clip: true
                        reuseItems: true
                        boundsBehavior: Flickable.StopAtBounds
                        contentY: table.contentY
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
                            Rectangle {
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                width: 1
                                color: win.gridLine()
                            }
                            Rectangle {
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                height: 1
                                color: win.gridLine()
                            }
                        }
                    }
                }

                component ColumnHead: Rectangle {
                    required property int index
                    property string headName: ""
                    objectName: headName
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
                    Rectangle {
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: 1
                        color: current ? theme.accent : win.gridLine()
                    }
                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 1
                        color: win.gridLine()
                    }
                    MouseArea {
                        width: 8
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        cursorShape: Qt.SplitHCursor
                        preventStealing: true
                        property real origin: 0
                        property int startWidth: 0
                        onPressed: function(mouse) {
                            origin = mouse.x
                            startWidth = backend.columnWidth(index)
                        }
                        onPositionChanged: function(mouse) {
                            if (pressed)
                                backend.setColumnWidth(index, Math.round(startWidth + mouse.x - origin))
                        }
                    }
                }

                Item {
                    visible: backend.freezeColumns > 0
                    z: 4
                    anchors.left: rowHead.right
                    anchors.top: parent.top
                    width: win.frozenW
                    height: win.cellH
                    clip: true
                    Row {
                        Repeater {
                            model: backend.freezeColumns
                            delegate: ColumnHead {
                                headName: index === 0 ? "colHead0" : ""
                            }
                        }
                    }
                    Rectangle {
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: 2
                        color: theme.accent
                    }
                }

                Flickable {
                    id: colHead
                    anchors.left: rowHead.right
                    anchors.leftMargin: win.frozenW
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
                            delegate: ColumnHead {
                                headName: index === 0 && backend.freezeColumns === 0 ? "colHead0" : ""
                            }
                        }
                    }
                }

                component GridCell: Rectangle {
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
                        antialiasing: false
                        color: selected ? theme.accent : win.gridLine()
                    }
                    Rectangle {
                        height: 1
                        width: parent.width
                        anchors.bottom: parent.bottom
                        antialiasing: false
                        color: selected ? theme.accent : win.gridLine()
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

                TableView {
                    id: table
                    objectName: "grid"
                    anchors.left: rowHead.right
                    anchors.leftMargin: win.frozenW
                    anchors.right: parent.right
                    anchors.top: colHead.bottom
                    anchors.topMargin: win.frozenH
                    anchors.bottom: parent.bottom
                    implicitWidth: 0
                    implicitHeight: 0
                    clip: true
                    onWidthChanged: if (width > 40) { win.fillGrid(); win.reveal() }
                    onHeightChanged: if (height > 40) win.fillGrid()
                    onContentYChanged: if (contentY < win.pinOriginY()) contentY = win.pinOriginY()
                    onContentXChanged: if (contentX < win.pinOriginX()) contentX = win.pinOriginX()
                    model: backend
                    reuseItems: true
                    columnWidthProvider: function(column) { return backend.viewEpoch >= 0 ? backend.columnWidth(column) : win.cellW }
                    rowHeightProvider: function(row) { return win.cellH }
                    delegate: GridCell {}
                }

                // Pinned rows and columns are their own strips. They are not
                // painted over the scrolling grid, or a scroll hides a row.
                TableView {
                    id: frozenTop
                    visible: backend.freezeRows > 0
                    z: 2
                    anchors.left: table.left
                    anchors.right: table.right
                    anchors.top: colHead.bottom
                    height: win.frozenH
                    clip: true
                    interactive: false
                    reuseItems: true
                    syncView: backend.freezeRows > 0 ? table : null
                    syncDirection: Qt.Horizontal
                    model: backend
                    columnWidthProvider: function(column) { return backend.columnWidth(column) }
                    rowHeightProvider: function(row) { return win.cellH }
                    delegate: GridCell {}
                    onContentYChanged: if (contentY !== 0) contentY = 0
                    Rectangle {
                        z: 4
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 2
                        color: theme.accent
                    }
                }
                TableView {
                    id: frozenSide
                    visible: backend.freezeColumns > 0
                    z: 2
                    anchors.left: rowHead.right
                    anchors.top: table.top
                    anchors.bottom: table.bottom
                    width: win.frozenW
                    clip: true
                    interactive: false
                    reuseItems: true
                    syncView: backend.freezeColumns > 0 ? table : null
                    syncDirection: Qt.Vertical
                    model: backend
                    columnWidthProvider: function(column) { return backend.columnWidth(column) }
                    rowHeightProvider: function(row) { return win.cellH }
                    delegate: GridCell {}
                    onContentXChanged: if (contentX !== 0) contentX = 0
                    Rectangle {
                        z: 4
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: 2
                        color: theme.accent
                    }
                }
                TableView {
                    id: frozenCorner
                    visible: backend.freezeRows > 0 && backend.freezeColumns > 0
                    z: 3
                    anchors.left: rowHead.right
                    anchors.top: colHead.bottom
                    width: win.frozenW
                    height: win.frozenH
                    clip: true
                    interactive: false
                    reuseItems: true
                    model: backend
                    columnWidthProvider: function(column) { return backend.columnWidth(column) }
                    rowHeightProvider: function(row) { return win.cellH }
                    delegate: GridCell {}
                    onContentXChanged: if (contentX !== 0) contentX = 0
                    onContentYChanged: if (contentY !== 0) contentY = 0
                    Rectangle {
                        z: 4
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: 2
                        color: theme.accent
                    }
                    Rectangle {
                        z: 4
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 2
                        color: theme.accent
                    }
                }
                // A line on top of the cells. One drawn inside the table sits
                // under the delegates and never shows.
                Rectangle {
                    visible: backend.freezeRows > 0
                    z: 6
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: colHead.bottom
                    anchors.topMargin: Math.max(0, win.frozenH - 2)
                    height: 2
                    color: theme.accent
                }
                Rectangle {
                    visible: backend.freezeColumns > 0
                    z: 6
                    anchors.left: rowHead.right
                    anchors.leftMargin: Math.max(0, win.frozenW - 2)
                    anchors.top: parent.top
                    anchors.bottom: table.bottom
                    width: 2
                    color: theme.accent
                }
                }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: win.wash(0.14)
            }

            Flickable {
                id: tabStrip
                Layout.fillWidth: true
                Layout.preferredHeight: 36
                contentWidth: sheetTabs.x + sheetTabs.width + 8
                flickableDirection: Flickable.HorizontalFlick
                clip: true
                Row {
                    id: sheetTabs
                    // layoutDirection reverses the tabs. x keeps that run against
                    // the start edge. Mirroring would undo both.
                    layoutDirection: win.rightToLeft ? Qt.RightToLeft : Qt.LeftToRight
                    y: Math.max(0, (tabStrip.height - height) / 2)
                    x: win.rightToLeft ? Math.max(8, tabStrip.width - width - 8) : 8
                    spacing: 6
                    Repeater {
                        model: backend.sheetNames
                        delegate: Rectangle {
                            required property string modelData
                            required property int index
                            readonly property bool renaming: win.renamingSheet === index
                            width: renaming ? Math.max(96, renameInput.implicitWidth + 20) : Math.max(64, tabLabel.implicitWidth + 24)
                            height: 26
                            radius: Math.min(4, theme.radius)
                            color: index === backend.activeSheet ? theme.accent : win.wash(0.08)
                            Label {
                                id: tabLabel
                                anchors.centerIn: parent
                                visible: !renaming
                                text: modelData
                                font.pixelSize: 12
                                color: index === backend.activeSheet ? theme.accentForeground : theme.foreground
                            }
                            TextInput {
                                id: renameInput
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                visible: renaming
                                verticalAlignment: Text.AlignVCenter
                                horizontalAlignment: win.rightToLeft ? Text.AlignRight : Text.AlignLeft
                                color: index === backend.activeSheet ? theme.accentForeground : theme.foreground
                                selectionColor: theme.background
                                selectedTextColor: theme.foreground
                                font.pixelSize: 12
                                clip: true
                                selectByMouse: true
                                onVisibleChanged: if (visible) {
                                    text = modelData
                                    forceActiveFocus()
                                    selectAll()
                                }
                                onAccepted: win.finishRename(text)
                                Keys.onEscapePressed: function(event) { win.renamingSheet = -1; event.accepted = true }
                            }
                            MouseArea {
                                anchors.fill: parent
                                enabled: !renaming
                                onClicked: backend.setActiveSheet(index)
                                onDoubleClicked: {
                                    backend.setActiveSheet(index)
                                    win.startRename()
                                }
                            }
                        }
                    }
                }
            }

            Item {
                visible: prefs.showStatus
                Layout.fillWidth: true
                Layout.preferredHeight: prefs.showStatus ? 30 : 0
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
                        color: backend.statusIsError ? (theme.colors.red || "#f7768e") : theme.foreground
                        opacity: backend.statusIsError ? 1 : 0.72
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
        width: Math.min(860, win.width - 48)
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
            id: helpFlick
            clip: true
            contentWidth: width
            contentHeight: helpColumn.implicitHeight
            flickableDirection: Flickable.VerticalFlick
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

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

                GridLayout {
                    columns: help.availableWidth < 620 ? 1 : 2
                    columnSpacing: 28
                    rowSpacing: 4
                    Layout.fillWidth: true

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
                        { keys: "Ctrl+F", action: qsTr("Find") },
                        { keys: "Ctrl+Shift+F", action: qsTr("Freeze or unfreeze panes") },
                        { keys: "Ctrl+Shift+L", action: qsTr("Show or hide the status line") },
                        { keys: "Ctrl+Shift+C", action: qsTr("Chart the selection") },
                        { keys: "Ctrl+1", action: qsTr("Format the selection") },
                        { keys: "Ctrl+Alt+R", action: qsTr("Rename the sheet") },
                        { keys: "Ctrl+Alt+W", action: qsTr("Delete the sheet") },
                        { keys: qsTr("Header"), action: qsTr("Select the row or column") },
                        { keys: "?  F1", action: qsTr("Show or hide the shortcuts") },
                        { keys: "Ctrl+Q", action: qsTr("Quit") }
                    ]
                    delegate: RowLayout {
                        required property var modelData
                        spacing: 12
                        Layout.fillWidth: true
                        Layout.preferredWidth: help.availableWidth < 620 ? help.availableWidth : (help.availableWidth - 28) / 2
                        Layout.alignment: Qt.AlignTop
                        Label {
                            Layout.preferredWidth: 136
                            Layout.alignment: Qt.AlignTop
                            text: modelData.keys
                            color: theme.accent
                            font.bold: true
                            font.pixelSize: 12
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
    }

    Popup {
        id: chart
        objectName: "chart"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 22
        width: Math.min(820, win.width - 48)
        height: Math.min(520, win.height - 48)
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        enter: Transition {}
        exit: Transition {}
        Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.55) }
        property string kind: "bar"
        property var data: ({ "ok": false, "categories": [], "series": [], "ticks": [], "min": 0, "max": 1 })
        onAboutToShow: {
            kind = "bar"
            data = backend.chart()
        }
        onClosed: keys.forceActiveFocus()
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection || win.wash(0.2)
            border.width: 1
            radius: theme.radius
        }
        contentItem: ColumnLayout {
            spacing: 8
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            focus: true
            Keys.onPressed: function(event) {
                if (event.text === "1")
                    chart.kind = "bar"
                else if (event.text === "2")
                    chart.kind = "line"
                else
                    return
                lineCanvas.requestPaint()
                event.accepted = true
            }

            RowLayout {
                Layout.fillWidth: true
                LayoutMirroring.enabled: win.rightToLeft
                Label {
                    text: chart.data.title || qsTr("Chart")
                    font.pixelSize: 18
                    font.bold: true
                    color: theme.foreground
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                Label {
                    text: chart.data.range || ""
                    font.pixelSize: 12
                    color: theme.accent
                    font.bold: true
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                Item {
                    id: plot
                    anchors.fill: parent
                    visible: chart.data.ok === true

                    function yFor(value) {
                        const span = Math.max((chart.data.max || 1) - (chart.data.min || 0), 1e-9)
                        const top = 8
                        const bottom = height - 32
                        return top + ((chart.data.max || 1) - value) / span * Math.max(1, bottom - top)
                    }

                    Repeater {
                        model: chart.data.ticks || []
                        delegate: Label {
                            required property var modelData
                            x: 0
                            width: 52
                            y: plot.yFor(modelData.value) - height / 2
                            text: modelData.label
                            horizontalAlignment: Text.AlignRight
                            font.pixelSize: 11
                            color: theme.foreground
                            opacity: 0.62
                            elide: Text.ElideRight
                        }
                    }

                    Item {
                        id: area
                        anchors.left: parent.left
                        anchors.leftMargin: 64
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 28
                        clip: false

                        Rectangle {
                            anchors.fill: parent
                            color: win.wash(0.04)
                            radius: Math.min(4, theme.radius)
                        }

                        Repeater {
                            model: chart.data.ticks || []
                            delegate: Rectangle {
                                required property var modelData
                                y: plot.yFor(modelData.value) - area.y
                                width: parent.width
                                height: 1
                                color: modelData.value === 0 ? win.wash(0.28) : win.gridLine()
                            }
                        }

                        Repeater {
                            model: chart.data.categories || []
                            delegate: Item {
                                id: slot
                                required property string modelData
                                required property int index
                                readonly property int count: Math.max(1, (chart.data.categories || []).length)
                                readonly property int seriesCount: Math.max(1, (chart.data.series || []).length)
                                readonly property real slotW: area.width / count
                                readonly property real barW: Math.min(42, Math.max(6, (slotW * 0.72 - 4 * (seriesCount - 1)) / seriesCount))
                                readonly property real groupW: seriesCount * barW + 4 * Math.max(0, seriesCount - 1)
                                x: index * slotW
                                width: slotW
                                height: area.height

                                Repeater {
                                    model: chart.data.series || []
                                    delegate: Item {
                                        required property var modelData
                                        required property int index
                                        readonly property var raw: modelData.values[slot.index]
                                        readonly property bool plotted: raw !== undefined && raw !== null
                                        visible: chart.kind === "bar" && plotted
                                        x: (slot.width - slot.groupW) / 2 + index * (slot.barW + 4)
                                        y: plotted ? Math.min(plot.yFor(0) - area.y, plot.yFor(raw) - area.y) : 0
                                        width: slot.barW
                                        height: plotted ? Math.max(raw === 0 ? 0 : 2, Math.abs(plot.yFor(raw) - plot.yFor(0))) : 0

                                        Rectangle {
                                            anchors.fill: parent
                                            color: win.chartColor(index)
                                            topLeftRadius: 3
                                            topRightRadius: 3
                                        }
                                        Label {
                                            visible: slot.seriesCount === 1 && slot.count <= 8 && plotted && modelData.displays[slot.index] !== ""
                                            anchors.horizontalCenter: parent.horizontalCenter
                                            anchors.bottom: parent.top
                                            anchors.bottomMargin: 3
                                            text: modelData.displays[slot.index]
                                            font.pixelSize: 11
                                            color: theme.foreground
                                            elide: Text.ElideRight
                                            width: Math.max(slot.slotW - 4, 24)
                                            horizontalAlignment: Text.AlignHCenter
                                        }
                                    }
                                }

                                Label {
                                    anchors.top: parent.bottom
                                    anchors.topMargin: 8
                                    width: parent.width
                                    horizontalAlignment: Text.AlignHCenter
                                    elide: Text.ElideRight
                                    text: modelData
                                    font.pixelSize: 12
                                    color: theme.foreground
                                }
                            }
                        }

                        Canvas {
                            id: lineCanvas
                            anchors.fill: parent
                            visible: chart.kind === "line"
                            onPaint: {
                                const ctx = getContext("2d")
                                ctx.reset()
                                const series = chart.data.series || []
                                const names = chart.data.categories || []
                                const n = names.length
                                if (n < 1 || series.length < 1)
                                    return
                                const span = Math.max((chart.data.max || 1) - (chart.data.min || 0), 1e-9)
                                function yOf(value) {
                                    return ((chart.data.max || 1) - value) / span * height
                                }
                                for (let s = 0; s < series.length; ++s) {
                                    const values = series[s].values
                                    const barW = Math.min(42, Math.max(6, (width / n * 0.72 - 4 * (series.length - 1)) / series.length))
                                    const groupW = series.length * barW + 4 * Math.max(0, series.length - 1)
                                    function xOf(i) {
                                        const slotW = width / n
                                        return i * slotW + (slotW - groupW) / 2 + s * (barW + 4) + barW / 2
                                    }
                                    ctx.strokeStyle = win.chartColor(s)
                                    ctx.lineWidth = 2
                                    ctx.beginPath()
                                    let moved = false
                                    for (let i = 0; i < n; ++i) {
                                        if (values[i] === undefined || values[i] === null)
                                            continue
                                        const x = xOf(i)
                                        const y = yOf(values[i])
                                        if (!moved) {
                                            ctx.moveTo(x, y)
                                            moved = true
                                        } else {
                                            ctx.lineTo(x, y)
                                        }
                                    }
                                    ctx.stroke()
                                    ctx.fillStyle = win.chartColor(s)
                                    for (let i = 0; i < n; ++i) {
                                        if (values[i] === undefined || values[i] === null)
                                            continue
                                        ctx.beginPath()
                                        ctx.arc(xOf(i), yOf(values[i]), 3.5, 0, Math.PI * 2)
                                        ctx.fill()
                                    }
                                }
                            }
                            onVisibleChanged: requestPaint()
                            onWidthChanged: requestPaint()
                            onHeightChanged: requestPaint()
                        }
                    }
                }

                Label {
                    anchors.centerIn: parent
                    visible: chart.data.ok !== true
                    text: chart.data.message || qsTr("Nothing to chart")
                    color: theme.foreground
                    font.pixelSize: 15
                }
            }

            Row {
                Layout.fillWidth: true
                spacing: 16
                visible: chart.data.ok === true && (chart.data.series || []).length > 1
                layoutDirection: win.rightToLeft ? Qt.RightToLeft : Qt.LeftToRight
                Repeater {
                    model: chart.data.series || []
                    delegate: Row {
                        required property var modelData
                        required property int index
                        spacing: 6
                        Rectangle {
                            width: 10
                            height: 10
                            radius: 2
                            anchors.verticalCenter: parent.verticalCenter
                            color: win.chartColor(index)
                        }
                        Label {
                            text: modelData.name
                            font.pixelSize: 12
                            color: theme.foreground
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Label {
                    text: "1  " + qsTr("Bar")
                    color: chart.kind === "bar" ? theme.accent : theme.foreground
                    font.bold: chart.kind === "bar"
                    font.pixelSize: 12
                }
                Label {
                    text: "2  " + qsTr("Line")
                    color: chart.kind === "line" ? theme.accent : theme.foreground
                    font.bold: chart.kind === "line"
                    font.pixelSize: 12
                }
            }
        }
    }

    Popup {
        id: formatPopup
        objectName: "formatPopup"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 16
        width: Math.min(240, win.width - 48)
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
        contentItem: ColumnLayout {
            id: formatChoices
            readonly property var codes: ({ "1": "general", "2": "currency", "3": "percent", "4": "date", "5": "text" })
            spacing: 2
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            // A modal popup keeps the window's Shortcuts from firing, so the
            // menu takes its own number keys.
            focus: true
            Keys.onPressed: function(event) {
                const code = formatChoices.codes[event.text]
                if (code === undefined)
                    return
                win.applyFormat(code)
                event.accepted = true
            }
            Label {
                text: qsTr("Format")
                bottomPadding: 6
                font.pixelSize: 18
                font.bold: true
                color: theme.foreground
            }
            Repeater {
                model: [
                    { key: "1", name: qsTr("General"), code: "general" },
                    { key: "2", name: qsTr("Money"), code: "currency" },
                    { key: "3", name: qsTr("Percent"), code: "percent" },
                    { key: "4", name: qsTr("Date"), code: "date" },
                    { key: "5", name: qsTr("Text"), code: "text" }
                ]
                delegate: Rectangle {
                    required property var modelData
                    Layout.fillWidth: true
                    implicitHeight: 32
                    radius: Math.min(4, theme.radius)
                    color: formatHover.containsMouse ? win.wash(0.08) : "transparent"
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        spacing: 12
                        LayoutMirroring.enabled: win.rightToLeft
                        LayoutMirroring.childrenInherit: true
                        Label {
                            Layout.preferredWidth: 16
                            text: modelData.key
                            color: theme.accent
                            font.bold: true
                            font.pixelSize: 14
                        }
                        Label {
                            text: modelData.name
                            color: theme.foreground
                            font.pixelSize: 14
                        }
                    }
                    MouseArea {
                        id: formatHover
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: win.applyFormat(modelData.code)
                    }
                }
            }
        }
    }

    Popup {
        id: deleteSheet
        objectName: "deleteSheet"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 20
        width: Math.min(340, win.width - 48)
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
        contentItem: ColumnLayout {
            spacing: 14
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: qsTr("Delete %1?").arg(backend.sheetNames[backend.activeSheet] || "")
                font.pixelSize: 18
                font.bold: true
                color: theme.foreground
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: 8
                Button {
                    text: qsTr("&Cancel")
                    flat: true
                    onClicked: deleteSheet.close()
                    Material.foreground: theme.foreground
                    Material.roundedScale: theme.radius
                }
                Button {
                    objectName: "deleteButton"
                    text: qsTr("&Delete")
                    highlighted: true
                    onClicked: {
                        backend.deleteSheet()
                        deleteSheet.close()
                    }
                    contentItem: Label {
                        text: win.underlined(qsTr("&Delete"))
                        textFormat: Text.StyledText
                        color: theme.accentForeground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    Material.background: theme.accent
                    Material.roundedScale: theme.radius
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
