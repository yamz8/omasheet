#pragma once

#include <QString>
#include <QStringList>

bool isCliCommand(const QString &word);
QString cliSummary();
int runCli(const QStringList &arguments);
