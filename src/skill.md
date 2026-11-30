---
name: omasheet
description: Evaluate, check, create, and export Omasheet workbooks from the command line. Use when the user has a .omasheet file, wants formulas calculated, or wants values exported to CSV without opening the window.
---

# Omasheet

Omasheet is a keyboard-first spreadsheet. A workbook is a JSON file ending in `.omasheet`. Save writes version 2 (several sheets, a display format, column widths). Version 1 files still open. CSV is a flat import and export. To add a function, a number format, or an Excel reader without editing the engine, read `docs/workbook.md`.

## Formulas

References are `A1` or `$A$1`. Ranges are `A1:B3`. Operators are `+ - * / ^ %` and `&` for text. Comparisons are `= <> < > <= >=`.

Functions: `SUM`, `AVERAGE` (or `AVG`), `MIN`, `MAX`, `COUNT`, `COUNTA`, `ROUND`, `ABS`, `INT`, `IF`, `AND`, `OR`, `NOT`.

`IF` evaluates only the branch it takes. A range larger than 100,000 cells is `#NUM!`. Errors are `#DIV/0!`, `#VALUE!`, `#NAME?`, `#REF!`, `#CYCLE!`, and `#NUM!`.

Argument separator is `,` or `;`. Decimal point in a formula is `.`. A literal cell may also use the desktop's decimal mark.

## Commands

These need no display. Each accepts `--json` and exits 0 or 1. Errors go to stderr.

```
omasheet new <file.omasheet>
omasheet check <file>
omasheet eval <file>
omasheet export <file> <out.csv>
omasheet skill install
```

`check` fails when the file cannot be read or any formula is an error. `eval` prints each filled cell as `A1<tab>value`. `export` writes computed values as CSV and does not modify the workbook. Text that would look like a formula in the CSV is prefixed with `'`.

`omasheet open [file]` and `omasheet [file]` open the window.
