#pragma once
#include <QJsonObject>
#include <QPointer>
#include <QPushButton>
#include <functional>

class ComposerTextEdit;
class QDialog;

// Own the composer affordance and its result. The binding supplies execution
// and must change identity when a viewer changes room or login.
class ConnectorCommandButton final : public QPushButton {
public:
    using Reply = std::function<void(QJsonObject)>;
    using Handler = std::function<void(QString, QString, Reply)>;
    explicit ConnectorCommandButton(ComposerTextEdit* editor);
    void bind(const QString& identity, Handler handler, QPushButton* settings = nullptr);
    bool consume(const QString& text);

private:
    void menu();
    void run(const QString& name, const QString& argument, bool fromMenu);
    void display(const QString& name, const QString& output);
    ComposerTextEdit* editor_;
    QPointer<QPushButton> settings_;
    QPointer<QDialog> result_;
    QString identity_;
    Handler handler_;
    quint64 serial_ = 0;
};
