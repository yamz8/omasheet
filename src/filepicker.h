#pragma once

#include <QObject>
#include <QUrl>

// Open and save go through the desktop portal, never Qt's own dialog. Tests
// inject a fake so the window can be driven without a portal.
class FilePicker : public QObject {
    Q_OBJECT

public:
    explicit FilePicker(QObject *parent = nullptr) : QObject(parent) {}
    ~FilePicker() override = default;

public slots:
    virtual void openSheet() = 0;
    virtual void saveSheet(const QUrl &suggestedUrl) = 0;

signals:
    void openSelected(const QUrl &url);
    void saveSelected(const QUrl &url);
    void cancelled();
    void failed(const QString &message);
};
