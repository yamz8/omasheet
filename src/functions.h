#pragma once

#include "formula.h"

#include <QString>
#include <QVector>

#include <functional>

// A function added by another file. Built-ins (SUM, IF, …) stay in the formula
// engine and win if a name collides. New functions register themselves from a
// src/*.cpp file; CMake picks the file up with no edit to CMakeLists.txt.
struct FunctionCall {
    int argc = 0;
    std::function<SheetValue(int index)> valueAt;
    std::function<bool(int index)> isRange;
    // Visits a value or every cell of a range. Returns the first error, or empty.
    std::function<SheetValue(int index, const std::function<void(const SheetValue &)> &visit)> each;
    // A value is 1 by 1. Offsets below are 0-based from the top-left of a range.
    std::function<bool(int index, int *rows, int *columns)> shape;
    std::function<SheetValue(int index, int row, int column)> at;
};

using SheetFunction = std::function<SheetValue(const FunctionCall &call)>;

void registerSheetFunction(const QString &name, SheetFunction function);
bool callSheetFunction(const QString &name, const FunctionCall &call, SheetValue *result);
