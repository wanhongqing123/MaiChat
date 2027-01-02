#pragma once
#include "ui/ConnectorCommandButton.h"
#include "ui/UiZoom.h"
#include <QJsonArray>
#include <QLabel>
#include <QTimer>
#include <QLayout>

// Local and remote controls display only the owner's confirmed mode. Never
// parse /status markdown or assume a selection survived a rebind.
class WorkModePicker {
public:
    static QString labelFor(const QString& id, const QString& title) {
        if (id == "default") return QObject::tr("默认");
        if (id == "plan") return QObject::tr("计划");
        if (id == "auto") return QObject::tr("自动");
        if (id == "accept-edits" || id == "acceptEdits" || id == "accept_edits") return QObject::tr("接受修改");
        return title.isEmpty() ? id : title;
    }
    void reset() {
        ++revision_;
        pending_ = false;
        ready_ = false;
    }
    bool available() const { return ready_ && !pending_; }

    void read(ConnectorCommandButton* commands, QPushButton* section, QLabel* label,
              QWidget* options, QWidget* popup, std::function<void(QString)> refresh) {
        if (pending_) return;
        commands_ = commands;
        section_ = section;
        label_ = label;
        options_ = options;
        popup_ = popup;
        refresh_ = std::move(refresh);
        section_->show();
        request({});
    }
private:
    void request(const QString& value) {
        pending_ = true;
        section_->setEnabled(false);
        label_->setText(value.isEmpty() ? QObject::tr("正在读取") : QObject::tr("正在切换"));
        const auto reply = [this, guard = QPointer(commands_), revision = ++revision_, value](QJsonObject result) {
            if (!guard || revision != revision_ || !pending_) return;
            pending_ = false;
            ready_ = false;
            const auto current = result["mode"].toString();
            while (auto* item = options_->layout()->takeAt(0)) {
                item->widget()->hide();
                item->widget()->setObjectName({});
                item->widget()->deleteLater();
                delete item;
            }
            label_->setText(QObject::tr("未确认"));
            if (result["ok"].toBool()) {
                // Codex exposes the two session_control actions. Google supplies
                // an explicit list, including an empty list if unavailable.
                const auto choices = result.contains("modes") ? result["modes"].toArray() :
                    QJsonArray{QJsonObject{{"id","default"}}, QJsonObject{{"id","plan"}}};
                for (const auto& item : choices) {
                    const auto id = item.toObject()["id"].toString();
                    if (id.isEmpty() || choices.size() > 32) continue;
                    const auto name = labelFor(id, item.toObject()["title"].toString());
                    auto* option = new QPushButton(name, options_);
                    option->setObjectName("workModeOption-" + id);
                    option->setFixedHeight(UiZoom::s(38));
                    option->setCheckable(true);
                    option->setChecked(id == current);
                    options_->layout()->addWidget(option);
                    if (id == current) {
                        ready_ = true;
                        label_->setText(name);
                    }
                    QObject::connect(option, &QPushButton::clicked, commands_, [this, option, current, revision, id] {
                        option->setChecked(id == current);
                        if (revision != revision_ || !section_->isEnabled() || !option->isVisible()) return;
                        popup_->hide();
                        if (id != current) request(id);
                    });
                }
            }
            section_->setAccessibleName(QObject::tr("工作模式，%1").arg(label_->text()));
            refresh_(!value.isEmpty() && (!ready_ || value != current) ?
                result["error"].toString(QObject::tr("工作模式未确认，请重新打开设置")) : QString());
        };
        QTimer::singleShot(32000, commands_, [reply] { reply({}); });
        commands_->workMode(value, reply);
    }
    ConnectorCommandButton* commands_ = nullptr;
    QPushButton* section_ = nullptr;
    QLabel* label_ = nullptr;
    QWidget *options_ = nullptr, *popup_ = nullptr;
    std::function<void(QString)> refresh_;
    quint64 revision_ = 0;
    bool pending_ = false, ready_ = false;
};
