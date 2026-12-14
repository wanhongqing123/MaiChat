#pragma once
#include <QWidget>

// Construct lazily. Opening the page never starts an external program.
class HostCodexPage final : public QWidget {
  public:
    explicit HostCodexPage(const QString& account, QWidget* parent = nullptr);
};
