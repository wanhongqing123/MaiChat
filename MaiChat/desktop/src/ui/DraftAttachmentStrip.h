#pragma once

#include "ui/ClickableImageLabel.h"
#include "ui/UiZoom.h"
#include "ui/UiPalette.h"
#include "ui/MessageImageLoader.h"
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <functional>
#include <utility>

// One strip for local references, image pixels and uploads. The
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

    // Local references and transfers share only their presentation. The
    // caller retains the original path, type and send policy.
    void addPath(const QString& path, bool image, std::function<void()> removeItem) {
        if (!image) {
            addFile(path, std::move(removeItem));
            return;
        }
        auto* preview = addItem(tr("图片"), std::move(removeItem), path);
        preview->setText(tr("加载中…"));
        MessageImageLoader::instance().load(path, preview->size() * 2, preview,
            [preview](const QPixmap& pixmap) { showImage(preview, pixmap.toImage()); },
            [preview] { preview->setText(tr("预览失败")); });
    }

    void addFile(const QString& path, std::function<void()> removeItem) {
        const QFileInfo file(path);
        const auto full = QDir::toNativeSeparators(path);
        const auto name = file.fileName().isEmpty() ? full : file.fileName();
        auto* preview = addItem(name, std::move(removeItem));
        preview->setToolTip(full.toHtmlEscaped());
        preview->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        preview->setContentsMargins(UiZoom::s(39), 0, UiZoom::s(22), UiZoom::s(18));
        auto font = preview->font();
        font.setWeight(QFont::DemiBold);
        UiZoom::setFont(preview, UiZoom::TextRole::Detail, font);
        UiZoom::setStyle(preview, "QLabel#draftFileThumbnail{border:1px solid #d7dce5;border-radius:10px;background:#fafafa;}");
        preview->setText(preview->fontMetrics().elidedText(name, Qt::ElideMiddle, UiZoom::s(151)));

        auto* size = new QLabel(preview);
        size->setObjectName("draftFileSize");
        size->setGeometry(UiZoom::s(39), UiZoom::s(32), UiZoom::s(156), UiZoom::s(22));
        UiZoom::setFont(size, UiZoom::TextRole::Metadata, font);
        UiZoom::setStyle(size, "color:#737b89;background:transparent;border:none;");
        size->setText(file.isDir() ? tr("文件夹") : QLocale().formattedDataSize(file.size(), 1, QLocale::DataSizeSIFormat));
        preview->setAccessibleDescription(size->text());

        // Draw an outline at the same scale on Windows and macOS.
        auto* icon = new QLabel(preview);
        icon->setGeometry(UiZoom::s(10), UiZoom::s(19), UiZoom::s(22), UiZoom::s(26));
        QPixmap pixels(icon->size() * 2);
        pixels.setDevicePixelRatio(2);
        pixels.fill(Qt::transparent);
        QPainter painter(&pixels);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(icon->width()/22., icon->height()/26.);
        painter.setPen(QPen(UiPalette::resolveColor(QColor("#576a87")), 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath outline;
        outline.moveTo(4, 4); outline.lineTo(13, 4); outline.lineTo(18, 9);
        outline.lineTo(18, 22); outline.lineTo(4, 22); outline.closeSubpath();
        outline.moveTo(13, 4); outline.lineTo(13, 9); outline.lineTo(18, 9);
        painter.drawPath(outline);
        painter.end();
        icon->setPixmap(pixels);
    }

    // Creator and connector drafts already own the pixels. QImage shares
    // their storage until a write, so no file or full-size pixmap is needed.
    void addImage(const QString& label, const QImage& pixels, std::function<void()> removeItem) {
        showImage(addItem(label, std::move(removeItem), {}, pixels), pixels);
    }

private:
    QLabel* addItem(const QString& label, std::function<void()> removeItem,
                    const QString& path = {}, const QImage& pixels = {}) {
        const bool image = !path.isEmpty() || !pixels.isNull();
        const auto open = [this, revision = revision_, pixels](const QString& original, QWidget* source) {
            // A removed thumbnail can still receive a release before deleteLater.
            if (revision != revision_ || !source->isVisible()) return;
            auto* host = dynamic_cast<ImagePreviewHost*>(source->window());
            if (!host) return;
            if (!original.isEmpty()) return host->openImagePreview(original, source, nullptr);
            const auto pixmap = QPixmap::fromImage(pixels);
            host->openImagePreview({}, source, &pixmap);
        };
        QLabel* preview = image ? new ClickableImageLabel(path, open, widget()) : new QLabel(widget());
        preview->setTextFormat(Qt::PlainText);
        preview->setObjectName(image ? "draftImageThumbnail" : "draftFileThumbnail");
        preview->setFixedSize(UiZoom::s(image ? 76 : 216), UiZoom::s(64));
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

    QHBoxLayout* row_ = nullptr;
    quint64 revision_ = 0;
};
