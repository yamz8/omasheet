#include "functions.h"

#include <QHash>

namespace {
QHash<QString, SheetFunction> &functions() {
    static QHash<QString, SheetFunction> table;
    return table;
}
}

void registerSheetFunction(const QString &name, SheetFunction function) {
    functions().insert(name.toUpper(), std::move(function));
}

bool callSheetFunction(const QString &name, const FunctionCall &call, SheetValue *result) {
    const auto it = functions().constFind(name.toUpper());
    if (it == functions().cend())
        return false;
    *result = it.value()(call);
    return true;
}
