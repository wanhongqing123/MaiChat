#pragma once
#include <QJsonObject>
#include <QPointer>
#include <QStringList>
#include <QPushButton>
#include <functional>

class ComposerTextEdit;
class MarkdownView;

// Own the composer affordance and its result. The binding supplies execution
// and must change identity when a viewer changes room or login.
class ConnectorCommandButton final : public QPushButton {
public:
    using Reply = std::function<void(QJsonObject)>;
    using Handler = std::function<void(QString, QString, Reply)>;
    explicit ConnectorCommandButton(ComposerTextEdit* editor, MarkdownView* timeline);
    void bind(const QString& identity, Handler handler, QPushButton* settings = nullptr, QStringList supported = {});
    bool consume(const QString& text);
    // Internal settings requests share the room binding, never the text parser.
    void workMode(const QString& value, Reply reply) {
        if (handler_ && !identity_.isEmpty()) handler_("mode", value, std::move(reply));
        else reply({});
    }
    std::function<void()> beforeDisplay;

private:
    void menu();
    void run(const QString& name, const QString& argument, bool fromMenu);
    void display(const QString& name, const QString& output);
    ComposerTextEdit* editor_;
    QPointer<QPushButton> settings_;
    MarkdownView* timeline_;
    QStringList supported_;
    QStringList resultRows_;
    QString identity_;
    Handler handler_;
    quint64 serial_ = 0;
};
