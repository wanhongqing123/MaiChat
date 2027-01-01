#pragma once

#include <QLabel>
#include <QMouseEvent>
#include <functional>
#include <utility>

// Draft strips can live several panels below the desktop window. Let the
// window own the same modal preview and return animation as sent images.
class ImagePreviewHost {
public:
    virtual ~ImagePreviewHost() = default;
    virtual void openImagePreview(const QString& path, QWidget* source, const QPixmap* pixels) = 0;
};

// Both message and draft thumbnails keep their original source separate
// from the display pixmap. Releasing outside the label cancels the click.
class ClickableImageLabel final : public QLabel {
public:
    explicit ClickableImageLabel(QString imagePath, std::function<void(const QString&, QWidget*)> onClick,
                                 QWidget* parent = nullptr)
        : QLabel(parent), imagePath_(std::move(imagePath)), onClick_(std::move(onClick)) {
        setCursor(Qt::PointingHandCursor);
    }

    void setImagePath(const QString& path) {
        imagePath_ = path;
    }

protected:
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && rect().contains(event->pos()) && onClick_) {
            onClick_(imagePath_, this);
            event->accept();
            return;
        }
        QLabel::mouseReleaseEvent(event);
    }

private:
    QString imagePath_;
    std::function<void(const QString&, QWidget*)> onClick_;
};
