#pragma once
#include "ui/ComposerTextEdit.h"
#include <QPushButton>
#include <functional>

// The presentation library hands the editor to its desktop host. Neither
// remote sessions nor provider adapters receive microphone data or ASR keys.
class ComposerDictationHost {
public:
    virtual ~ComposerDictationHost() = default;
    using Update = std::function<void(const QString&)>;
    virtual Update installDictation(ComposerTextEdit*, QPushButton* commands, QPushButton* send,
                                    QPushButton* stop) = 0;
};

// Bind once per editor. An empty target revokes outstanding transcription
// before the same widget is reused for another room or an approval prompt.
class ComposerDictation {
public:
    void update(ComposerTextEdit* editor, QPushButton* commands, QPushButton* send,
                QPushButton* stop, const QString& target) {
        if (!update_ && !target.isEmpty()) {
            if (auto* host = dynamic_cast<ComposerDictationHost*>(editor->window()))
                update_ = host->installDictation(editor, commands, send, stop);
        }
        if (update_) update_(target);
    }
    void reset() { if (update_) update_({}); }
private:
    ComposerDictationHost::Update update_;
};
