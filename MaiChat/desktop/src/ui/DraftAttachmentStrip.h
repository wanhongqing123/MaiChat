#pragma once

#include "ui/UiZoom.h"
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <functional>
#include <utility>

// One presentation for native image pixels and remote upload drafts. The
// composer owns the draft and decides which attachment a removal affects.
class DraftAttachmentStrip final : public QScrollArea {
public:
    explicit DraftAttachmentStrip(QWidget* parent) : QScrollArea(parent) {
        setObjectName("creatorImageStrip");
        setStyleSheet("QScrollArea#creatorImageStrip { background:transparent; }");
        setFrameShape(QFrame::NoFrame);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setFixedHeight(UiZoom::s(82));
        setWidgetResizable(true);
        auto* content = new QWidget(this);
        row_ = new QHBoxLayout(content);
        row_->setSizeConstraint(QLayout::SetMinAndMaxSize);
        row_->setAlignment(Qt::AlignLeft);
        row_->setContentsMargins(0, 0, 0, 0);
        setWidget(content);
        content->setAutoFillBackground(false);
        viewport()->setAutoFillBackground(false);
        hide();
    }

    void clearItems() {
        ++revision_;
        while (auto* item = row_->takeAt(0)) {
            item->widget()->hide();
            item->widget()->deleteLater();
            delete item;
        }
    }

    QLabel* addItem(const QString& label, std::function<void()> removeItem, bool image = true) {
        auto* preview = new QLabel(widget());
        preview->setTextFormat(Qt::PlainText);
        preview->setObjectName(image ? "draftImageThumbnail" : "draftFileThumbnail");
        preview->setFixedSize(UiZoom::s(image ? 76 : 156), UiZoom::s(64));
        preview->setAlignment(Qt::AlignCenter);
        preview->setAccessibleName(label);
        auto* remove = new QPushButton(QStringLiteral("×"), preview);
        remove->setObjectName(image ? "removeDraftImage" : "removeDraftFile");
        remove->setAccessibleName(tr("移除%1").arg(label));
        remove->setFixedSize(UiZoom::s(20), UiZoom::s(20));
        remove->move(preview->width() - remove->width(), 0);
        UiZoom::setStyle(remove, QStringLiteral("background:#373737;color:white;border:0;border-radius:10px;"));
        connect(remove, &QPushButton::clicked, this, [this, revision = revision_, removeItem = std::move(removeItem)] {
            if (revision == revision_) removeItem();
        });
        row_->addWidget(preview);
        return preview;
    }

    static void showImage(QLabel* preview, const QImage& image) {
        auto scaled = image.scaled(preview->size() * 2, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        scaled.setDevicePixelRatio(2);
        preview->setPixmap(QPixmap::fromImage(std::move(scaled)));
    }

private:
    QHBoxLayout* row_ = nullptr;
    quint64 revision_ = 0;
};
