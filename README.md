![Demo of Omasheet](share/demo.gif)

[Watch the demo video](share/demo.mp4)

Omasheet is a spreadsheet you drive from the keyboard. A cell holds text, a number, or a formula that starts with `=`.

Open `examples/budget.omasheet` for a small sheet, or `examples/demo.omasheet` for a budget with a pinned header, money and dates, a second sheet, and a page of formulas. Save writes a version 2 workbook: several sheets, a display format on a cell, and column widths. Version 1 files still open. A `.xlsx` file opens as a copy: values, formulas, simple formats, and column widths come across, and charts, macros, and pivot tables are left out. Saving does not change that original. How to add a function or a number format is in `docs/workbook.md`.

## Shortcuts

Letter keys are for typing into a cell, so quit is Ctrl+Q.

| Key | Action |
| --- | --- |
| Arrow keys | Move between cells |
| Shift+arrows | Extend the selection |
| Enter | Move down |
| Shift+Enter | Move up |
| Tab | Move right |
| Shift+Tab | Move left |
| Space, F2 | Edit the cell |
| Delete | Clear the selection |
| Ctrl+D | Fill down, adjusting relative references |
| Ctrl+R | Fill right |
| Ctrl+Shift+= | Insert a row |
| Ctrl+- | Delete the selected rows |
| Ctrl+Alt+= | Insert a column |
| Ctrl+Alt+- | Delete the selected columns |
| Escape | Cancel editing |
| Ctrl+Z | Undo |
| Ctrl+Shift+Z | Redo |
| Ctrl+C, Ctrl+X, Ctrl+V | Copy, cut, paste. Paste adjusts relative references when the copy came from this sheet |
| Ctrl+A | Select everything |
| Ctrl+F | Find. Enter finds the next match, Shift+Enter the previous |
| Ctrl+Shift+F | Pin the rows above the cell, and the columns to its left. On A1, pin the top row. Press again to unpin |
| Ctrl+Shift+L | Show or hide the status line. It is hidden until you ask for it |
| Ctrl+Shift+C | Chart the selection. One cell charts the numbers in its column, with the names beside them. 1 is bars, 2 is a line |
| Ctrl+1 | Show the selection as general, money, percent, date, or text |
| Drag a column edge | Make the column wider or narrower |
| Ctrl+Alt+R | Rename the sheet |
| Ctrl+Alt+W | Delete the sheet |
| Ctrl+S | Save |
| Ctrl+Shift+S | Save as |
| Ctrl+O | Open |
| Ctrl+N | New workbook |
| Ctrl+T | Add a sheet |
| Ctrl+Tab | Next sheet |
| Ctrl+Home | Go to A1 |
| Click a header | Select that row or column |
| ?, F1 | Show or hide the shortcuts |
| Ctrl+Q | Quit |

Typing replaces the current cell. Enter commits and moves down. A sheet with unsaved changes asks before it closes; Escape keeps the work.

## Formulas

`=B2*C2`, `=SUM(A1:A10)`, `=AVERAGE(B2:B9)`, `=IF(A1>10, "high", "low")`. Also `MIN`, `MAX`, `COUNT`, `COUNTA`, `ROUND`, `ABS`, `INT`, `AND`, `OR`, `NOT`. Text: `LEN`, `LEFT`, `RIGHT`, `MID`, `CONCAT`. Dates: `TODAY`, `DATE`, `YEAR`, `MONTH`, `DAY` (a date is an Excel serial number; format the cell as date to see it as a day). Lookup: `INDEX`, `MATCH`, `XLOOKUP`. `MATCH(12, A1:A10, 1)` finds the closest number by distance. `MATCH(12, A1:A10, -1)` finds the closest number that is not smaller. Omit the third argument, or pass 0, for an exact match. Conditions: `SUMIF`, `COUNTIF`, `IFERROR`. `SUMIF(A1:A10, "Ap*")` uses `*` for any ending and `?` for one character. `~` matches a star or question mark itself. A range is `A1:B3`. Another sheet is `Costs!A1` or `'My Costs'!A1`. Text joins with `&`. Comparisons are `= <> < > <= >=`.

Errors stay as formula tokens: `#DIV/0!`, `#VALUE!`, `#NAME?`, `#REF!`, `#N/A`, `#CYCLE!`, `#NUM!`.

## Files

Save writes `.omasheet`, a JSON file that keeps the formulas. A `.csv` save keeps the text you typed. `omasheet export` writes computed values as CSV, or a `.xlsx` copy of the formulas and simple formats. Opening `.xlsx` does not adopt that file: the next save asks for an Omasheet file, so the Excel original stays as it is. `.xls` opens the same way: the numbers and text come across, a formula is kept when it can be read, and charts and macros are left out. A sheet holds 10000 rows and 256 columns.

```
omasheet check budget.omasheet
omasheet eval budget.omasheet --json
omasheet export budget.omasheet totals.csv
omasheet new empty.omasheet
```

`omasheet skill install` installs a short skill for coding agents.
