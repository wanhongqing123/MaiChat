#pragma once
#include <functional>
#include <vector>

class QString;
class QWidget;
struct MaiToolSpec;

// Source-independent welcome. Choosing a sample only edits the current draft.
QWidget* createCreatorWelcome(QWidget* parent, const std::vector<MaiToolSpec>& tools,
                              std::function<void(const QString&)> fillDraft);
void updateCreatorWelcome(QWidget* welcome, const std::vector<MaiToolSpec>& tools);
