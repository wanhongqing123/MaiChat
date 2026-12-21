// Shared local/remote tool disclosure. The panel owns the transcript position;
// this widget keeps the same compact presentation and detail layout in both.
#pragma once

#include <QFrame>
#include <QPushButton>
#include <QString>
#include <QStringList>

class QVBoxLayout;
class AgentToolGroupChevron;

QString agentToolStateText(const QString& state);
// Display-only name; protocol names and routing IDs remain unchanged.
QString agentToolDisplayName(const QString& tool);
// Names correspond to the same group as states. Older snapshots without names
// keep their status-only summary rather than guessing an execution category.
enum class AgentToolOrigin { NativeAgent, External };
QString agentToolGroupTitle(const QStringList& states, const QStringList& tools = {},
                            AgentToolOrigin origin = AgentToolOrigin::NativeAgent);

// Captured IM cards and every Creator run member share exactly one hit
// target, label and geometric chevron. Source callbacks own expansion.
class AgentToolDisclosure final : public QPushButton {
public:
    explicit AgentToolDisclosure(QWidget* parent);
    void present(const QString& title, bool expanded);
private:
    AgentToolGroupChevron* arrow_ = nullptr;
};

class AgentToolGroupWidget : public QFrame {
public:
    explicit AgentToolGroupWidget(const QString& id, QWidget* parent = nullptr);

    const QString& id() const;
    void addDetail(QWidget* detail);
    // Removed details follow the existing local card lifecycle: hide now and
    // delete after the current event, so delayed UI callbacks remain safe.
    void removeDetail(QWidget* detail);
    int detailCount() const;
    virtual void setExpanded(bool expanded);
    bool isExpanded() const;
    void setTitle(const QString& title);
    QPushButton* disclosureButton() const;

protected:
    // Runs before a user toggle. Local groups clear their approval auto-expand
    // marker here without duplicating the common disclosure click handler.
    virtual void disclosureClicked();

private:
    void refreshTitle();

    QString id_;
    QString title_;
    AgentToolDisclosure* summary_ = nullptr;
    QWidget* details_ = nullptr;
    QVBoxLayout* detailsLayout_ = nullptr;
    bool expanded_ = false;
};
