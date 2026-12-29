// 文件作用：桌面端共用界面；FilePreviewDialog 负责对话框呈现、确认交互和结果回传，本文件给出其声明。
// 类型关系：FilePreviewDialog final : public QDialog；审阅时可据此追踪父类、接口或回调契约。
// 对外边界：本文件给出 FilePreviewDialog 的类型和函数声明；参数、返回值和对象生命周期以此为准。
// 公开入口：FilePreviewDialog。
#pragma once

#include <QDialog>
#include <QList>
#include <QPoint>
#include <QRect>
#include <QSize>
#include <QString>

class QFrame;
class QLabel;
class QTextBrowser;
class MarkdownView;

// Markdown / HTML 附件的预览窗。
//
// 存在的理由与 AppMessageDialog / AppTextInputDialog 相同：带系统标题栏的裸 QDialog
// 会挂上「?」帮助按钮、把文件名在标题栏和面板里重复显示两遍，摆在这套界面里格格不入。
// 这里沿用同一套无边框圆角面板。
//
// 与那两个小弹窗不同的是：文档预览窗口大、停留久，去掉系统标题栏后必须自己补回
// 「拖动」和「缩放」，否则窗口被钉死在屏幕中央，比原生样式更难用。
//
// 缩放要四条边都能拖，不能只给右下角一个 grip：无边框窗口没有系统缩放边框，
// 而那个 grip 又几乎看不见，用户会以为这个窗口根本不能调大小。
class FilePreviewDialog final : public QDialog {
    Q_OBJECT

public:
    enum class ContentFormat { Html, Markdown };
    // Markdown 保留原文交给共用 MarkdownView；HTML 保留富文本预览。
    FilePreviewDialog(const QString& displayName, const QString& content, QWidget* parent = nullptr,
                      ContentFormat format = ContentFormat::Html);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void buildUi(const QString& displayName, const QString& content, ContentFormat format);
    void applyStyle();
    void updateElidedTitle();
    QSize contentAwareInitialSize();
    // pos 为对话框坐标。返回空表示这个位置不在缩放判定带上。
    Qt::Edges resizeEdgesAt(const QPoint& pos) const;
    bool beginResize(const QPoint& globalPos, const QPoint& localPos);
    void updateResize(const QPoint& globalPos);
    void applyResizeCursor(const QPoint& localPos);
    bool handlePanelMouseEvent(QEvent* event);
    QFrame* panel_ = nullptr;
    QWidget* header_ = nullptr;
    QLabel* title_ = nullptr;
    QTextBrowser* content_ = nullptr;
    MarkdownView* markdownView_ = nullptr;
    QString fullTitle_;
    QString markdownSource_;
    QPoint dragOffset_;
    bool dragging_ = false;
    Qt::Edges resizeEdges_;
    QRect resizeStartGeometry_;
    QPoint resizeStartGlobal_;
};
