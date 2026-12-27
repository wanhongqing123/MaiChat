#pragma once

#include <QDialog>
#include <QString>
#include <atomic>
#include <functional>
#include <memory>

// Only app-owned roots, supplied by the host. The workspace is read-only.
class DesktopStorageDialog final : public QDialog {
public:
    struct Roots { QString temporary, cache, workspace; };
    DesktopStorageDialog(Roots roots, std::function<bool()> isCurrent, QWidget* parent);
    ~DesktopStorageDialog() override;

private:
    struct Worker;
    std::shared_ptr<Worker> worker_;
    std::function<bool()> isCurrent_;
    class QLabel* estimate_;
    class QLabel* total_;
    class QLabel* notice_;
    class QWidget* rows_;
    class QPushButton* preview_;
    class QPushButton* refresh_;
    bool busy_ = false;
    void scan(const QString& target = {});
    void clean();
    void setBusy(bool busy);
};
