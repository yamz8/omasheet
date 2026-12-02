---
name: omasheet
description: Evaluate, check, create, and export Omasheet workbooks from the command line. Use when the user has a .omasheet file, wants formulas calculated, or wants values exported to CSV without opening the window.
---

# Omasheet

Omasheet is a keyboard-first spreadsheet. A workbook is a JSON file ending in `.omasheet`. Save writes version 2 (several sheets, a display format, column widths). Version 1 files still open. CSV is a flat import and export. `.xlsx` and `.xls` open as an import. Values, text, formulas that can be read, and simple formats come across. Charts, macros, and pivot tables in an Excel file are skipped, and the original is not overwritten. The window can chart a selection; that picture is not saved. A sheet holds 10000 rows and 256 columns. To add a function or a number format, read `docs/workbook.md`.

## Formulas

References are `A1` or `$A$1`. Ranges are `A1:B3`. Operators are `+ - * / ^ %` and `&` for text. Comparisons are `= <> < > <= >=`.

Functions: `SUM`, `AVERAGE` (or `AVG`), `MIN`, `MAX`, `COUNT`, `COUNTA`, `ROUND`, `ABS`, `INT`, `IF`, `AND`, `OR`, `NOT`, `LEN`, `LEFT`, `RIGHT`, `MID`, `CONCAT`, `TODAY`, `DATE`, `YEAR`, `MONTH`, `DAY`, `INDEX`, `MATCH`, `XLOOKUP`, `SUMIF`, `COUNTIF`, `IFERROR`. `SUMIF` and `COUNTIF` treat `*` as any ending, `?` as one character, and `~` as an escape. `MATCH(12, A1:A10, 1)` is the closest number, not an exact match.

`IF` and `IFERROR` evaluate only the branch they take. `DATE` returns an Excel serial (1 is 1900-01-01), not a formatted day. A range larger than 100,000 cells is `#NUM!`. Errors are `#DIV/0!`, `#VALUE!`, `#NAME?`, `#REF!`, `#N/A`, `#CYCLE!`, and `#NUM!`.

Argument separator is `,` or `;`. Decimal point in a formula is `.`. A literal cell may also use the desktop's decimal mark.

## Commands

These need no display. Each accepts `--json` and exits 0 or 1. Errors go to stderr.

```
omasheet new <file.omasheet>
omasheet check <file>
omasheet eval <file>
omasheet export <file> <out.csv|out.xlsx>
omasheet skill install
```

`check` fails when the file cannot be read or any formula is an error. `eval` prints each filled cell as `A1<tab>value`. `export` to CSV writes computed values and does not modify the workbook. Text that would look like a formula in the CSV is prefixed with `'`. `export` to `.xlsx` writes formulas and simple formats.

`omasheet open [file]` and `omasheet [file]` open the window.
