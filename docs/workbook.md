# Workbook contract

This is the stable surface for adding to Omasheet without editing the formula engine, the window, or the save path. Read it before adding a function, a number format, or an importer.

The file you edit is `.omasheet`. CSV is a flat import and export. Excel, when it exists, is a registered reader and writer, not the file the app keeps.

## File

Version 1, still opened:

```json
{ "format": "omasheet", "version": 1, "cells": { "A1": "Hello", "B1": "=A1" } }
```

Version 2, what save writes:

```json
{
  "format": "omasheet",
  "version": 2,
  "active": 0,
  "sheets": [
    {
      "name": "Budget",
      "freezeRows": 1,
      "columns": { "A": 160 },
      "cells": {
        "D2": { "raw": "=B2*C2", "format": "currency" }
      }
    }
  ]
}
```

A cell may be a string, which means that raw text and the general format. Unknown keys on the workbook, a sheet, or a cell are kept in `extra` and written back. Do not bump `version` for a new key. Use `extra`.

`format` empty or `"general"` is the ordinary display. Register anything else with `registerNumberFormat`.

Column widths are pixels. A missing width is 112. `freezeRows` and `freezeColumns` are how many header rows or columns stay put. The window pins those. Ctrl+Shift+F sets them from the current cell.

Limits: 10000 rows, 256 columns, counting from 0.

## Add a function

Create `src/fn_<group>.cpp`. It is compiled automatically.

```cpp
#include "functions.h"

namespace {
SheetValue len(const FunctionCall &call) {
    if (call.argc != 1 || call.isRange(0))
        return SheetValue::error(QStringLiteral("#VALUE!"));
    const SheetValue value = call.valueAt(0);
    if (value.isError())
        return value;
    const QString text = value.type == SheetValue::Text ? value.text : value.display(QLocale());
    return SheetValue::fromNumber(text.size());
}

const bool registered = [] {
    registerSheetFunction(QStringLiteral("LEN"), len);
    return true;
}();
}
```

Built-ins (`SUM`, `IF`, `AND`, `OR`, `NOT`, `ROUND`, `ABS`, `INT`, and the rest of that list) are matched first. Do not re-register those names. A function that needs lazy arguments or a range as a range, the way `IF` and `SUM` do, uses `call.each` for ranges and `call.valueAt` for values. `call.shape` and `call.at` address a cell inside a range. `IF`'s short-circuit stays in the engine: do not call `valueAt` on an argument you do not want evaluated.

Every visible string is `tr()` or `qsTr()`, and `src/i18n/en.json` lists it. Add the Danish line in `da.json` too.

## Add a number format

```cpp
registerNumberFormat(QStringLiteral("percent"), [](const SheetValue &value, const QLocale &locale) {
    if (value.type != SheetValue::Number)
        return value.display(locale);
    return locale.toString(value.number * 100.0, 'g', 12) + QStringLiteral("%");
});
```

Set the cell's format with `Backend::setCellFormat`. Display goes through `formatCell`. An unknown code shows as general.

## Add an importer

`.xlsx` and `.xlsm` are already read and written in `src/xlsx.cpp`. `.xls` is read in `src/xls.cpp`. Do not add a second reader for those suffixes. Another suffix registers the same way:

```cpp
registerWorkbookReader(QStringLiteral("ods"), [](const QString &, const QByteArray &bytes, Workbook *book, WorkbookError *error) {
    // Fill *book and return true, or set *error and return false.
    return false;
});
```

`open` tries a registered reader for the suffix before it decides the file is JSON or CSV. `.omasheet` and `.csv` stay built in. Report what you skipped; do not drop unknown cell keys if you can put them in `Cell::extra`.

Saving another format is a writer you add beside `writeWorkbook`. The native file remains version 2.

## What the window already does

One active sheet is on screen. `sheetNames`, `activeSheet`, `setActiveSheet`, and `addSheet` switch sheets. `columnWidth` / `setColumnWidth` and `freezeRows` / `setFreezeRows` are stored and, for widths, used by the grid. Undo is per sheet and clears when you switch. Do not start a second undo stack.

Paste of a copy made in this app shifts relative references, the same way fill does. A paste from another app does not. The status line sums the numbers in a selection. `selectRow`, `selectColumn`, and `selectAll` are already in the window. Ctrl+Shift+C charts the selection in the window. That picture is not stored in the file.
