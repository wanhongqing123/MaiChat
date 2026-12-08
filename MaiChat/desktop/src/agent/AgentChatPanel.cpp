// 文件作用：桌面端创作中心和 Agent 会话；AgentChatPanel 负责面板呈现、输入处理和状态反馈，本文件给出其实现。
// 主要入口：isCurrentSession、sessionId、setModelLabel、setOpenVideoCallback。
// 直接依赖：MaiPathGuard.h、agent/AgentController.h、markdown/MarkdownView.h、ui/ComposerResizeSplitter.h；实现与这些接口协作。
#include "ui/UiPalette.h"
#include "agent/AgentChatPanel.h"
#include "agent/AgentTaskButton.h"
#include "ui/MessageContextMenu.h"
#include "ui/ConversationHistoryTrigger.h"
#include "agent/AgentSessionTaskDialog.h"
#include "agent/AgentContextUsagePresentation.h"
#include "ui/DesktopRasterImage.h"

#include "ui/DesktopCameraDialog.h"
#include "ui/DesktopAudioPlayback.h"
#include "ui/DesktopMusicPlayerDialog.h"
#include "MaiVideoCircleClient.h"
#include "MaiCloudModelCatalog.h"

#include <QAbstractTextDocumentLayout>
#include <QAction>
#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFrame>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QProgressBar>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMimeDatabase>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QMap>
#include <QPolygonF>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSaveFile>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QUuid>
#include <QSplitter>
#include <QStackedLayout>
#include <QStandardPaths>
#include <QStyle>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextDocument>
#include <QTextEdit>
#include <QTextFragment>
#include <QTextImageFormat>
#include <QTextLayout>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <atomic>
#include <functional>
#include <type_traits>
#include <variant>

#include "MaiPathGuard.h"
#include "MaiAgentSendFileTool.h"
#include "MaiIMHistoryFormat.h"
#include "MaiQuestionTranscript.h"
#include "agent/AgentController.h"
#include "agent/AgentDocumentThumbnailView.h"
#include "agent/AgentToolGroupWidget.h"
#include "agent/AgentToolDetailRow.h"
#include "agent/StarterCatalog.h"
#include "markdown/MarkdownView.h"
#include "ui/ComposerResizeSplitter.h"
#include "ui/ComposerTextEdit.h"
#include "ui/ImagePreviewDialog.h"
#include "ui/MainWindow.h"
#include "ui/MessageImageLoader.h"
#include "ui/PdfPreviewDialog.h"
#include "ui/UiZoom.h"

namespace {

// Opt-in timings contain phase names and durations only, never session IDs or
// message/media contents. Normal conversation switching does not emit them.
class ConversationLoadProfile {
public:
    explicit ConversationLoadProfile(const char* operation) : operation_(operation) {
        if (qEnvironmentVariableIsSet("MAICHAT_SESSION_SWITCH_PROFILE")) timer_.start();
    }
    void mark(const char* phase) {
        if (!timer_.isValid()) return;
        const qint64 elapsed = timer_.nsecsElapsed() / 1000;
        qInfo("session_switch operation=%s phase=%s us=%lld", operation_, phase, elapsed - previous_);
        previous_ = elapsed;
    }
private:
    const char* operation_;
    QElapsedTimer timer_;
    qint64 previous_ = 0;
};

// 配色取自 MainWindow.cpp，别在这儿另起一套。
const char* const kInk = "#171717";
const char* const kInkSoft = "#737373";
const char* const kInkFaint = "#a3a3a3";
const char* const kLine = "#dedede";
const char* const kLineSoft = "#f0f0f0";
const char* const kAccent = "#171717";
const char* const kDanger = "#c62828";
const QString kComposerVideoPrefix = QStringLiteral("maichat-video:");
const QString kComposerFilePrefix = QStringLiteral("maichat-file:");

QThreadPool* composerMediaImportPool() {
    // Called on the GUI thread. Local composer I/O must not queue behind shared
    // network jobs, and destroying a panel must not join its in-flight copy.
    static QPointer<QThreadPool> pool;
    if (!pool) {
        pool = new QThreadPool(qApp);
        pool->setObjectName(QStringLiteral("agentComposerMediaImportPool"));
        pool->setMaxThreadCount(2);
    }
    return pool;
}

void removeComposerMediaDirectory(const QString& destination) {
    if (destination.isEmpty()) return;
    const QString directory = QFileInfo(destination).absolutePath();
    composerMediaImportPool()->start([directory] { QDir(directory).removeRecursively(); });
}

QString copyComposerMediaFile(const QString& source, const QString& directory,
                              const QString& destination, bool removeSourceAfterCopy,
                              const std::shared_ptr<std::atomic<bool>>& canceled) {
    const bool copied = [&] {
        if (canceled->load() || !QDir().mkpath(directory)) return false;
        QFile input(source);
        QSaveFile output(destination);
        if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly)) return false;
        while (!input.atEnd()) {
            if (canceled->load()) return false;
            const QByteArray bytes = input.read(1024 * 1024);
            if (bytes.isEmpty() || output.write(bytes) != bytes.size()) return false;
        }
        return !canceled->load() && output.commit();
    }();
    // Only clipboard files created by this panel grant ownership of the source.
    if (removeSourceAfterCopy) QFile::remove(source);
    if (!copied || canceled->load()) {
        QDir(directory).removeRecursively();
        return {};
    }
    return destination;
}

// Include every persisted field, with explicit lengths between strings. A
// completed message may change without receiving a new ID; cached widgets can
// be retained only when this complete snapshot still matches the store.
QByteArray storedMessageFingerprint(const MaiMessage& message) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto number = [&hash](qint64 value) {
        hash.addData(QByteArray::number(value));
        hash.addData(":", 1);
    };
    const auto text = [&hash, &number](const std::string& value) {
        number(static_cast<qint64>(value.size()));
        hash.addData(value.data(), static_cast<int>(value.size()));
    };
    text(message.id);
    number(static_cast<int>(message.role));
    number(message.created);
    number(message.completed);
    number(message.contextImportOrigin.has_value());
    if (message.contextImportOrigin) {
        text(message.contextImportOrigin->sourceKey);
        text(message.contextImportOrigin->sourceId);
    }
    number(static_cast<qint64>(message.parts.size()));
    for (const MaiMessagePart& part : message.parts) {
        text(part.id);
        number(part.created);
        number(static_cast<qint64>(part.body.index()));
        std::visit(
            [&](const auto& body) {
                using Body = std::decay_t<decltype(body)>;
                if constexpr (std::is_same_v<Body, MaiTextPart> || std::is_same_v<Body, MaiReasoningPart>) {
                    text(body.text);
                } else if constexpr (std::is_same_v<Body, MaiImagePart> || std::is_same_v<Body, MaiVideoPart>) {
                    text(body.path);
                    text(body.mimeType);
                } else if constexpr (std::is_same_v<Body, MaiQuotePart>) {
                    text(body.messageId);
                    text(body.preview);
                } else if constexpr (std::is_same_v<Body, MaiToolPart>) {
                    text(body.tool);
                    text(body.callId);
                    text(body.input);
                    text(body.output);
                    text(body.error);
                    number(static_cast<int>(body.state));
                }
            },
            part.body);
    }
    return hash.result();
}

QStringList storedMessageShape(const MaiMessage& message) {
    QStringList shape{QString::number(static_cast<int>(message.role))};
    for (const MaiMessagePart& part : message.parts)
        shape.append(QString::number(static_cast<qulonglong>(part.body.index())) + QLatin1Char(':') +
                     QString::fromStdString(part.id));
    return shape;
}

QString videoResourceName(const QString& path) {
    return kComposerVideoPrefix + QUrl::fromLocalFile(QFileInfo(path).absoluteFilePath()).toString(QUrl::FullyEncoded);
}

QString videoPathFromResource(const QString& name) {
    return name.startsWith(kComposerVideoPrefix) ? QUrl(name.mid(kComposerVideoPrefix.size())).toLocalFile()
                                                 : QString();
}

QString composerResourcePath(const QString& name) {
    if (name.startsWith(kComposerVideoPrefix)) return videoPathFromResource(name);
    if (name.startsWith(kComposerFilePrefix))
        return QUrl(name.mid(kComposerFilePrefix.size())).toLocalFile();
    return name;
}


QString videoMimeType(const QString& path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QStringLiteral("mp4")) return QStringLiteral("video/mp4");
    if (suffix == QStringLiteral("mov")) return QStringLiteral("video/quicktime");
    if (suffix == QStringLiteral("webm")) return QStringLiteral("video/webm");
    const QString detected = QMimeDatabase().mimeTypeForFile(path).name().toLower();
    return detected.startsWith(QStringLiteral("video/")) ? detected : QString();
}

QImage videoDraftImage(const QImage& source) {
    QImage preview(480, 270, QImage::Format_ARGB32_Premultiplied);
    preview.fill(UiPalette::resolveColor(QColor(QStringLiteral("#171717"))));
    QPainter painter(&preview);
    painter.setRenderHint(QPainter::Antialiasing);
    if (!source.isNull()) {
        const QImage fitted = source.scaled(preview.size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        painter.drawImage(QRect(QPoint(0, 0), preview.size()), fitted,
                          QRect((fitted.width() - preview.width()) / 2, (fitted.height() - preview.height()) / 2,
                                preview.width(), preview.height()));
    }
    painter.setBrush(QColor(0, 0, 0, 160));
    painter.setPen(Qt::NoPen);
    painter.drawEllipse(QPointF(240, 120), 30, 30);
    painter.setBrush(Qt::white);
    QPolygonF triangle;
    triangle << QPointF(231, 104) << QPointF(231, 136) << QPointF(258, 120);
    painter.drawPolygon(triangle);
    return preview;
}

std::string toUtf8(const QString& text) {
    const QByteArray bytes = text.toUtf8();
    return std::string(bytes.constData(), static_cast<std::size_t>(bytes.size()));
}

QString fromUtf8(const std::string& text) {
    return QString::fromUtf8(text.data(), static_cast<int>(text.size()));
}

QString defaultWorkspaceDirectory(const QString& preferred, bool configured) {
    if (configured) {
        if (preferred.isEmpty()) return {};
        if (QDir(preferred).isRoot() || !QDir().mkpath(preferred) || !QFileInfo(preferred).isWritable()) return {};
        return QDir(preferred).canonicalPath();
    }
    const QStringList roots = {
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation),
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation),
        QDir::homePath(),
    };
    for (const QString& root : roots) {
        if (root.isEmpty() || QDir(root).isRoot()) continue;
        const QString workspace = QDir(root).filePath(QStringLiteral("Workspace"));
        if (!QDir().mkpath(workspace) || !QFileInfo(workspace).isWritable()) continue;
        return QDir(workspace).canonicalPath();
    }
    return {};
}

struct LocalMediaMention {
    QString path;
    bool video = false;
};

QVector<LocalMediaMention> localMediaMentions(const QString& text, const QString& workspace) {
    if (text.size() > 100000 || workspace.isEmpty()) return {};
    static const QRegularExpression code(QStringLiteral(R"rx(`([^`\r\n]+)`)rx"),
                                         QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression bare(
        QStringLiteral(R"rx([^\s`()<>\[\]{}"'“”‘’,，。;；:：|]+?\.(?:mp4|mov|wav|mp3|m4a|aac)(?![A-Za-z0-9_.]))rx"),
        QRegularExpression::CaseInsensitiveOption);
    QVector<LocalMediaMention> mentions;
    QSet<QString> seen;
    bool fenced = false;
    const auto add = [&](const QString& raw) {
        const QString name = raw.trimmed();
        const QString path = fromUtf8(maiResolvePathWithinRoot(toUtf8(workspace), toUtf8(name)));
        const QFileInfo file(path);
        if (path.isEmpty() || !file.isFile() || file.size() <= 0 || seen.contains(path)) return;
        const QString suffix = file.suffix().toLower();
        const bool video = suffix == QStringLiteral("mp4") || suffix == QStringLiteral("mov");
        const bool audio = suffix == QStringLiteral("wav") || suffix == QStringLiteral("mp3") ||
                           suffix == QStringLiteral("m4a") || suffix == QStringLiteral("aac");
        if (!video && !audio) return;
        seen.insert(path);
        mentions.push_back({path, video});
    };
    for (const QString& line : text.split(QLatin1Char('\n'), Qt::KeepEmptyParts)) {
        if (line.trimmed().startsWith(QStringLiteral("```"))) {
            fenced = !fenced;
            continue;
        }
        if (fenced || line.startsWith(QStringLiteral("    "))) continue;
        QVector<QPair<int, int>> codeRanges;
        auto quoted = code.globalMatch(line);
        while (quoted.hasNext()) {
            const auto match = quoted.next();
            codeRanges.push_back({match.capturedStart(), match.capturedEnd()});
            add(match.captured(1));
            if (mentions.size() > 4) return {};
        }
        auto unquoted = bare.globalMatch(line);
        while (unquoted.hasNext()) {
            const auto match = unquoted.next();
            const bool insideCode = std::any_of(codeRanges.cbegin(), codeRanges.cend(), [&](const auto& range) {
                return match.capturedStart() < range.second && match.capturedEnd() > range.first;
            });
            if (insideCode) continue;
            add(match.captured());
            if (mentions.size() > 4) return {};
        }
    }
    return mentions;
}

QString toolPrimaryArgument(const QString& tool, const QString& arguments) {
    const QJsonDocument document = QJsonDocument::fromJson(arguments.toUtf8());
    if (!document.isObject()) return arguments.simplified();
    const QJsonObject object = document.object();
    if (tool == QStringLiteral("write_stdin")) {
        const QJsonValue session = object.value(QStringLiteral("session_id"));
        return session.isDouble() ? QStringLiteral("命令会话 %1").arg(session.toInt()) : QString();
    }
    if (tool == QStringLiteral("maichat_broadcast_text")) {
        QStringList recipients;
        for (const QJsonValue& value : object.value(QStringLiteral("peer_ids")).toArray())
            recipients.append(value.toString());
        return recipients.join(QStringLiteral("、"));
    }
    const QString key = tool == QStringLiteral("shell")               ? QStringLiteral("command")
                        : tool == QStringLiteral("exec_command")      ? QStringLiteral("cmd")
                        : tool == QStringLiteral("file_glob")         ? QStringLiteral("pattern")
                        : tool == QStringLiteral("file_grep")         ? QStringLiteral("pattern")
                        : tool == QStringLiteral("curl_fetch")        ? QStringLiteral("url")
                        : tool.startsWith(QStringLiteral("maichat_")) ? QStringLiteral("peer_id")
                                                                      : QStringLiteral("path");
    return object.value(key).toString().simplified();
}

// 结构化参数转成多行文本：长字符串字段（命令、脚本、正文）直接显示原文，
// 短字段用"键: 值"，嵌套结构用紧凑 JSON 并截断。解析失败退回原文。
// 目的是让详情块可读：原始 JSON 的引号、转义换行和包装字段全部去掉。
QString formatToolArguments(const QString& arguments) {
    const QJsonDocument document = QJsonDocument::fromJson(arguments.toUtf8());
    if (!document.isObject()) return arguments.trimmed();
    const QJsonObject object = document.object();
    if (object.isEmpty()) return QStringLiteral("{}");
    QStringList lines;
    for (const QString& key : object.keys()) {
        const QJsonValue value = object.value(key);
        if (value.isString()) {
            const QString text = value.toString();
            if (text.contains(QLatin1Char('\n')) || text.size() > 64)
                lines << key + QStringLiteral(":\n") + text;
            else
                lines << key + QStringLiteral(": ") + text;
            continue;
        }
        if (value.isDouble()) {
            const double number = value.toDouble();
            lines << key + QStringLiteral(": ") +
                          (number == static_cast<double>(static_cast<qlonglong>(number))
                               ? QString::number(static_cast<qlonglong>(number))
                               : QString::number(number));
        } else if (value.isBool()) {
            lines << key + QStringLiteral(": ") + (value.toBool() ? QStringLiteral("true")
                                                                  : QStringLiteral("false"));
        } else if (value.isNull() || value.isUndefined()) {
            lines << key + QStringLiteral(": null");
        } else {
            const QJsonDocument nested(value.isArray() ? QJsonDocument(value.toArray())
                                                       : QJsonDocument(value.toObject()));
            QString compact = QString::fromUtf8(nested.toJson(QJsonDocument::Compact));
            if (compact.size() > 240) compact = compact.left(240) + QStringLiteral("…");
            lines << key + QStringLiteral(": ") + compact;
        }
    }
    return lines.join(QLatin1Char('\n'));
}

QString toolActionText(const QString& tool, const QString& argument, MaiToolState state, bool waitingForUser) {
    QString action;
    if (waitingForUser) {
        action = QStringLiteral("等待批准");
    } else if (state == MaiToolState::Running || state == MaiToolState::Pending) {
        action = QStringLiteral("正在运行");
    } else if (state == MaiToolState::Error) {
        action = QStringLiteral("运行失败");
    } else {
        action = QStringLiteral("已运行");
    }

    const QString target = argument.isEmpty() ? tool : argument;
    QString text = action + QLatin1Char(' ') + target;
    if (text.size() > 120) text = text.left(117) + QStringLiteral("…");
    return text;
}

bool isPaidGenerationTool(const QString& tool) {
    return tool == QStringLiteral("wan_video") || tool == QStringLiteral("wan_image") ||
           tool == QStringLiteral("seedance_video") || tool == QStringLiteral("seedream_image") ||
           tool == QStringLiteral("glm_image") || tool == QStringLiteral("kling_bailian_video") ||
           tool == QStringLiteral("kling_bailian_image") || tool == QStringLiteral("minimax_video") ||
           tool == QStringLiteral("minimax_image");
}

QString videoTaskManagementAction(const QString& tool, const QString& arguments) {
    if (tool != QStringLiteral("wan_video") && tool != QStringLiteral("seedance_video") &&
        tool != QStringLiteral("kling_bailian_video") && tool != QStringLiteral("minimax_video"))
        return {};
    const QJsonObject input = QJsonDocument::fromJson(arguments.toUtf8()).object();
    const QString action = input.value(QStringLiteral("action")).toString();
    const bool providerCanCancel = tool == QStringLiteral("wan_video") || tool == QStringLiteral("seedance_video") ||
                                   tool == QStringLiteral("kling_bailian_video");
    return action == QStringLiteral("delete") || (providerCanCancel && action == QStringLiteral("cancel")) ? action
                                                                                                           : QString{};
}

QString paidGenerationTitle(const QString& tool, const QString& arguments) {
    const QJsonObject input = QJsonDocument::fromJson(arguments.toUtf8()).object();
    const bool video = tool == QStringLiteral("wan_video") || tool == QStringLiteral("seedance_video") ||
                       tool == QStringLiteral("kling_bailian_video") || tool == QStringLiteral("minimax_video");
    const bool revision = input.value(QStringLiteral("action")).toString() == QStringLiteral("revise") ||
                          input.value(QStringLiteral("mode")).toString() == QStringLiteral("edit") ||
                          input.value(QStringLiteral("mode")).toString() == QStringLiteral("extend") ||
                          input.value(QStringLiteral("task_mode")).toString() == QStringLiteral("edit") || false;
    return QStringLiteral("确认%1%2")
        .arg(revision ? QStringLiteral("编辑") : QStringLiteral("生成"),
             video ? QStringLiteral("视频") : QStringLiteral("图片"));
}

QString paidGenerationDetail(const QString& tool, const QString& arguments) {
    const QJsonObject input = QJsonDocument::fromJson(arguments.toUtf8()).object();
    QString provider = QStringLiteral("Seedream");
    if (tool == QStringLiteral("wan_video") || tool == QStringLiteral("wan_image"))
        provider = QStringLiteral("万相");
    else if (tool == QStringLiteral("seedance_video"))
        provider = QStringLiteral("Seedance");
    else if (tool == QStringLiteral("glm_image"))
        provider = QStringLiteral("GLM");
    else if (tool == QStringLiteral("kling_bailian_video") || tool == QStringLiteral("kling_bailian_image"))
        provider = QStringLiteral("可灵 · 百炼");
    else if (tool == QStringLiteral("minimax_video") || tool == QStringLiteral("minimax_image"))
        provider = QStringLiteral("海螺 / MiniMax");
    QString request = input.value(QStringLiteral("message")).toString().trimmed();
    if (request.isEmpty()) request = input.value(QStringLiteral("prompt")).toString().trimmed();
    QStringList specifications;
    const QString model = input.value(QStringLiteral("model")).toString();
    if (tool == QStringLiteral("seedance_video")) {
        if (model == QStringLiteral("doubao-seedance-2-0-fast-260128"))
            specifications.push_back(QStringLiteral("Seedance 2.0 Fast"));
        else if (model == QStringLiteral("doubao-seedance-2-0-mini-260615"))
            specifications.push_back(QStringLiteral("Seedance 2.0 Mini"));
        else if (model == QStringLiteral("doubao-seedance-2-0-260128"))
            specifications.push_back(QStringLiteral("Seedance 2.0"));
        else if (model == QStringLiteral("doubao-seedance-2-5-260628"))
            specifications.push_back(QStringLiteral("Seedance 2.5"));
        else
            specifications.push_back(model.isEmpty() && input.value(QStringLiteral("action")).toString() ==
                                                            QStringLiteral("revise")
                                         ? QStringLiteral("沿用上一任务型号")
                                         : (model.isEmpty() ? QStringLiteral("Seedance 2.0 Mini") : model));
    }
    if (model == QStringLiteral("MiniMax-H3") || model == QStringLiteral("MiniMax-H3-Max"))
        specifications.push_back(model == QStringLiteral("MiniMax-H3-Max") ? QStringLiteral("H3 Max")
                                                                           : QStringLiteral("H3"));
    if (tool == QStringLiteral("minimax_image"))
        specifications.push_back(model == QStringLiteral("image-01-live") ? QStringLiteral("Image-01 Live")
                                                                          : QStringLiteral("Image-01"));
    if (tool == QStringLiteral("kling_bailian_video") || tool == QStringLiteral("kling_bailian_image"))
        specifications.push_back(model.contains(QStringLiteral("omni")) ? QStringLiteral("可灵 V3 Omni")
                                 : model.contains(QStringLiteral("turbo")) ||
                                         (model.isEmpty() && tool == QStringLiteral("kling_bailian_video"))
                                     ? QStringLiteral("可灵 V3 Turbo")
                                     : QStringLiteral("可灵 V3"));
    const QJsonObject production = input.value(QStringLiteral("production")).toObject();
    const int duration =
        input.value(QStringLiteral("duration")).toInt(production.value(QStringLiteral("duration")).toInt());
    if (duration > 0) specifications.push_back(QStringLiteral("%1 秒").arg(duration));
    if (input.value(QStringLiteral("source_duration_seconds")).isDouble())
        specifications.push_back(
            QStringLiteral("源片 %1 秒")
                .arg(input.value(QStringLiteral("source_duration_seconds")).toDouble(), 0, 'f', 1));
    QString resolution = input.value(QStringLiteral("resolution")).toString();
    if (resolution.isEmpty()) resolution = production.value(QStringLiteral("resolution")).toString();
    if (!resolution.isEmpty()) specifications.push_back(resolution);
    QString ratio = input.value(QStringLiteral("ratio")).toString();
    if (ratio.isEmpty()) ratio = production.value(QStringLiteral("ratio")).toString();
    if (!ratio.isEmpty())
        specifications.push_back(ratio == QStringLiteral("adaptive") ? QStringLiteral("按素材比例") : ratio);
    const bool virtualAvatar = !input.value(QStringLiteral("virtual_avatar_asset_id")).toString().isEmpty();
    if (virtualAvatar) specifications.push_back(QStringLiteral("平台虚拟人像"));
    if (!input.value(QStringLiteral("authorized_portrait_asset_id")).toString().isEmpty())
        specifications.push_back(QStringLiteral("已授权真人形象"));
    const QJsonArray registeredAssets = input.value(QStringLiteral("reference_asset_ids")).toArray();
    if (!registeredAssets.isEmpty())
        specifications.push_back(QStringLiteral("已登记参考素材 %1 张").arg(registeredAssets.size()));
    int strictFrameAssets = input.value(QStringLiteral("first_frame_asset_id")).toString().isEmpty() ? 0 : 1;
    if (!input.value(QStringLiteral("last_frame_asset_id")).toString().isEmpty()) ++strictFrameAssets;
    if (strictFrameAssets > 0) specifications.push_back(QStringLiteral("已登记严格帧 %1 张").arg(strictFrameAssets));
    if (!input.value(QStringLiteral("video_asset_id")).toString().isEmpty())
        specifications.push_back(QStringLiteral("已登记视频素材"));
    const QString assetGroupType = input.value(QStringLiteral("asset_group_type")).toString();
    if (!assetGroupType.isEmpty())
        specifications.push_back(assetGroupType == QStringLiteral("LivenessFace") ? QStringLiteral("真人授权素材组")
                                                                                  : QStringLiteral("虚拟素材组"));
    if (!input.value(QStringLiteral("size")).toString().isEmpty())
        specifications.push_back(input.value(QStringLiteral("size")).toString());
    QJsonArray images = input.value(QStringLiteral("local_image_paths")).toArray();
    if (images.isEmpty()) images = input.value(QStringLiteral("image_paths")).toArray();
    int imageCount = images.size();
    if (!input.value(QStringLiteral("image_path")).toString().isEmpty() ||
        !input.value(QStringLiteral("image_url")).toString().isEmpty() ||
        !input.value(QStringLiteral("first_frame")).toString().isEmpty())
        ++imageCount;
    if (!input.value(QStringLiteral("last_frame_path")).toString().isEmpty() ||
        !input.value(QStringLiteral("last_frame")).toString().isEmpty())
        ++imageCount;
    int videoCount = !input.value(QStringLiteral("video_path")).toString().isEmpty() ||
                             !input.value(QStringLiteral("video_asset_id")).toString().isEmpty() ||
                             !input.value(QStringLiteral("video_task_id")).toString().isEmpty() ||
                             !input.value(QStringLiteral("video_url")).toString().isEmpty() ||
                             !input.value(QStringLiteral("reference_video_path")).toString().isEmpty() ||
                             !input.value(QStringLiteral("reference_video")).toString().isEmpty()
                         ? 1
                         : 0;
    int audioCount = !input.value(QStringLiteral("reference_audio_path")).toString().isEmpty() ||
                             !input.value(QStringLiteral("reference_audio")).toString().isEmpty()
                         ? 1
                         : 0;
    const QJsonArray content = input.value(QStringLiteral("content")).toArray();
    for (const QJsonValue& item : content) {
        const QString type = item.toObject().value(QStringLiteral("type")).toString();
        if (type == QStringLiteral("image_url")) ++imageCount;
        if (type == QStringLiteral("video_url")) ++videoCount;
        if (type == QStringLiteral("audio_url")) ++audioCount;
    }
    if (imageCount > 0) specifications.push_back(QStringLiteral("参考图片 %1 张").arg(imageCount));
    if (videoCount > 0) specifications.push_back(QStringLiteral("参考视频 %1 个").arg(videoCount));
    if (audioCount > 0) specifications.push_back(QStringLiteral("参考音频 %1 个").arg(audioCount));
    const bool authorizedPortrait = !input.value(QStringLiteral("authorized_portrait_asset_id")).toString().isEmpty();
    const bool usesRegisteredAsset = !registeredAssets.isEmpty() || strictFrameAssets > 0 ||
                                     !input.value(QStringLiteral("video_asset_id")).toString().isEmpty();
    QString detail = usesRegisteredAsset ? QStringLiteral(
                                               "将使用已登记的参考素材；平台仍会审核。确认后提交给%"
                                               "1，可能消耗模型额度。")
                                               .arg(provider)
                     : virtualAvatar     ? QStringLiteral(
                                               "将使用平台虚拟人像，不保留真实人物长相"
                                               "。确认后提交给%1，可能消耗模型额度。")
                                               .arg(provider)
                     : authorizedPortrait
                         ? QStringLiteral("将使用已授权真人形象。确认后提交给%1，可能消耗模型额度。").arg(provider)
                         : QStringLiteral("确认后将提交给%1，可能消耗模型额度。").arg(provider);
    if (!request.isEmpty()) detail += QStringLiteral("\n\n") + request;
    if (!specifications.isEmpty()) detail += QStringLiteral("\n\n") + specifications.join(QStringLiteral(" · "));
    return detail;
}

QLabel* makeLabel(const QString& text, UiZoom::TextRole role, const char* color, bool bold = false) {
    auto* label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    // 换行标签必须让布局按"给定宽度算高度"来量，否则它只按一行高算。
    label->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::MinimumExpanding);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QFont font = label->font();
    font.setPixelSize(UiZoom::textPixels(role));
    font.setBold(bold);
    UiZoom::setFont(label, role, font);
    UiPalette::setStyleSheet(label, QStringLiteral("color:%1;background:transparent;").arg(color));
    return label;
}

// Native buttons provide keyboard/accessibility behavior; their size must come
// from the wrapping child labels instead of QPushButton's single-line text hint.
class WelcomeToolRow final : public QPushButton {
public:
    explicit WelcomeToolRow(QWidget* parent) : QPushButton(parent) {
        QSizePolicy policy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        policy.setHeightForWidth(true);
        setSizePolicy(policy);
        setAutoDefault(false);
    }

    QSize sizeHint() const override {
        return layout() ? layout()->totalSizeHint() : QPushButton::sizeHint();
    }
    QSize minimumSizeHint() const override {
        return layout() ? layout()->totalMinimumSize() : QPushButton::minimumSizeHint();
    }
    int heightForWidth(int width) const override {
        return layout() ? layout()->totalHeightForWidth(width) : QPushButton::heightForWidth(width);
    }
};

// Keep the scroll area and composer stable when session/model capabilities
// change. Only the passive directory content is replaced, and only when its
// actual public declarations differ; no tool or model request runs here.
class WelcomeView final : public QScrollArea {
public:
    WelcomeView(QWidget* parent, std::function<void(const QString&)> fillDraft)
        : QScrollArea(parent), fillDraft_(std::move(fillDraft)) {
        setObjectName(QStringLiteral("agentWelcomeView"));
        setFrameShape(QFrame::NoFrame);
        setWidgetResizable(true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        // The welcome list is a separate scroll area from MarkdownView. Give
        // it the same quiet thumb and suppress platform arrow/line buttons;
        // otherwise Windows exposes native boxed arrows beside the cards.
        const auto theme = MarkdownTheme::standard(1.0);
        UiZoom::setStyle(this, QStringLiteral(
            "QScrollArea#agentWelcomeView{background:#ffffff;border:0;}"
            "QScrollBar:vertical{background:transparent;width:8px;margin:0;}"
            "QScrollBar::handle:vertical{background:%1;border-radius:4px;min-height:24px;}"
            "QScrollBar::handle:vertical:hover{background:%2;}"
            "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{"
            "height:0;border:0;background:transparent;}"
            "QScrollBar::up-arrow:vertical,QScrollBar::down-arrow:vertical{image:none;}"
            "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:transparent;}")
            .arg(theme.scrollBarHandle.name(), theme.scrollBarHandleHover.name()));
    }

    void setTools(const std::vector<MaiToolSpec>& tools) {
        QStringList declarations;
        for (const auto& tool : tools)
            declarations.append(QString::fromStdString(tool.name) + QChar(0) +
                                QString::fromStdString(tool.description));
        if (widget() && declarations == declarations_) return;
        declarations_ = declarations;
        const int previousScroll = verticalScrollBar()->value();
        auto* canvas = new QWidget(this);
        canvas->setObjectName(QStringLiteral("agentWelcomeCanvas"));
        auto* canvasLayout = new QVBoxLayout(canvas);
        canvasLayout->setSizeConstraint(QLayout::SetMinimumSize);
        canvasLayout->setContentsMargins(UiZoom::s(20), UiZoom::s(24), UiZoom::s(20), UiZoom::s(24));
        auto* centered = new QHBoxLayout;
        centered->addStretch(0);
        auto* content = new QWidget(canvas);
        content->setMaximumWidth(UiZoom::s(1100));
        content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        auto* contentLayout = new QVBoxLayout(content);
        contentLayout->setSizeConstraint(QLayout::SetMinimumSize);
        contentLayout->setContentsMargins(0, 0, 0, 0);
        contentLayout->setSpacing(0);

        auto* sparkle = makeLabel(QStringLiteral("✦"), UiZoom::TextRole::Display, kAccent, true);
        sparkle->setObjectName(QStringLiteral("agentWelcomeSparkle"));
        sparkle->setAlignment(Qt::AlignCenter);
        sparkle->setFixedSize(UiZoom::s(36), UiZoom::s(36));
        sparkle->setTextInteractionFlags(Qt::NoTextInteraction);
        UiZoom::setStyle(
            sparkle, QStringLiteral("QLabel#agentWelcomeSparkle{background:#f0f0f0;color:#171717;border-radius:15px;}"));
        contentLayout->addWidget(sparkle, 0, Qt::AlignHCenter);
        auto* heading = makeLabel(QStringLiteral("从这里开始创作"), UiZoom::TextRole::Title, kInk, true);
        heading->setObjectName(QStringLiteral("agentWelcomeHeading"));
        heading->setAlignment(Qt::AlignCenter);
        heading->setTextInteractionFlags(Qt::NoTextInteraction);
        contentLayout->addSpacing(UiZoom::s(10));
        contentLayout->addWidget(heading);
        contentLayout->addSpacing(UiZoom::s(12));

        auto* instruction = makeLabel(
            QStringLiteral("可以直接说“使用某工具帮我完成……”；写清工具名、目标和完成条件。点击条目只填入草稿，编辑后再发送。"),
            UiZoom::TextRole::Detail, kInkSoft);
        instruction->setObjectName(QStringLiteral("agentWelcomeInstruction"));
        instruction->setTextInteractionFlags(Qt::NoTextInteraction);
        contentLayout->addWidget(instruction);
        contentLayout->addSpacing(UiZoom::s(6));
        auto* boundary = makeLabel(
            QStringLiteral("工具是否可用取决于当前平台与配置；不支持或找不到目标时，请说明原因，不要换其他方式反复尝试。"),
            UiZoom::TextRole::Metadata, kInkSoft);
        boundary->setObjectName(QStringLiteral("agentWelcomeBoundary"));
        boundary->setTextInteractionFlags(Qt::NoTextInteraction);
        contentLayout->addWidget(boundary);
        contentLayout->addSpacing(UiZoom::s(14));

        const auto features = desktopStarterCatalog(tools);
        for (const StarterEntry& feature : features) {
            auto* button = new WelcomeToolRow(content);
            button->setObjectName(QStringLiteral("agentWelcomeFeature"));
            button->setProperty("toolNames", feature.toolNames);
            button->setAccessibleName(feature.name);
            const QString toolText = feature.toolNames.isEmpty()
                                         ? QString()
                                         : QStringLiteral("可用工具：%1").arg(feature.toolNames.join(QStringLiteral("、")));
            button->setAccessibleDescription(feature.purpose + QLatin1Char('\n') + toolText + QLatin1Char('\n') +
                                             feature.example);
            button->setCursor(Qt::PointingHandCursor);
            UiZoom::setStyle(button, QStringLiteral(
                "QPushButton#agentWelcomeFeature{background:#ffffff;border:1px solid #ededed;border-radius:10px;}"
                "QPushButton#agentWelcomeFeature:hover{background:#fafafa;border-color:#dedede;}"
                "QPushButton#agentWelcomeFeature:focus{border-color:#171717;}"
                "QPushButton#agentWelcomeFeature:pressed{background:#f5f5f5;}"));
            auto* rowLayout = new QHBoxLayout(button);
            rowLayout->setContentsMargins(UiZoom::s(14), UiZoom::s(10), UiZoom::s(14), UiZoom::s(10));
            rowLayout->setSpacing(UiZoom::s(12));
            auto* symbol = makeLabel(feature.symbol, UiZoom::TextRole::Detail, kAccent, true);
            symbol->setAlignment(Qt::AlignCenter);
            symbol->setTextInteractionFlags(Qt::NoTextInteraction);
            symbol->setAttribute(Qt::WA_TransparentForMouseEvents);
            symbol->setFixedSize(UiZoom::s(28), UiZoom::s(28));
            UiPalette::setStyleSheet(symbol,
                UiZoom::scaleQss(QStringLiteral("QLabel{background:#f5f5f5;color:#171717;border-radius:7px;}")));
            rowLayout->addWidget(symbol, 0, Qt::AlignTop);
            auto* textLayout = new QVBoxLayout;
            textLayout->setSpacing(UiZoom::s(3));
            auto* name = makeLabel(feature.name, UiZoom::TextRole::Detail, kInk, true);
            name->setObjectName(QStringLiteral("agentWelcomeFeatureName"));
            auto* purpose = makeLabel(feature.purpose, UiZoom::TextRole::Detail, kInkSoft);
            purpose->setObjectName(QStringLiteral("agentWelcomeFeaturePurpose"));
            auto* example = makeLabel(feature.example, UiZoom::TextRole::Metadata, kAccent);
            example->setObjectName(QStringLiteral("agentWelcomeFeatureExample"));
            QList<QLabel*> labels{name, purpose};
            if (!toolText.isEmpty()) {
                auto* available = makeLabel(toolText, UiZoom::TextRole::Metadata, kInkSoft);
                available->setObjectName(QStringLiteral("agentWelcomeFeatureTools"));
                labels.append(available);
            }
            labels.append(example);
            for (QLabel* label : labels) {
                label->setMinimumWidth(0);
                label->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
                label->setTextInteractionFlags(Qt::NoTextInteraction);
                // Text belongs to the button's hit target, including after wrapping.
                label->setAttribute(Qt::WA_TransparentForMouseEvents);
                textLayout->addWidget(label);
            }
            rowLayout->addLayout(textLayout, 1);
            QObject::connect(button, &QPushButton::clicked, button, [fillDraft = fillDraft_, text = feature.example] {
                if (fillDraft) fillDraft(text);
            });
            contentLayout->addWidget(button);
            contentLayout->addSpacing(UiZoom::s(6));
        }
        centered->addWidget(content, 1);
        centered->addStretch(0);
        canvasLayout->addLayout(centered);
        canvasLayout->addStretch(1);
        setWidget(canvas);
        verticalScrollBar()->setValue(previousScroll);
    }

private:
    const std::function<void(const QString&)> fillDraft_;
    QStringList declarations_;
};

void applyAgentMenuStyle(QMenu* menu) {
    if (menu == nullptr) return;
    menu->setWindowFlags(menu->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    menu->setAttribute(Qt::WA_TranslucentBackground);
    menu->setToolTipsVisible(true);
    // Mark the actual menu surface so zoom refreshes retain the shared outline.
    if (menu->objectName().isEmpty()) menu->setObjectName(QStringLiteral("agentComposerMenu"));
    menu->setProperty("maichatPopupSurface", true);
    menu->setProperty("maichatPopupRole", QStringLiteral("message"));
    UiZoom::setStyle(menu, QStringLiteral(R"(
        QMenu {
            background: #ffffff;
            border: 1px solid #dedede;
            border-radius: 10px;
            padding: 6px;
        }
        QMenu::item {
            background: transparent;
            color: #404040;
            font-size: @metadata;
            padding: 8px 34px 8px 12px;
            border-radius: 6px;
        }
        QMenu::item:selected {
            background: #f5f5f5;
            color: #171717;
        }
        QMenu::item:checked {
            color: #171717;
            font-weight: 700;
        }
        QMenu::indicator {
            width: 8px;
            height: 8px;
            margin-left: 9px;
        }
        QMenu::indicator:checked {
            background: #171717;
            border-radius: 4px;
        }
    )"));
}

QIcon makeComposerActionIcon(bool stop, const QColor& color) {
    constexpr int kRender = 48;
    QPixmap pixmap(kRender, kRender);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(color, 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    if (stop) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawRoundedRect(QRectF(14, 14, 20, 20), 3, 3);
    } else {
        // 与 IM 输入栏和移动端保持一致；18px 简单上箭头比复杂纸飞机更容易识别为发送。
        painter.drawLine(QPointF(24, 38), QPointF(24, 10));
        painter.drawLine(QPointF(13, 21), QPointF(24, 10));
        painter.drawLine(QPointF(35, 21), QPointF(24, 10));
    }
    painter.end();
    return QIcon(pixmap);
}

// Enter 发送，Shift+Enter 换行。
//
// 得自己拦 keyPressEvent：QTextEdit 默认把 Enter 当换行，而这个框是多行的，
// 不拦的话用户每轮都得去点发送按钮。
class PromptEdit final : public ComposerTextEdit {
public:
    explicit PromptEdit(QWidget* parent = nullptr) : ComposerTextEdit(parent) {}
    std::function<void()> onSubmit;
    std::function<void()> onUserTextInput;
    std::function<void(const QString&)> onOpenVideo;

    void setMimeHandler(std::function<bool(const QMimeData*)> handler) {
        if (!handler) {
            ComposerTextEdit::setMimeHandler({});
            return;
        }
        // Observe the existing handler's result, not advertised MIME formats:
        // invalid image data may legitimately fall back to ordinary text.
        ComposerTextEdit::setMimeHandler([this, handler = std::move(handler)](const QMimeData* source) {
            mimeHandled_ = handler(source);
            return mimeHandled_;
        });
    }

private:
    bool mimeHandled_ = false;

protected:
    // File-drop negotiation and editor-frame forwarding are shared with IM in
    // ComposerTextEdit; this class only observes MIME consumption for user edits.
    void mouseDoubleClickEvent(QMouseEvent* event) override {
        const QTextCursor clicked = cursorForPosition(event->pos());
        const QString path = videoPathFromResource(clicked.charFormat().toImageFormat().name());
        if (!path.isEmpty() && onOpenVideo) {
            onOpenVideo(path);
            return;
        }
        ComposerTextEdit::mouseDoubleClickEvent(event);
    }
    void keyPressEvent(QKeyEvent* event) override {
        const bool isEnter = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
        if (isEnter && !(event->modifiers() & Qt::ShiftModifier)) {
            if (onSubmit) onSubmit();
            return;
        }
        const auto modifiers = event->modifiers();
        const bool shortcut = (modifiers & Qt::MetaModifier) ||
                              ((modifiers & Qt::ControlModifier) && !(modifiers & Qt::AltModifier));
        const QString keyText = event->text();
        const bool textInput = !shortcut && (isEnter ||
            std::any_of(keyText.cbegin(), keyText.cend(), [](QChar value) { return value.isPrint(); }));
        const int revision = document()->revision();
        QTextEdit::keyPressEvent(event);
        if (textInput && document()->revision() != revision && onUserTextInput) onUserTextInput();
    }
    void inputMethodEvent(QInputMethodEvent* event) override {
        const bool committed = !event->commitString().isEmpty();
        const int revision = document()->revision();
        QTextEdit::inputMethodEvent(event);
        if (committed && document()->revision() != revision && onUserTextInput) onUserTextInput();
    }
    void insertFromMimeData(const QMimeData* source) override {
        // Observe the same plain-text path as paste/drop, not textChanged:
        // restored drafts and delayed media markers must not acknowledge errors.
        const bool textInput = source && !hasLocalUrls(source) &&
            !isReadOnly() && canInsertFromMimeData(source) &&
            (source->hasText() ? !source->text().isEmpty()
                              : source->hasFormat("text/markdown") && !source->data("text/markdown").isEmpty());
        // QTextControl wraps drops in an outer edit block, so revision may not
        // advance until after this call returns. An accepted nonempty text MIME
        // insertion is the user action, including equal-length replacements.
        mimeHandled_ = false;
        ComposerTextEdit::insertFromMimeData(source);
        if (textInput && !mimeHandled_ && onUserTextInput) onUserTextInput();
    }
};

}  // namespace

// 助手的回答不再有自己的部件。
//
// 原来每个回答是一个 QTextBrowser，走 MarkdownRenderer 出 HTML 交给
// QTextDocument 排。 那条路受 CSS 子集限制（行内
// padding、块级圆角、border-left、复选框都不支持），
// 而且每条消息一个部件，几百条之后滚动会卡。现在整个展示区是一个 MarkdownView，
// 自己排自己画，按可见区裁剪。

// ── 思考条 ──────────────────────────────────────────────────────
//
// 一行淡色文字，不是灰色药丸——对齐 Codex 那个「用时 1m 10s ›」。
// 它是回答的注脚，不该有自己的容器和背景，那会让它看起来像一条独立消息。
// ── 子任务 ──────────────────────────────────────────────────────
//
// 一个子 Agent 一张卡，**原地更新**，不往下刷新行。
//
// 为什么不把子任务的正文铺进主对话流：一屏里三个 agent 同时说话，谁也读不下去。
// 而且那本来就不是父在说话——父要的是结论，结论会通过 wait_agent 回到父这边，
// 正常出现在它的回答里。这张卡只回答一个问题：**它现在在干什么、干完没有。**
class AgentChatPanel::SubAgentCard final : public QFrame {
public:
    explicit SubAgentCard(QWidget* parent = nullptr) : QFrame(parent) {
        // 和 ToolCard 一样按 id 选：QLabel 本身是 QFrame 的子类，
        // 按类型选会把卡里每个标签也套上边框。
        setObjectName(QStringLiteral("agentSubTaskCard"));
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto* column = new QVBoxLayout(this);
        column->setContentsMargins(UiZoom::s(12), UiZoom::s(10), UiZoom::s(12), UiZoom::s(10));
        column->setSpacing(UiZoom::s(6));

        auto* head = new QHBoxLayout;
        head->setSpacing(UiZoom::s(8));
        name_ = makeLabel(QString(), UiZoom::TextRole::Metadata, kInk, true);
        name_->setObjectName(QStringLiteral("agentSubTaskTitle"));
        name_->setWordWrap(false);
        name_->setMinimumWidth(0);
        name_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        state_ = makeLabel(QString(), UiZoom::TextRole::Metadata, kInkFaint);
        state_->setObjectName(QStringLiteral("agentSubTaskState"));
        state_->setWordWrap(false);
        state_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        disclosure_ = new QPushButton(QStringLiteral("›"), this);
        disclosure_->setObjectName(QStringLiteral("agentSubTaskDisclosure"));
        disclosure_->setCheckable(true);
        disclosure_->setCursor(Qt::PointingHandCursor);
        disclosure_->setFixedSize(UiZoom::s(22), UiZoom::s(22));
        UiPalette::setStyleSheet(disclosure_, QStringLiteral(
            "QPushButton#agentSubTaskDisclosure{background:transparent;border:none;color:#737373;padding:0;}"
            "QPushButton#agentSubTaskDisclosure:hover{color:#171717;}"));
        disclosure_->hide();
        head->addWidget(name_, 1);
        head->addWidget(state_);
        head->addWidget(disclosure_);
        column->addLayout(head);

        // Keep the default progress summary compact. Disclosure reveals the
        // complete bounded preview as selectable plain text, including paths
        // and earlier lines which do not fit in the collapsed summary.
        latest_ = makeLabel(QString(), UiZoom::TextRole::Metadata, kInkSoft);
        latest_->setObjectName(QStringLiteral("agentSubTaskSummary"));
        latest_->setWordWrap(true);
        latest_->setMinimumWidth(0);
        latest_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        latest_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        column->addWidget(latest_);
        connect(disclosure_, &QPushButton::toggled, this, [this](bool expanded) {
            expanded_ = expanded;
            refreshSummary();
        });

        UiZoom::setStyle(this, QStringLiteral("QFrame#agentSubTaskCard{background:#fafafa;border:1px solid %1;"
                                              "border-radius:8px;}")
                                   .arg(kLine));
        refreshSummary();
    }

    void setTask(const QString& name) {
        const QString title = QStringLiteral("子任务 · ") + name;
        if (taskTitle_ == title) return;
        taskTitle_ = title;
        name_->setToolTip(taskTitle_);
        refreshTitle();
    }

    void setState(const QString& state) {
        if (state_->text() == state) return;
        state_->setText(state);
        const char* color = state == QStringLiteral("在跑")   ? kAccent
                            : state == QStringLiteral("完成") ? "#737373"
                                                              : kInkSoft;
        UiPalette::setStyleSheet(state_,
            QStringLiteral("color:%1;background:transparent;border:0;font-weight:600;").arg(QLatin1String(color)));
        state_->setAccessibleName(QStringLiteral("子任务状态：%1").arg(state));
        refreshTitle();
    }

    // 输入是流式 delta，不是完整正文；先保留有限尾部再取末行，
    // 否则最后一个标点 chunk 会把整条进度摘要覆盖成一个标点。
    void appendLatestText(const QString& partId, const QString& text) {
        if (partId != latestPartId_) {
            latestPartId_ = partId;
            latestText_.clear();
        }
        latestText_.append(text);
        if (latestText_.size() > 4096) {
            latestText_ = latestText_.right(4096);
            if (latestText_.at(0).isLowSurrogate()) latestText_.remove(0, 1);
        }
        refreshSummary();
    }

    void replaceLatestText(const QString& partId, const QString& text) {
        latestText_.clear();
        latestPartId_ = partId;
        appendLatestText(partId, text);
    }
    quint64 retainedSourceBytes() const {
        return (quint64(taskTitle_.capacity()) + quint64(latestPartId_.capacity()) +
                quint64(latestText_.capacity())) * sizeof(QChar);
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QFrame::resizeEvent(event);
        refreshTitle();
        refreshSummary();
    }

private:
    void refreshTitle() {
        if (!name_ || !state_ || !disclosure_) return;
        const int available =
            qMax(1, contentsRect().width() - UiZoom::s(24 + 16) - state_->sizeHint().width() - disclosure_->width());
        name_->setText(name_->fontMetrics().elidedText(taskTitle_, Qt::ElideRight, available));
    }

    QString compactSummary(const QString& full) const {
        QString line = full;
        const int newline = line.lastIndexOf(QLatin1Char('\n'));
        if (newline >= 0) line = line.mid(newline + 1).trimmed();
        const int available = qMax(1, contentsRect().width() - UiZoom::s(24));
        QTextLayout measured(line, latest_->font());
        QTextOption option;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        measured.setTextOption(option);
        measured.beginLayout();
        QTextLine first = measured.createLine();
        if (first.isValid()) first.setLineWidth(available);
        const int firstLength = first.isValid() ? first.textLength() : line.size();
        measured.endLayout();
        if (firstLength >= line.size()) return line;
        return line.left(firstLength).trimmed() + QLatin1Char('\n') +
               latest_->fontMetrics().elidedText(line.mid(firstLength).trimmed(), Qt::ElideRight, available);
    }

    void refreshSummary() {
        if (!latest_ || !disclosure_) return;
        const QString full = latestText_.trimmed();
        const QString shown = expanded_ ? full : compactSummary(full);
        if (latest_->text() != shown) latest_->setText(shown);
        latest_->setMaximumHeight(expanded_ ? QWIDGETSIZE_MAX
                                            : latest_->fontMetrics().lineSpacing() * 2 + UiZoom::s(2));
        latest_->setVisible(!full.isEmpty());
        disclosure_->setVisible(!full.isEmpty());
        disclosure_->setText(expanded_ ? QStringLiteral("⌄") : QStringLiteral("›"));
        disclosure_->setAccessibleName(expanded_ ? QStringLiteral("收起子任务摘要") : QStringLiteral("展开子任务摘要"));
        disclosure_->setToolTip(disclosure_->accessibleName());
        refreshTitle();
    }

    QLabel* name_ = nullptr;
    QLabel* state_ = nullptr;
    QLabel* latest_ = nullptr;
    QPushButton* disclosure_ = nullptr;
    QString taskTitle_;
    QString latestPartId_;
    QString latestText_;
    bool expanded_ = false;
};

class AgentChatPanel::ThinkingLine final : public QFrame {
public:
    explicit ThinkingLine(QWidget* parent = nullptr) : QFrame(parent) {
        setObjectName(QStringLiteral("agentThinkingCard"));
        UiPalette::setStyleSheet(this, QStringLiteral("QFrame#agentThinkingCard{background:transparent;border:none;}"));
        auto* column = new QVBoxLayout(this);
        column->setContentsMargins(0, UiZoom::s(2), 0, UiZoom::s(2));
        caption_ = makeLabel(QStringLiteral("正在思考…"), UiZoom::TextRole::Metadata, kInkFaint);
        caption_->setWordWrap(false);
        column->addWidget(caption_);
    }

    void setCaption(const QString& text) {
        caption_->setWordWrap(true);
        caption_->setText(text);
    }

private:
    QLabel* caption_ = nullptr;
};

// ── 工具卡 ──────────────────────────────────────────────────────
//
// 它表示"发生了一件事"，不是"谁说了句话"。做成气泡的话，一轮对话读起来像三个人在说话。
//
// 等授权时它**就地**长出按钮，不弹对话框：弹窗会打断阅读，
// 而且会训练用户条件反射点"允许"——那正是这道闸门要防的事。
class AgentChatPanel::ToolCard final : public QFrame {
public:
    quint64 retainedSourceBytes() const {
        // Collapsed receipts can be much larger than the visible QLabel text.
        return (quint64(tool_.capacity()) + quint64(arguments_.capacity()) + quint64(primaryArgument_.capacity()) +
                quint64(detailText_.capacity()) + quint64(detailSource_.capacity())) * sizeof(QChar);
    }
    explicit ToolCard(QWidget* parent = nullptr) : QFrame(parent) {
        // **必须给它一个 objectName，样式表按 id 选。**
        //
        // QLabel 自己就是 QFrame 的子类，所以 "QFrame{border:...}" 会把卡片里
        // 每一个标签也套上边框和圆角——真机上看到的就是一堆框里套框。
        // 按 id 选只命中这张卡本身。
        setObjectName(QStringLiteral("agentToolCard"));
        auto* column = new QVBoxLayout(this);
        // 只调整卡片视觉留白；现有展开、授权和详情的装配顺序保持一致。
        column->setContentsMargins(UiZoom::s(12), UiZoom::s(10), UiZoom::s(12), UiZoom::s(10));
        column->setSpacing(UiZoom::s(8));

        auto* head = new QHBoxLayout;
        head->setSpacing(UiZoom::s(8));
        icon_ = makeLabel(QStringLiteral("⌘"), UiZoom::TextRole::Metadata, kInkFaint);
        icon_->setWordWrap(false);
        name_ = makeLabel(QString(), UiZoom::TextRole::Metadata, kInkSoft);
        name_->setObjectName(QStringLiteral("agentToolTitle"));
        name_->setWordWrap(false);
        name_->setMinimumWidth(0);
        name_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        QFont nameFont = name_->font();
        nameFont.setWeight(QFont::DemiBold);
        UiZoom::setFont(name_, UiZoom::TextRole::Metadata, nameFont);
        UiZoom::setStyle(name_, QStringLiteral("color:#404040;background:transparent;"));
        state_ = makeLabel(QString(), UiZoom::TextRole::Metadata, kInkFaint);
        state_->setWordWrap(false);
        expand_ = new QPushButton(QStringLiteral("›"));
        expand_->setObjectName(QStringLiteral("agentToolDisclosure"));
        expand_->setCursor(Qt::PointingHandCursor);
        expand_->setFixedSize(UiZoom::s(22), UiZoom::s(22));
        UiPalette::setStyleSheet(expand_,
            UiZoom::scaleQss(QStringLiteral("QPushButton{background:transparent;border:none;color:#a3a3a3;"
                                            "border-radius:7px;padding:0;}"
                                            "QPushButton:hover{background:#f5f5f5;color:#171717;}")));
        expand_->hide();
        head->addWidget(icon_);
        // The title owns the flexible slot; a separate stretch would give an
        // Ignored label zero width even when the card itself fills the column.
        head->addWidget(name_, 1);
        head->addWidget(state_);
        head->addWidget(expand_);
        column->addLayout(head);

        detail_ = makeLabel(QString(), UiZoom::TextRole::Detail, kInk);
        detail_->setObjectName(QStringLiteral("agentToolDetail"));
        detail_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        detail_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        detail_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        detail_->setTextFormat(Qt::PlainText);
        QFont detailFont = detail_->font();
        // UiZoom preserves explicit fixed-font families for the TypeWriter role.
        detailFont.setStyleHint(QFont::TypeWriter);
        detailFont.setFamily(QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
        UiZoom::setFont(detail_, UiZoom::TextRole::Detail, detailFont);
        UiPalette::setStyleSheet(detail_,
            // 浅蓝详情承托原有纯文本，不改变内容、截断规则或懒加载行为。
            UiZoom::scaleQss(QStringLiteral("QLabel#agentToolDetail{background:#fafafa;"
                                            "border:1px solid #ededed;"
                                            "border-radius:10px;color:#171717;padding:12px;}")));
        detail_->hide();
        column->addWidget(detail_);

        approval_ = new QWidget(this);
        auto* buttons = new QHBoxLayout(approval_);
        buttons->setContentsMargins(0, 0, 0, 0);
        buttons->setSpacing(UiZoom::s(7));
        allow_ = new QPushButton(QStringLiteral("允许"));
        deny_ = new QPushButton(QStringLiteral("拒绝"));
        always_ = new QPushButton(QStringLiteral("本会话都允许"));
        UiZoom::setStyle(allow_, QStringLiteral("QPushButton{background:%1;color:#fff;"
                                                "border:none;border-radius:8px;"
                                                "padding:4px 14px;}"
                                                "QPushButton:hover{background:#171717;}")
                                     .arg(kAccent));
        UiZoom::setStyle(deny_, QStringLiteral("QPushButton{background:#fff;color:%1;border:1px solid %2;"
                                               "border-radius:8px;padding:4px 14px;}"
                                               "QPushButton:hover{background:#f5f5f5;}")
                                    .arg(kInk, QStringLiteral("#dedede")));
        UiPalette::setStyleSheet(always_,
            UiZoom::scaleQss(QStringLiteral("QPushButton{background:transparent;color:%1;border:none;"
                                            "padding:4px 6px;text-decoration:underline;}")
                                 .arg(kInkSoft)));
        for (QPushButton* button : {allow_, deny_, always_}) {
            QFont font = button->font();
            font.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Metadata));
            UiZoom::setFont(button, UiZoom::TextRole::Metadata, font);
            button->setCursor(Qt::PointingHandCursor);
            buttons->addWidget(button);
        }
        buttons->addStretch(1);
        approval_->hide();
        column->addWidget(approval_);

        QObject::connect(expand_, &QPushButton::clicked, this, [this] {
            expanded_ = !expanded_;
            if (expanded_) ensureDetail();
            detail_->setVisible(expanded_ && !detailText_.isEmpty());
            expand_->setText(expanded_ ? QStringLiteral("⌄") : QStringLiteral("›"));
        });

        apply(MaiToolState::Pending, false);
    }

    void setCall(const QString& tool, const QString& arguments) {
        tool_ = tool;
        arguments_ = arguments;
        detailDirty_ = true;
        primaryArgument_ = toolPrimaryArgument(tool, arguments);
        refreshSummary();
    }

    void apply(MaiToolState toolState, bool waitingForUser) {
        const char* edge = "#a3a3a3";
        const char* badge = "#f5f5f5";
        QString label;
        const bool wasWaiting = waiting_;
        stateValue_ = toolState;
        waiting_ = waitingForUser;
        if (isPaidGenerationTool(tool_) && wasWaiting && !waitingForUser) {
            expanded_ = false;
            detail_->hide();
            expand_->setText(QStringLiteral("›"));
        }
        switch (toolState) {
            case MaiToolState::Pending:
                edge = waitingForUser ? "#737373" : "#a3a3a3";
                badge = waitingForUser ? "#fafafa" : "#f5f5f5";
                label = waitingForUser ? QStringLiteral("等你点头") : QStringLiteral("排队中");
                break;
            case MaiToolState::Running:
                edge = "#171717";
                badge = "#f5f5f5";
                label = QStringLiteral("执行中…");
                break;
            case MaiToolState::Completed:
                edge = "#737373";
                badge = "#f5f5f5";
                label = QStringLiteral("完成");
                break;
            case MaiToolState::Error:
                edge = "#c62828";
                badge = "#f5f5f5";
                label = QStringLiteral("失败");
                break;
            case MaiToolState::Canceled:
                edge = "#a3a3a3";
                label = QStringLiteral("已取消");
                break;
        }
        state_->setText(label);
        UiZoom::setStyle(state_, QStringLiteral("color:%1;background:%2;border:none;"
                                                "border-radius:9px;padding:3px 8px;")
                                     .arg(edge, badge));
        UiZoom::setStyle(this, QStringLiteral("QFrame#agentToolCard{background:#ffffff;"
                                              "border:1px solid #ededed;border-radius:13px;}"));
        UiZoom::setStyle(icon_, QStringLiteral("color:%1;background:%2;border:none;"
                                               "border-radius:8px;padding:4px 6px;")
                                    .arg(edge, badge));
        approval_->setVisible(waitingForUser);
        always_->setVisible(waitingForUser && allowForSession_ && !rememberOnApproval_ && !isVideoTaskManagement());
        if (waitingForUser && !allowForSession_) {
            expanded_ = true;
            ensureDetail();
            detail_->setVisible(!detailText_.isEmpty());
            expand_->setText(QStringLiteral("⌄"));
        }
        refreshSummary();
    }

    void setApprovalBehavior(bool allow, bool rememberOnApproval, int fileCount) {
        allowForSession_ = allow;
        rememberOnApproval_ = rememberOnApproval;
        if (isRealValidationLink())
            allow_->setText(QStringLiteral("生成验证链接"));
        else if (isVideoTaskManagement())
            allow_->setText(videoTaskManagementAction(tool_, arguments_) == QStringLiteral("delete")
                                ? QStringLiteral("确认删除")
                                : QStringLiteral("确认取消任务"));
        else if (isPaidGenerationTool(tool_))
            allow_->setText(paidGenerationTitle(tool_, arguments_).contains(QStringLiteral("编辑"))
                                ? QStringLiteral("确认编辑")
                                : QStringLiteral("确认生成"));
        else
            allow_->setText(rememberOnApproval ? QStringLiteral("允许并记住") : QStringLiteral("允许"));
        deny_->setText(isVideoTaskManagement()                                 ? QStringLiteral("返回")
                       : isPaidGenerationTool(tool_) || isRealValidationLink() ? QStringLiteral("取消")
                                                                               : QStringLiteral("拒绝"));
        always_->setText(fileCount == 1  ? QStringLiteral("本会话允许此文件")
                         : fileCount > 1 ? QStringLiteral("本会话允许这些文件")
                                         : QStringLiteral("本会话都允许"));
        always_->setVisible(waiting_ && allowForSession_ && !rememberOnApproval_ && !isRealValidationLink() &&
                            !isVideoTaskManagement());
    }

    void setDetail(const QString& text) {
        // Bound the hidden preview without trimming or concatenating the full
        // output. Command receipts must remain valid JSON until disclosure;
        // QString shares their storage, and the decoded display stays bounded.
        const bool commandReceipt = tool_ == QStringLiteral("exec_command") || tool_ == QStringLiteral("write_stdin") ||
                                    tool_ == QStringLiteral("shell");
        detailSource_ = commandReceipt ? text : text.left(12000);
        detailTruncated_ = !commandReceipt && text.size() > 12000;
        detailDirty_ = true;
        expand_->setVisible(!detailSource_.isEmpty() || !arguments_.isEmpty());
        if (expanded_) ensureDetail();
    }

    void ensureDetail() {
        if (!detailDirty_) return;
        detailDirty_ = false;
        const QString& text = detailSource_;
        QString rendered;
        if (tool_ == QStringLiteral("exec_command") || tool_ == QStringLiteral("write_stdin") ||
            tool_ == QStringLiteral("shell")) {
            // 目录来自完整回执或明确参数；未知目录不按当前会话路径补造。
            QJsonObject receipt = QJsonDocument::fromJson(text.toUtf8()).object();
            QString output = text;
            if (receipt.value(QStringLiteral("output")).isString()) {
                output = receipt.take(QStringLiteral("output")).toString();
                receipt.remove(QStringLiteral("initial_working_directory"));
                // Keep execution/recovery facts, while decoding stdout exactly once.
                if (!receipt.isEmpty()) output = formatToolArguments(
                    QString::fromUtf8(QJsonDocument(receipt).toJson(QJsonDocument::Compact))) +
                    QStringLiteral("\n\n") + output;
            }
            rendered = QStringLiteral("参数\n") + AgentToolDetailRow::parametersText(tool_, arguments_) +
                QStringLiteral("\n\n工作目录\n") + AgentToolDetailRow::workingDirectoryText(tool_, arguments_, text) +
                QStringLiteral("\n\n输出\n") + output;
        } else if (tool_ == QStringLiteral("maichat_send_text") || tool_ == QStringLiteral("maichat_reply_message") ||
                   tool_ == QStringLiteral("maichat_broadcast_text")) {
            const QJsonObject object = QJsonDocument::fromJson(arguments_.toUtf8()).object();
            QString recipients = object.value(QStringLiteral("peer_id")).toString();
            if (tool_ == QStringLiteral("maichat_broadcast_text")) {
                QStringList values;
                for (const QJsonValue& value : object.value(QStringLiteral("peer_ids")).toArray())
                    values.append(value.toString());
                recipients = values.join(QStringLiteral("、"));
            }
            rendered = QStringLiteral("收件人：%1\n\n消息内容：\n%2")
                           .arg(recipients, object.value(QStringLiteral("text")).toString());
            const QString replyTo = object.value(QStringLiteral("message_id")).toString();
            if (!replyTo.isEmpty()) rendered += QStringLiteral("\n\n回复消息：%1").arg(replyTo);
            if (!text.trimmed().isEmpty()) rendered += QStringLiteral("\n\n") + text.trimmed();
        } else if (isRealValidationLink()) {
            rendered = QStringLiteral(
                "将创建一次性 H5 链接，请由照片中的本人打开并完成验证。"
                "认证凭证有效期为 30 分钟。");
        } else if (isVideoTaskManagement()) {
            const QJsonObject input = QJsonDocument::fromJson(arguments_.toUtf8()).object();
            const bool deleting = videoTaskManagementAction(tool_, arguments_) == QStringLiteral("delete");
            rendered = deleting ? (tool_ == QStringLiteral("seedance_video")
                                       ? QStringLiteral("删除方舟中的已结束任务记录和本地索引；已"
                                                        "保存的视频保留。")
                                       : QStringLiteral("只删除本地已交付任务记录；云端任务和视频保留。"))
                                : QStringLiteral("仅排队中的任务可以取消；运行中的任务会被平台拒绝。");
            rendered += QStringLiteral("\n任务：") + input.value(QStringLiteral("conversation_id")).toString();
        } else if (isPaidGenerationTool(tool_)) {
            rendered = paidGenerationDetail(tool_, arguments_);
            if (!text.trimmed().isEmpty()) rendered += QStringLiteral("\n\n") + text.trimmed();
        } else {
            rendered = QStringLiteral("参数\n") + formatToolArguments(arguments_) +
                QStringLiteral("\n\n工作目录\n") + AgentToolDetailRow::workingDirectoryText(tool_, arguments_, text) +
                QStringLiteral("\n\n输出\n") + text;
        }
        constexpr int kMaxDetailCharacters = 12000;
        if (rendered.size() > kMaxDetailCharacters || detailTruncated_) {
            rendered = rendered.left(kMaxDetailCharacters) + QStringLiteral("\n\n…（输出过长，已截断显示）");
        }
        detailText_ = rendered;
        detail_->setText(detailText_);
        detail_->setVisible(expanded_ && !detailText_.isEmpty());
        expand_->setVisible(!detailText_.isEmpty());
    }

    // 卡片自己记着在不在等人点头。
    //
    // 需要它是因为两条消息分别到：permissionAsked 打开授权态，
    // 而紧接着的 message.part.updated 只说"这个片段变了"、不说在等人。
    // 刷新时不问一句就会把刚亮起来的按钮关掉。
    bool isWaitingForUser() const {
        return waiting_;
    }

    QPushButton* allowButton() const {
        return allow_;
    }
    QPushButton* denyButton() const {
        return deny_;
    }
    QPushButton* alwaysButton() const {
        return always_;
    }

private:
    bool isVideoTaskManagement() const {
        return !videoTaskManagementAction(tool_, arguments_).isEmpty();
    }
    bool isRealValidationLink() const {
        if (tool_ != QStringLiteral("ark_assets")) return false;
        const QJsonObject input = QJsonDocument::fromJson(arguments_.toUtf8()).object();
        return input.value(QStringLiteral("action")).toString() == QStringLiteral("begin_real_validation");
    }

    void refreshSummary() {
        const QJsonObject input = QJsonDocument::fromJson(arguments_.toUtf8()).object();
        const bool preparingSeedance = tool_ == QStringLiteral("seedance_video") &&
                                       input.value(QStringLiteral("action")).toString() == QStringLiteral("prepare");
        if (preparingSeedance) {
            if (stateValue_ == MaiToolState::Error)
                name_->setText(QStringLiteral("人物替换 · 素材准备失败"));
            else if (stateValue_ == MaiToolState::Completed)
                name_->setText(QStringLiteral("人物替换 · 素材状态已更新"));
            else
                name_->setText(QStringLiteral("人物替换 · 正在准备素材"));
        } else if (isRealValidationLink() && waiting_)
            name_->setText(QStringLiteral("创建真人验证链接"));
        else if (isVideoTaskManagement() && waiting_)
            name_->setText(videoTaskManagementAction(tool_, arguments_) == QStringLiteral("delete")
                               ? QStringLiteral("删除视频任务记录")
                               : QStringLiteral("取消视频任务"));
        else if (isPaidGenerationTool(tool_) && waiting_)
            name_->setText(paidGenerationTitle(tool_, arguments_));
        else
            // 工具身份与状态分开；参数只在详情中出现，避免再次把长命令做成标题。
            name_->setText(tool_);
    }

    QLabel* icon_ = nullptr;
    QLabel* name_ = nullptr;
    QLabel* state_ = nullptr;
    QLabel* detail_ = nullptr;
    QPushButton* expand_ = nullptr;
    QWidget* approval_ = nullptr;
    QPushButton* allow_ = nullptr;
    QPushButton* deny_ = nullptr;
    QPushButton* always_ = nullptr;
    QString tool_;
    QString arguments_;
    QString primaryArgument_;
    QString detailText_;
    QString detailSource_;
    bool detailDirty_ = true;
    bool detailTruncated_ = false;
    MaiToolState stateValue_ = MaiToolState::Pending;
    bool waiting_ = false;
    bool expanded_ = false;
    bool allowForSession_ = true;
    bool rememberOnApproval_ = false;
};

class AgentChatPanel::ToolGroupCard final : public AgentToolGroupWidget {
public:
    explicit ToolGroupCard(const QString& id, QWidget* parent = nullptr) : AgentToolGroupWidget(id, parent) {}

    void addCard(ToolCard* card) {
        addDetail(card);
    }

    void removeCard(ToolCard* card) {
        removeDetail(card);
    }

    int cardCount() const {
        return detailCount();
    }

    void showApproval() {
        autoExpanded_ = true;
        setExpanded(true);
    }

    void setSummary(const MaiMessage& message, const QHash<QString, ToolCard*>& visibleCards) {
        QStringList states;
        QStringList tools;
        bool running = false;
        bool pending = false;
        for (const MaiMessagePart& part : message.parts) {
            const auto* tool = std::get_if<MaiToolPart>(&part.body);
            // 同一 assistant 消息可以有多个连续工具组，摘要只统计本组所属卡片。
            ToolCard* card = visibleCards.value(fromUtf8(part.id), nullptr);
            if (!tool || !card || !isAncestorOf(card)) continue;
            states.append(QString::fromLatin1(maiToolStateToString(tool->state)));
            tools.append(fromUtf8(tool->tool));
            running |= tool->state == MaiToolState::Running;
            pending |= tool->state == MaiToolState::Pending;
        }
        setTitle(agentToolGroupTitle(states, tools));
        if (!running && !pending && autoExpanded_) {
            autoExpanded_ = false;
            setExpanded(false);
        }
    }

protected:
    void disclosureClicked() override {
        autoExpanded_ = false;
    }

private:
    bool autoExpanded_ = false;
};

// The active page uses these same indexes as retained pages. Moving this base
// alongside MarkdownView::PageState keeps the raw widget pointers attached to
// their owning page and avoids duplicating the streaming/rendering machinery.
struct AgentChatPanel::ConversationState {
    std::shared_ptr<MarkdownView::PageState> retainedPage;
    QString directory;
    QString oldestMessage;
    // Store paging advances only when a DB page is fetched. Delayed live user
    // events may expose older owners without advancing this contiguous cursor.
    QString historyBeforeMessage;
    // IDs follow the store's newest-first page order. Delayed projection reads
    // authoritative owners again instead of replaying an obsolete tool/text body.
    QStringList pendingHistoryIds;
    bool hasEarlierHistory = false;
    QSet<QString> loadedMessageIds;
    QHash<QString, int> userTextCharacters;
    ThinkingLine* pendingThinking = nullptr;
    QString pendingThinkingItemId;
    // Interactive cards remain owned by the same retained Markdown page.
    QHash<QString, ToolCard*> toolCards;
    QHash<QString, ToolGroupCard*> toolGroups;
    QHash<QString, ToolGroupCard*> toolCardGroups;
    struct ImageCard {
        QString rowId;
        QPointer<QLabel> caption;
    };
    // 同一助手消息可同时保存 typed image 和显式交付回执；它们共享图片卡，不修改原始 part。
    // 索引与会话页面一起保存/回收，不跨消息、跨会话或按文件内容全局去重。
    QHash<QString, QHash<QString, ImageCard>> messageImageCards;
    QHash<QString, SubAgentCard*> subAgentCards;
    // child session -> (parent message, spawn part). Keep receipts even when
    // the child metadata arrives later, and retain them with the same page.
    QHash<QString, QPair<QString, QString>> subAgentSpawns;
    // Accumulated Markdown and stable ordering move with their visible items.
    QHash<QString, QString> answers;
    QSet<QString> renderedUserMessages;
    QMap<QString, QStringList> messageItems;
    QSet<QString> dirtyAnswers;
    QHash<QString, QByteArray> messageFingerprints;
    quint64 retainedSourceBytes = 0;
    QHash<QString, QStringList> messageShapes;
    QSet<QString> unfinishedMessages;
    bool questionHistoryDirty = true;
    // Moves with the rendered page; the live event can precede outcome storage.
    QString visibleFailureTurn;
    QSet<QString> questionPartIds;
    QSet<QString> questionTimelineParts;
    QHash<QString, QString> questionMessageIds;
    QMap<QString, QStringList> questionTimeline;
    QSet<QString> projectedQuestionMessages;
    QHash<QString, QPair<QString, QString>> approvalOwners;
    QList<QPointer<QPushButton>> videoCirclePublishButtons;
    QList<QPointer<QPushButton>> cloudDriveSaveButtons;
};

// One worker result, borrowed only while its GUI callback projects it. Retained
// pages keep their existing widgets/IDs; they never retain this storage bundle.
struct AgentChatPanel::HistoryRead {
    MaiSession session;
    bool exists = false;
    bool latestPage = false;
    bool busy = false;
    QHash<QString, quint64> storageRevisions;
    std::vector<MaiMessage> page;
    QHash<QString, MaiSession> sessions;
    QHash<QString, MaiMessage> messages;
    std::vector<MaiPermissionRequest> permissions;
    std::vector<MaiSubAgentInfo> children;
    QHash<QString, MaiMessage> childLatest;
    QSet<QString> belongs;
    MaiQuestionTranscript questions;
    std::optional<MaiTurnOutcome> outcome;
    std::optional<MaiContextStatus> context;
};

struct AgentChatPanel::Runtime : AgentChatPanel::ConversationState {
    AgentController* controller = nullptr;
    ConversationMessageView::HostBinder hostBinder;
    QString sessionId;
    QHash<QString, std::shared_ptr<ConversationState>> savedConversations;
    QStringList savedConversationLru;

    QLabel* contextSize = nullptr;
    QLabel* modelProvider = nullptr;
    AgentTaskButton* tasksButton = nullptr;
    QPointer<AgentSessionTaskDialog> taskDialog;
    QProgressBar* contextUsageBar = nullptr;
    QLabel* compactionNotice = nullptr;
    QTimer* compactionNoticeTimer = nullptr;
    QString compactionNoticeSession;
    bool compactionNoticeActive = false;
    // 最近一次已提示的请求体适配结果；同一结果不重复提示，切换会话时视为已读。
    QString bodyNoticeKey;
    QPushButton* modelChip = nullptr;
    QPushButton* modelSection = nullptr;
    QLabel* modelSectionValue = nullptr;
    QWidget* modelOptions = nullptr;
    QList<QPushButton*> modelOptionButtons;
    QPushButton* effortSection = nullptr;
    QPushButton* policySection = nullptr;
    QLabel* effortSectionValue = nullptr;
    QLabel* policySectionValue = nullptr;
    QLabel* workspaceSectionValue = nullptr;
    QPushButton* moreButton = nullptr;
    QPushButton* videoCircleButton = nullptr;
    bool videoCircleAvailable = false;
    bool cloudDriveAvailable = false;
    QWidget* actionPanel = nullptr;
    QWidget* effortOptions = nullptr;
    QWidget* policyOptions = nullptr;
    QList<QPushButton*> effortOptionButtons;
    QList<QPushButton*> policyOptionButtons;
    MarkdownView* view = nullptr;
    ConversationHistoryTrigger* historyTrigger = nullptr;
    std::shared_ptr<HistoryRead> historyRead;
    AgentController::ReadCancellation historyCancellation =
        std::make_shared<std::atomic<bool>>(false);
    bool historyReadInFlight = false;
    bool earlierPageRequestPending = false;
    quint64 earlierPageRequestEpoch = 0;
    QList<std::function<void()>> queuedHistoryReads;
    quint64 historyScrollRevision = 0;
    quint64 historyGeneration = 0;
    // Scheduling belongs to the active page generation, never a retained page.
    // A canceled callback must not leave a restored conversation marked queued.
    quint64 historyFillScheduledGeneration = 0;
    QWidget* welcomeView = nullptr;
    PromptEdit* editor = nullptr;
    QWidget* composerHost = nullptr;
    ComposerResizeSplitter* composerSplitter = nullptr;
    int composerSizeBeforeMedia = 0;
    bool mediaAutoExpanded = false;
    QScrollArea* mediaTray = nullptr;
    QHBoxLayout* mediaTrayLayout = nullptr;
    QStringList visibleDraftMedia;
    QString visibleDraftSession;
    QSet<QString> unsentImportedPaths;
    struct ComposerMediaImport {
        QString sessionId;
        std::shared_ptr<std::atomic<bool>> canceled;
        QTimer* deadline = nullptr;
    };
    QHash<QString, ComposerMediaImport> pendingImports;
    QHash<QString, int> pendingMediaImports;
    int visiblePendingImports = -1;
    QPushButton* send = nullptr;
    QPushButton* stop = nullptr;
    QPushButton* hint = nullptr;
    QPushButton* chooseWorkspace = nullptr;
    QWidget* quoteStrip = nullptr;
    QLabel* quoteLabel = nullptr;
    QString quotedMessageId;
    QString quotedPreview;

    // Composer drafts outlive eviction of an inactive rendered page.
    QHash<QString, QTextDocumentFragment> composerDrafts;
    // UI acknowledgement survives page eviction, but never changes Core history.
    QHash<QString, QString> dismissedFailureTurns;
    // 每来一个 delta 就重排一次是 O(n^2)：一段 3000 字的回答会重排几百次。
    // 攒一小会儿再刷，肉眼看不出延迟，CPU 差一个数量级。
    // **定时器只有一个**，不是每条回答一个——原来那版是每个 AnswerView 自带一个。
    QTimer* flushTimer = nullptr;

    // 提示行（错误、说明）的 id 要唯一，它们不对应任何消息。
    int noticeSerial = 0;

    // 模型正在等回答的那次提问。空表示没有——输入框据此决定回车是发 prompt
    // 还是发答案。
    QString pendingQuestionId;

    bool running = false;
    bool modelConfigured = true;
};

void AgentChatPanel::cancelHistoryRead() {
    if (runtime_->historyTrigger) runtime_->historyTrigger->reset();
    runtime_->historyCancellation->store(true);
    runtime_->historyCancellation = std::make_shared<std::atomic<bool>>(false);
    runtime_->historyReadInFlight = false;
    runtime_->queuedHistoryReads.clear();
    runtime_->historyFillScheduledGeneration = 0;
    ++runtime_->historyGeneration;
    cancelEarlierPageIntent();
}

void AgentChatPanel::cancelEarlierPageIntent() {
    ++runtime_->historyScrollRevision;
    ++runtime_->earlierPageRequestEpoch;
    runtime_->earlierPageRequestPending = false;
}

bool AgentChatPanel::readSession(const QString& id, MaiSession& out) const {
    if (!runtime_->historyRead) return false;
    const auto found = runtime_->historyRead->sessions.constFind(id);
    if (found == runtime_->historyRead->sessions.cend()) return false;
    out = found.value();
    return true;
}

bool AgentChatPanel::readMessage(const QString& owner, const QString& id, MaiMessage& out) const {
    if (!runtime_->historyRead) return false;
    const auto found = runtime_->historyRead->messages.constFind(owner + QChar(0x1f) + id);
    if (found == runtime_->historyRead->messages.cend()) return false;
    out = found.value();
    return true;
}

bool AgentChatPanel::readBelongsToSession(const QString& owner) const {
    if (runtime_->historyRead) return runtime_->historyRead->belongs.contains(owner);
    return false;
}

void AgentChatPanel::requestHistoryRead(int pageSize, const QString& before, const QStringList& ids,
                                        std::function<void()> completion) {
    if (runtime_->sessionId.isEmpty()) return;
    const QString selected = runtime_->sessionId;
    const quint64 generation = runtime_->historyGeneration;
    if (runtime_->historyReadInFlight) {
        runtime_->queuedHistoryReads.append(
            [this, selected, generation, pageSize, before, ids, completion = std::move(completion)] {
                // This closure may already be posted after leaving the queue.
                // Returning to the same ID still belongs to a newer generation.
                if (runtime_->sessionId != selected || runtime_->historyGeneration != generation) return;
                requestHistoryRead(pageSize, before, ids, completion);
            });
        return;
    }
    runtime_->historyReadInFlight = true;
    const bool olderPage = pageSize > 0 && !before.isEmpty();
    const quint64 olderEpoch = runtime_->earlierPageRequestEpoch;
    const auto canceled = runtime_->historyCancellation;
    auto result = std::make_shared<HistoryRead>();
    QStringList owners = ids;
    if (!runtime_->oldestMessage.isEmpty()) owners.append(runtime_->oldestMessage);
    for (const auto& id : runtime_->unfinishedMessages) owners.append(id);
    const auto approvalOwners = runtime_->approvalOwners;
    const bool childHistory = runtime_->questionHistoryDirty;
    auto* controller = runtime_->controller;
    runtime_->controller->readOnWorker(
        this,
        [selected, pageSize, before, owners, approvalOwners, childHistory, result, canceled,
         controller](MaiAgent& agent) {
            const auto watch = [controller, result](const QString& owner) {
                if (!result->storageRevisions.contains(owner))
                    result->storageRevisions.insert(owner, controller->storageEventRevision(owner));
            };
            watch(selected);
            const auto sessionId = toUtf8(selected);
            result->exists = agent.getSession(sessionId, result->session);
            if (!result->exists || canceled->load()) return;
            result->sessions.insert(selected, result->session);
            controller->observeSessionParent(result->session);
            result->belongs.insert(selected);
            const auto lineage = [&](const QString& first) {
                QString owner = first;
                QSet<QString> visited;
                for (int depth = 0; depth < 64 && !owner.isEmpty() &&
                    !visited.contains(owner) && !canceled->load(); ++depth) {
                    visited.insert(owner);
                    watch(owner);
                    MaiSession metadata;
                    const auto known = result->sessions.constFind(owner);
                    if (known != result->sessions.cend()) metadata = known.value();
                    else {
                        if (!agent.getSession(toUtf8(owner), metadata)) return;
                        result->sessions.insert(owner, metadata);
                    }
                    controller->observeSessionParent(metadata);
                    owner = fromUtf8(metadata.parentId);
                }
            };
            const auto capture = [&](const QString& owner, const QString& id) {
                const QString key = owner + QChar(0x1f) + id;
                if (result->messages.contains(key) || canceled->load()) return;
                lineage(owner);
                MaiMessage message;
                if (agent.getMessage(toUtf8(owner), toUtf8(id), message))
                    result->messages.insert(key, std::move(message));
            };
            if (pageSize > 0) {
                result->latestPage = before.isEmpty();
                result->page = agent.listMessagesPage(sessionId, toUtf8(before), pageSize);
                for (const auto& message : result->page)
                    result->messages.insert(selected + QChar(0x1f) + fromUtf8(message.id), message);
            }
            for (const auto& id : owners) {
                const int separator = id.indexOf(QChar(0x1f));
                if (separator < 0)
                    capture(selected, id);
                else
                    capture(id.left(separator), id.mid(separator + 1));
            }
            for (auto it = approvalOwners.cbegin(); it != approvalOwners.cend(); ++it)
                capture(it->first, it->second);
            if (canceled->load()) return;
            result->busy = agent.isBusy(sessionId);
            result->permissions = agent.listPendingPermissions();
            for (const auto& permission : result->permissions) {
                const QString owner = fromUtf8(permission.sessionId);
                if (maiQuestionBelongsToSession(agent, sessionId, permission.sessionId)) {
                    result->belongs.insert(owner);
                    capture(owner, fromUtf8(permission.messageId));
                }
            }
            result->questions = captureMaiQuestionTranscript(agent, sessionId, childHistory);
            for (const auto& historical : result->questions.childMessages)
                lineage(fromUtf8(historical.ownerSessionId));
            for (const auto& pending : result->questions.pending) {
                result->belongs.insert(fromUtf8(pending.sessionId));
                capture(fromUtf8(pending.sessionId), fromUtf8(pending.messageId));
            }
            result->children = agent.listSubAgents(sessionId);
            for (const auto& child : result->children) {
                if (canceled->load()) return;
                const QString id = fromUtf8(child.sessionId);
                result->belongs.insert(id);
                lineage(id);
                const auto page = agent.listMessagesPage(child.sessionId, {}, 1);
                if (!page.empty()) {
                    result->childLatest.insert(id, page.front());
                    result->messages.insert(id + QChar(0x1f) + fromUtf8(page.front().id),
                                            page.front());
                }
            }
            const auto outcome = agent.getTurnOutcome(sessionId);
            if (outcome) {
                result->outcome = outcome.value();
                result->context = outcome.value().context;
            }
            const auto usage = agent.getModelContextUsage(sessionId);
            if (usage) {
                if (!result->context &&
                    (usage.value().samplingValid ||
                     usage.value().thread.total.source != MaiUsageValueSource::Missing)) {
                    result->context = MaiContextStatus{};
                    result->context->phase = MaiContextPhase::Ready;
                }
                if (result->context) result->context->usage = usage.value();
            }
        },
        [this, selected, generation, result, pageSize, before, ids, olderPage, olderEpoch,
         completion = std::move(completion)] {
            if (runtime_->sessionId != selected || runtime_->historyGeneration != generation)
                return;
            runtime_->historyReadInFlight = false;
            bool revised = false;
            const bool canceledIntent = olderPage &&
                (olderEpoch != runtime_->earlierPageRequestEpoch || !runtime_->earlierPageRequestPending);
            // Canceled older-page payloads are discarded by their completion.
            // They must release the worker slot rather than retry authority
            // reads for an intent that no longer exists.
            if (!canceledIntent)
                for (auto it = result->storageRevisions.cbegin(); it != result->storageRevisions.cend(); ++it)
                    revised |= it.value() != runtime_->controller->storageEventRevision(it.key());
            if (revised) {
                // A canonical edit/clear can land while I/O is in flight. Read
                // again through the same backend instead of replaying its old
                // payload or allowing a GUI-thread validation read.
                requestHistoryRead(pageSize, before, ids, completion);
                return;
            }
            runtime_->historyRead = result;
            const QPointer<AgentChatPanel> alive(this);
            const auto forget = qScopeGuard([alive, result] {
                if (alive && alive->runtime_->historyRead == result)
                    alive->runtime_->historyRead.reset();
            });
            completion();
            if (alive && runtime_->historyGeneration == generation) resumeHistoryWork();
        },
        canceled);
}

void AgentChatPanel::resumeHistoryWork() {
    // A pending fill timer can run while a metadata/control read owns this
    // slot. Keep its scheduled-generation guard and resume the same owners.
    schedulePendingHistory();
    if (!runtime_->historyReadInFlight && !runtime_->queuedHistoryReads.isEmpty()) {
        auto next = runtime_->queuedHistoryReads.takeFirst();
        QTimer::singleShot(0, this, std::move(next));
    }
}

AgentChatPanel::AgentChatPanel(AgentController& controller, QWidget* parent)
    : QWidget(parent), runtime_(std::make_unique<Runtime>()) {
    runtime_->controller = &controller;
    UiPalette::setStyleSheet(this, QStringLiteral("background:#ffffff;"));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // 顶栏居中展示当前提供商与上下文；型号选择和权限仍在右侧更多面板内展开。
    auto* head = new QWidget(this);
    head->setObjectName(QStringLiteral("agentHeader"));
    UiZoom::setStyle(head,
                     QStringLiteral("QWidget#agentHeader{background:#ffffff;border-bottom:1px solid %1;}").arg(kLine));
    auto* headRow = new QHBoxLayout(head);
    head->setFixedHeight(UiZoom::s(54));
    headRow->setContentsMargins(UiZoom::s(16), UiZoom::s(8), UiZoom::s(16), UiZoom::s(8));
    headRow->setSpacing(UiZoom::s(8));
    // 使用始终存在的等宽两翼，避免隐藏视频圈后布局回收左侧空列而挤偏中间信息。
    auto* leftActions = new QWidget(head);
    leftActions->setFixedWidth(UiZoom::s(76));
    auto* leftRow = new QHBoxLayout(leftActions);
    leftRow->setContentsMargins(0, 0, 0, 0);
    leftRow->setSpacing(0);
    headRow->addWidget(leftActions);
    auto* circle = new QPushButton(QStringLiteral("视频圈"), head);
    runtime_->videoCircleButton = circle;
    circle->setObjectName(QStringLiteral("agentVideoCircleOpen"));
    circle->setAccessibleName(QStringLiteral("打开 AI 视频圈"));
    circle->setCursor(Qt::PointingHandCursor);
    circle->setFixedSize(UiZoom::s(76), UiZoom::s(34));
    UiZoom::setStyle(
        circle,
        QStringLiteral("QPushButton{background:#f0f0f0;border:0;border-radius:9px;color:#171717;font-weight:600;}"
                       "QPushButton:hover{background:#ededed;}"));
    circle->hide();
    connect(circle, &QPushButton::clicked, this, &AgentChatPanel::videoCircleRequested);
    leftRow->addWidget(circle);
    leftRow->addStretch(1);
    auto* contextSummary = new QWidget(head);
    contextSummary->setObjectName(QStringLiteral("agentContextSummary"));
    auto* contextRow = new QHBoxLayout(contextSummary);
    contextRow->setContentsMargins(0, 0, 0, 0);
    contextRow->setSpacing(UiZoom::s(7));
    contextRow->setSizeConstraint(QLayout::SetFixedSize);
    runtime_->modelProvider = makeLabel(QString(), UiZoom::TextRole::Metadata, "#525252");
    runtime_->modelProvider->setObjectName(QStringLiteral("agentModelProvider"));
    runtime_->modelProvider->setTextFormat(Qt::PlainText);
    runtime_->modelProvider->setWordWrap(false);
    runtime_->modelProvider->setAlignment(Qt::AlignCenter);
    runtime_->modelProvider->hide();
    contextRow->addWidget(runtime_->modelProvider);
    headRow->addStretch(1);
    headRow->addWidget(contextSummary, 0, Qt::AlignCenter);
    headRow->addStretch(1);

    // 使用 Core 的上次请求容量与整理阶段，不把界面分页加载的字数当成模型占用。
    // Keep the provider, meter and usage on one line; exact counts are in the tooltip.
    runtime_->contextSize = makeLabel(QString(), UiZoom::TextRole::Detail, "#171717");
    runtime_->contextSize->setObjectName(QStringLiteral("agentContextStatus"));
    runtime_->contextSize->setTextFormat(Qt::RichText);
    runtime_->contextSize->setWordWrap(false);
    runtime_->contextSize->setParent(contextSummary);
    runtime_->contextSize->hide();
    auto* contextBar = new QProgressBar(contextSummary);
    contextBar->setObjectName(QStringLiteral("agentContextUsageBar"));
    contextBar->setRange(0, 100);
    contextBar->setTextVisible(false);
    contextBar->setFixedSize(UiZoom::s(80), UiZoom::s(5));
    contextBar->hide();
    contextRow->addWidget(contextBar);
    runtime_->contextUsageBar = contextBar;
    contextRow->addWidget(runtime_->contextSize);
    auto* moreButton = new QPushButton(QStringLiteral("⋯"));
    runtime_->moreButton = moreButton;
    moreButton->setObjectName(QStringLiteral("agentMoreActions"));
    moreButton->setAccessibleName(QStringLiteral("更多"));
    moreButton->setCursor(Qt::PointingHandCursor);
    moreButton->setFixedSize(UiZoom::s(34), UiZoom::s(34));
    UiPalette::setStyleSheet(moreButton,
        UiZoom::scaleQss(QStringLiteral("QPushButton{background:#f5f5f5;border:none;border-radius:8px;"
                                        "color:%1;padding:5px 9px;}QPushButton:hover{background:#f0f0f0;}")
                             .arg(kInkSoft)));
    auto* rightActions = new QWidget(head);
    rightActions->setFixedWidth(UiZoom::s(76));
    auto* rightRow = new QHBoxLayout(rightActions);
    rightRow->setContentsMargins(0, 0, 0, 0);
    rightRow->setSpacing(UiZoom::s(2));
    rightRow->addStretch(1);
    auto* tasksButton = new AgentTaskButton(rightActions);
    runtime_->tasksButton = tasksButton;
    tasksButton->setObjectName(QStringLiteral("agentTasksButton"));
    tasksButton->setAccessibleName(QStringLiteral("查看和管理会话定时任务"));
    tasksButton->setToolTip(QStringLiteral("请先选择或创建一个会话"));
    tasksButton->setEnabled(false);
    rightRow->addWidget(tasksButton);
    connect(&controller, &AgentController::sessionTaskCreated, this, [this](const QString& owner) {
        if (owner == runtime_->sessionId) refreshTaskEntry();
    });
    connect(tasksButton, &QPushButton::clicked, this, [this] {
        const auto ownerSession = runtime_->sessionId;
        if (ownerSession.isEmpty()) return;
        if (runtime_->taskDialog && runtime_->taskDialog->isVisible()) {
            runtime_->taskDialog->openAnchored(runtime_->tasksButton);
            return;
        }
        QPointer<AgentController> controller(runtime_->controller);
        QPointer<AgentChatPanel> guard(this);
        auto* dialog = new AgentSessionTaskDialog(
            QStringLiteral("当前会话"),
            [controller, guard, ownerSession](const QJsonObject& request, AgentSessionTaskDialog::Completion done) {
                if (!controller || !guard) return;
                controller->manageSessionTasks(ownerSession, request, guard.data(), std::move(done));
            },
            this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        runtime_->taskDialog = dialog;
        connect(dialog, &QDialog::finished, this, [this, ownerSession, dialog](int result) {
            if (result == AgentSessionTaskDialog::EmptyList && runtime_->taskDialog == dialog &&
                runtime_->sessionId == ownerSession) runtime_->tasksButton->forgetTasks();
        });
        dialog->openAnchored(runtime_->tasksButton);
    });
    rightRow->addWidget(moreButton);
    headRow->addWidget(rightActions);
    root->addWidget(head);

    // ---- 对话流：整片就是一个 MarkdownView ----
    // AI 页面使用窗口可用宽度，但正文和表格需要比普通消息列表更宽的呼吸区。
    // 48px 给正文和宽表格留出明确的页面边界，同时仍使用窗口剩余宽度。
    runtime_->view = new MarkdownView(this);
    runtime_->view->setContextMenuPresentation(MessageContextMenu::presentMarkdownMenu);
    runtime_->view->setContextMenuReplyResolver([this](const QString& itemId) -> MarkdownView::ReplyAction {
        for (auto it = runtime_->messageItems.cbegin(); it != runtime_->messageItems.cend(); ++it) {
            if (!it.value().contains(itemId) ||
                !runtime_->view->contains(it.key() + QStringLiteral("-quote-action"))) continue;
            const QString owner = runtime_->sessionId;
            const QString message = it.key();
            QPointer<AgentChatPanel> guard(this);
            return [guard, owner, message] {
                if (guard && guard->runtime_->sessionId == owner) guard->beginQuote(message);
            };
        }
        return {};
    });
    MarkdownTheme conversationTheme = MarkdownTheme::standard(UiZoom::markdownScale(), UiZoom::fontFamilies().first());
    conversationTheme.viewMargin = UiZoom::s(48);
    runtime_->view->setTheme(conversationTheme);
    auto* conversationSurface = new QWidget(this);
    conversationSurface->setObjectName(QStringLiteral("agentConversationSurface"));
    auto* conversationLayers = new QStackedLayout(conversationSurface);
    conversationLayers->setContentsMargins(0, 0, 0, 0);
    conversationLayers->setStackingMode(QStackedLayout::StackAll);
    auto* conversationContent = new QWidget(conversationSurface);
    auto* conversationColumn = new QVBoxLayout(conversationContent);
    conversationColumn->setContentsMargins(0, 0, 0, 0);
    conversationColumn->setSpacing(0);
    conversationColumn->addWidget(runtime_->view, 1);
    runtime_->view->viewport()->installEventFilter(this);
    auto* historyBar = runtime_->view->verticalScrollBar();
    // Host input bookkeeping invalidates old pixel restores; it never decides
    // direction, proximity or whether a new page should be fetched.
    connect(historyBar, &QAbstractSlider::actionTriggered, this, [this](int) {
        ++runtime_->historyScrollRevision;
    });
    // Resuming owners already fetched is distinct from fetching an older page.
    connect(historyBar, &QAbstractSlider::sliderReleased, this, [this] { schedulePendingHistory(); });
    runtime_->historyTrigger = new ConversationHistoryTrigger(runtime_->view, this,
        [this] {
            const bool available = !runtime_->sessionId.isEmpty() && !runtime_->earlierPageRequestPending &&
                (!runtime_->historyReadInFlight || runtime_->pendingHistoryIds.isEmpty()) &&
                !runtime_->historyBeforeMessage.isEmpty() &&
                (runtime_->hasEarlierHistory || !runtime_->pendingHistoryIds.isEmpty());
            if (qEnvironmentVariableIsSet("MAICHAT_SESSION_SWITCH_PROFILE"))
                qInfo("creator_history_intent available=%d read_active=%d pending=%lld has_more=%d cursor_known=%d",
                    available ? 1 : 0, runtime_->historyReadInFlight ? 1 : 0,
                    qint64(runtime_->pendingHistoryIds.size()), runtime_->hasEarlierHistory ? 1 : 0,
                    runtime_->historyBeforeMessage.isEmpty() ? 0 : 1);
            return available;
        },
        [this] { loadEarlierMessages(); },
        [this] { cancelEarlierPageIntent(); });
    // 明确的实时提示固定在对话区底部，不插入用户历史，也不重建 Markdown 页面。
    runtime_->compactionNotice = makeLabel(QString(), UiZoom::TextRole::Metadata, kInkSoft);
    runtime_->compactionNotice->setObjectName(QStringLiteral("agentCompactionNotice"));
    runtime_->compactionNotice->setTextFormat(Qt::PlainText);
    runtime_->compactionNotice->setWordWrap(true);
    runtime_->compactionNotice->setToolTip(QStringLiteral("仅整理模型输入，原始聊天记录不会因此删除。"));
    UiZoom::setStyle(runtime_->compactionNotice,
        QStringLiteral("QLabel#agentCompactionNotice{background:#f0f0f0;color:#171717;"
                       "border:1px solid #dedede;border-radius:8px;padding:8px 12px;}"));
    runtime_->compactionNotice->hide();
    conversationColumn->addWidget(runtime_->compactionNotice);
    runtime_->compactionNoticeTimer = new QTimer(this);
    runtime_->compactionNoticeTimer->setSingleShot(true);
    runtime_->compactionNoticeTimer->setInterval(4000);
    connect(runtime_->compactionNoticeTimer, &QTimer::timeout, this, [this] {
        if (!runtime_->compactionNoticeActive) runtime_->compactionNotice->hide();
    });
    conversationLayers->addWidget(conversationContent);
    auto* welcomeView = new WelcomeView(conversationSurface, [this](const QString& example) {
        if (!runtime_->editor) return;
        // The old welcome grid was passive. Selecting a list example now only
        // appends an editable draft; keep existing text/media and session policy,
        // and let the ordinary Send action decide when to start a model turn.
        QTextCursor cursor(runtime_->editor->document());
        cursor.movePosition(QTextCursor::End);
        cursor.beginEditBlock();
        if (!runtime_->editor->document()->isEmpty()) cursor.insertBlock();
        cursor.insertText(example);
        cursor.endEditBlock();
        runtime_->editor->setTextCursor(cursor);
        runtime_->editor->setFocus(Qt::OtherFocusReason);
    });
    welcomeView->setTools(controller.availableToolSpecs());
    runtime_->welcomeView = welcomeView;
    conversationLayers->addWidget(runtime_->welcomeView);

    runtime_->flushTimer = new QTimer(this);
    runtime_->flushTimer->setSingleShot(true);
    runtime_->flushTimer->setInterval(90);
    connect(runtime_->flushTimer, &QTimer::timeout, this, [this] { flushAnswers(); });

    connect(runtime_->view, &MarkdownView::linkActivated, this,
            [](const QString& href) { QDesktopServices::openUrl(QUrl(href)); });

    // ---- 输入区：与普通 IM 共用同一个 ComposerTextEdit 形状 ----
    auto* composerHost = new QWidget(this);
    runtime_->composerHost = composerHost;
    composerHost->setObjectName(QStringLiteral("agentComposerPanel"));
    // 用户把分隔条拖到最低时仍保留一行可见文字；编辑器底部还要给发送按钮留一行。
    composerHost->setMinimumHeight(UiZoom::s(112));
    UiPalette::setStyleSheet(composerHost, QStringLiteral("QWidget#agentComposerPanel{background:#ffffff;}"));
    auto* composerLayout = new QVBoxLayout(composerHost);
    composerLayout->setContentsMargins(UiZoom::s(12), UiZoom::s(2), UiZoom::s(12), UiZoom::s(8));
    composerLayout->setSpacing(0);

    runtime_->quoteStrip = new QWidget(composerHost);
    runtime_->quoteStrip->setObjectName(QStringLiteral("agentQuoteStrip"));
    UiPalette::setStyleSheet(runtime_->quoteStrip,
        QStringLiteral("QWidget#agentQuoteStrip{background:#f0f0f0;border-radius:8px;}"));
    auto* quoteLayout = new QHBoxLayout(runtime_->quoteStrip);
    quoteLayout->setContentsMargins(UiZoom::s(12), UiZoom::s(6), UiZoom::s(8), UiZoom::s(6));
    runtime_->quoteLabel = makeLabel(QString(), UiZoom::TextRole::Metadata, kInkSoft);
    runtime_->quoteLabel->setWordWrap(false);
    quoteLayout->addWidget(runtime_->quoteLabel, 1);
    auto* cancelQuote = new QPushButton(QStringLiteral("×"), runtime_->quoteStrip);
    cancelQuote->setObjectName(QStringLiteral("agentCancelQuoteButton"));
    cancelQuote->setAccessibleName(QStringLiteral("取消引用"));
    cancelQuote->setFixedSize(UiZoom::s(28), UiZoom::s(28));
    UiPalette::setStyleSheet(cancelQuote, QStringLiteral("QPushButton{border:0;background:transparent;color:#737373;}"));
    connect(cancelQuote, &QPushButton::clicked, this, &AgentChatPanel::clearQuote);
    quoteLayout->addWidget(cancelQuote);
    runtime_->quoteStrip->hide();
    composerLayout->addWidget(runtime_->quoteStrip);

    runtime_->mediaTray = new QScrollArea(composerHost);
    runtime_->mediaTray->setObjectName(QStringLiteral("agentMediaDraftTray"));
    runtime_->mediaTray->setFixedHeight(UiZoom::s(106));
    runtime_->mediaTray->setFrameShape(QFrame::NoFrame);
    runtime_->mediaTray->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    runtime_->mediaTray->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    runtime_->mediaTray->setWidgetResizable(true);
    auto* trayContent = new QWidget(runtime_->mediaTray);
    runtime_->mediaTrayLayout = new QHBoxLayout(trayContent);
    runtime_->mediaTrayLayout->setContentsMargins(UiZoom::s(12), UiZoom::s(5), UiZoom::s(12), UiZoom::s(5));
    runtime_->mediaTrayLayout->setSpacing(UiZoom::s(8));
    runtime_->mediaTray->setWidget(trayContent);
    runtime_->mediaTray->hide();
    composerLayout->addWidget(runtime_->mediaTray);

    runtime_->editor = new PromptEdit(composerHost);
    runtime_->editor->setObjectName(QStringLiteral("agentPromptEditor"));
    runtime_->editor->setPlaceholderText(QStringLiteral("交给它做点什么…"));
    runtime_->editor->setMinimumHeight(UiZoom::s(96));
    runtime_->editor->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    UiZoom::setStyle(runtime_->editor, QStringLiteral(R"(
        QTextEdit#agentPromptEditor {
            border:1px solid %1;
            border-radius:14px;
            background:#ffffff;
            color:%2;
            padding:10px 52px 10px 13px;
        }
        QTextEdit#agentPromptEditor:focus { border-color:#b3b3b3; }
    )")
                                           .arg(QStringLiteral("#d4d4d4"), kInk));
    QFont editorFont = runtime_->editor->font();
    editorFont.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Body));
    UiZoom::setFont(runtime_->editor, UiZoom::TextRole::Body, editorFont);
    runtime_->editor->onSubmit = [this] { onSend(); };
    runtime_->editor->onUserTextInput = [this] { dismissTurnFailureForInput(); };
    runtime_->editor->setMimeHandler([this](const QMimeData* mime) { return insertComposerMimeData(mime); });
    connect(runtime_->editor, &QTextEdit::textChanged, this, &AgentChatPanel::refreshComposerMediaTray);
    runtime_->editor->onOpenVideo = [this](const QString& path) {
        if (openVideo_ && QFileInfo(path).isFile()) openVideo_(path, composerVideoPaths());
    };
    auto* attachMedia = new QPushButton(QStringLiteral("+"), runtime_->editor);
    attachMedia->setObjectName(QStringLiteral("agentAttachMediaButton"));
    attachMedia->setAccessibleName(QStringLiteral("添加文件"));
    attachMedia->setToolTip(QStringLiteral("添加文件"));
    attachMedia->setCursor(Qt::PointingHandCursor);
    attachMedia->setFixedSize(UiZoom::s(36), UiZoom::s(36));
    UiZoom::setStyle(
        attachMedia,
        QStringLiteral("QPushButton{border:0;border-radius:18px;background:#f5f5f5;color:#171717;font-size: @heading1;}"
                       "QPushButton:hover{background:#ededed;}"
                       "QPushButton::menu-indicator{image:none;width:0px;}"));
    runtime_->editor->setLeadingAction(attachMedia);
    auto* attachMenu = new QMenu(attachMedia);
    applyAgentMenuStyle(attachMenu);
    auto* fromFile = attachMenu->addAction(QStringLiteral("选择文件"));
    fromFile->setObjectName(QStringLiteral("agentChooseFiles"));
    connect(fromFile, &QAction::triggered, this, [this] {
        const QStringList paths = QFileDialog::getOpenFileNames(
            this, QStringLiteral("添加文件"), QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
            QStringLiteral("所有文件 (*)"));
        for (const QString& path : paths) insertComposerFile(path);
    });
    auto* takePhoto = attachMenu->addAction(QStringLiteral("打开摄像头拍照"));
    connect(takePhoto, &QAction::triggered, this, [this] {
        MaiSession session;
        if (!runtime_->controller->agent().getSession(toUtf8(runtime_->sessionId), session) ||
            session.directory.empty()) {
            QMessageBox::warning(this, QStringLiteral("拍照失败"), QStringLiteral("当前会话没有可写工作目录"));
            return;
        }
        QString error;
        const QString image = DesktopCameraDialog::capturePhoto(this, fromUtf8(session.directory), &error);
        if (!image.isEmpty())
            insertComposerImageFile(image);
        else if (!error.isEmpty())
            QMessageBox::warning(this, QStringLiteral("拍照失败"), error);
    });
    auto* playMusic = attachMenu->addAction(QStringLiteral("播放本地音乐"));
    connect(playMusic, &QAction::triggered, this, [this] {
        const QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("选择本地音乐"), QStandardPaths::writableLocation(QStandardPaths::MusicLocation),
            QStringLiteral("音频文件 (*.mp3 *.m4a *.wav)"));
        if (path.isEmpty()) return;
        QString error;
        if (!DesktopMusicPlayerDialog::openFile(this, path, &error))
            QMessageBox::warning(this, QStringLiteral("播放失败"), error);
    });
    attachMedia->setMenu(attachMenu);
    composerLayout->addWidget(runtime_->editor, 1);

    runtime_->modelChip = new QPushButton(head);
    runtime_->modelChip->setObjectName(QStringLiteral("agentModelChip"));
    runtime_->modelChip->setCursor(Qt::PointingHandCursor);
    UiZoom::setStyle(runtime_->modelChip, QStringLiteral(R"(
        QPushButton#agentModelChip {
            background: #f5f5f5;
            border: 1px solid #dedede;
            border-radius: 7px;
            color: #171717;
            padding: 4px 8px;
        }
        QPushButton#agentModelChip:hover {
            background: #ededed;
            border-color: #d4d4d4;
        }
        QPushButton#agentModelChip:pressed {
            background: #dedede;
        }
        QPushButton#agentModelChip::menu-indicator {
            image: none;
            width: 0;
        }
    )"));
    QFont modelFont = runtime_->modelChip->font();
    modelFont.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Metadata));
    UiZoom::setFont(runtime_->modelChip, UiZoom::TextRole::Metadata, modelFont);
    runtime_->modelChip->hide();
    // 这句常驻。它是这套东西最重要的一句承诺，写在文档里没人看。
    runtime_->hint = new QPushButton(head);
    runtime_->hint->setObjectName(QStringLiteral("agentApprovalPolicy"));
    runtime_->hint->setCursor(Qt::PointingHandCursor);
    UiZoom::setStyle(runtime_->hint, QStringLiteral(R"(
        QPushButton#agentApprovalPolicy {
            background: #fafafa;
            border: 1px solid #dedede;
            border-radius: 7px;
            color: #c62828;
            padding: 4px 9px;
        }
        QPushButton#agentApprovalPolicy:hover {
            background: #f0f0f0;
            border-color: #b3b3b3;
        }
        QPushButton#agentApprovalPolicy:disabled {
            background: #fafafa;
            border-color: #dedede;
            color: #a3a3a3;
        }
        QPushButton#agentApprovalPolicy::menu-indicator {
            image: none;
            width: 0;
        }
    )"));
    QFont policyFont = runtime_->hint->font();
    policyFont.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Metadata));
    UiZoom::setFont(runtime_->hint, UiZoom::TextRole::Metadata, policyFont);
    auto* policyMenu = new QMenu(runtime_->hint);
    applyAgentMenuStyle(policyMenu);
    auto addPolicy = [policyMenu](const QString& title, const QString& detail, MaiApprovalPolicy policy) {
        QAction* action = policyMenu->addAction(title);
        action->setData(static_cast<int>(policy));
        action->setCheckable(true);
        action->setToolTip(detail);
    };
    addPolicy(QStringLiteral("请求批准"), QStringLiteral("文件变更、访问网络或执行高风险命令时询问；可单独授权文件"),
              MaiApprovalPolicy::OnRequest);
    addPolicy(QStringLiteral("帮我批准"),
              QStringLiteral("每个文件首次变更先询问，此后本会话免问；网络和高风险命令仍询问"),
              MaiApprovalPolicy::UnlessTrusted);
    addPolicy(QStringLiteral("完全访问"), QStringLiteral("一般操作不询问；付费操作仍会确认"), MaiApprovalPolicy::Never);
    runtime_->hint->setMenu(policyMenu);
    connect(policyMenu, &QMenu::triggered, this,
            [this](QAction* action) { selectApprovalPolicy(static_cast<MaiApprovalPolicy>(action->data().toInt())); });
    updateApprovalPolicyUi();
    runtime_->hint->hide();

    // 与 iOS 操作面板同层展开：顶栏只保留标题和更多，模型/权限不另开设置弹窗。
    auto* actionPanel = new QFrame(this, Qt::Popup | Qt::FramelessWindowHint);
    runtime_->actionPanel = actionPanel;
    actionPanel->setObjectName(QStringLiteral("agentActionPanel"));
    actionPanel->setProperty("maichatPopupSurface", true);
    actionPanel->setProperty("maichatPopupRole", QStringLiteral("message"));
    actionPanel->setFixedWidth(UiZoom::s(288));
    UiZoom::setStyle(actionPanel, QStringLiteral(R"(
        QFrame#agentActionPanel { background:#ffffff; border:1px solid #dedede; border-radius:12px; }
        QFrame#agentActionPanel QPushButton { background:transparent; border:0; color:#171717;
                                             text-align:left; padding:0 12px; font-size: @detail;
                                             border-radius:8px; }
        QFrame#agentActionPanel QPushButton:hover { background:#f5f5f5; }
        QFrame#agentActionPanel QPushButton:focus { border:1px solid #171717; }
        QFrame#agentActionPanel QPushButton#agentEffortSection,
        QFrame#agentActionPanel QPushButton#agentPolicySection,
        QFrame#agentActionPanel QPushButton#agentChooseWorkspaceButton { padding:0; }
        QFrame#agentActionPanel QPushButton#agentChooseWorkspaceButton {
            color:#171717;
        }
        QFrame#agentActionPanel QPushButton#agentChooseWorkspaceButton:hover {
            background:#f5f5f5;
        }
        QFrame#agentActionPanel QPushButton#agentOpenWorkspaceButton {
            color:#525252; text-align:center; padding:0; font-size: @body;
        }
        QFrame#agentActionPanel QPushButton:checked {
            background:#f0f0f0; color:#171717; font-weight:600;
        }
        QFrame#agentActionPanel QPushButton#agentClearConversation { color:#c62828; }
        QFrame#agentActionPanel QPushButton#agentClearConversation:hover { background:#f5f5f5; }
        QPushButton:disabled { color:#a3a3a3; }
    )"));
    auto* actionLayout = new QVBoxLayout(actionPanel);
    actionLayout->setContentsMargins(UiZoom::s(8), UiZoom::s(8), UiZoom::s(8), UiZoom::s(8));
    actionLayout->setSpacing(UiZoom::s(2));
    auto makeSummary = [actionPanel](const QString& name, const QString& title, const QString& initial,
                                     QLabel** currentValue) {
        auto* row = new QPushButton(actionPanel);
        row->setObjectName(name);
        row->setAccessibleName(title + QStringLiteral("：") + initial);
        row->setCursor(Qt::PointingHandCursor);
        row->setFixedHeight(UiZoom::s(54));
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(UiZoom::s(12), 0, UiZoom::s(12), 0);
        layout->setSpacing(UiZoom::s(10));
        auto* textColumn = new QVBoxLayout;
        textColumn->setContentsMargins(0, 0, 0, 0);
        textColumn->setSpacing(UiZoom::s(2));
        auto* label = new QLabel(title, row);
        UiZoom::setStyle(
            label, QStringLiteral(
                       "QLabel{background:transparent;border:0;color:#171717;font-size: @detail;font-weight:600;}"));
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        textColumn->addWidget(label);
        auto* value = new QLabel(initial, row);
        UiZoom::setStyle(value,
                         QStringLiteral("QLabel{background:transparent;border:0;color:#737373;font-size: @metadata;}"));
        value->setAttribute(Qt::WA_TransparentForMouseEvents);
        textColumn->addWidget(value);
        layout->addLayout(textColumn, 1);
        auto* arrow = new QLabel(QStringLiteral("›"), row);
        UiZoom::setStyle(arrow,
                         QStringLiteral("QLabel{background:transparent;border:0;color:#a3a3a3;font-size: @heading3;}"));
        arrow->setAttribute(Qt::WA_TransparentForMouseEvents);
        layout->addWidget(arrow);
        *currentValue = value;
        return row;
    };
    auto* modelSection = makeSummary(QStringLiteral("agentModelSection"), QStringLiteral("主模型"),
                                     QStringLiteral("未选择"), &runtime_->modelSectionValue);
    runtime_->modelSection = modelSection;
    runtime_->modelSectionValue->setObjectName(QStringLiteral("agentModelValue"));
    actionLayout->addWidget(modelSection);
    auto* modelOptions = new QWidget(actionPanel);
    runtime_->modelOptions = modelOptions;
    UiZoom::setStyle(modelOptions, QStringLiteral("background:#f5f5f5;border-radius:8px;"));
    auto* modelOptionsLayout = new QVBoxLayout(modelOptions);
    modelOptionsLayout->setContentsMargins(0, UiZoom::s(4), 0, UiZoom::s(4));
    modelOptionsLayout->setSpacing(0);
    for (const QString& model :
         {QStringLiteral("glm-5.4"), QStringLiteral("glm-5.3-flash"), QStringLiteral("deepseek-flash"),
          QStringLiteral("deepseek-v4-pro"), QStringLiteral("anthropic/claude-fable-5.2"),
          QStringLiteral("anthropic/claude-opus-5.5"), QStringLiteral("particle-ai/particle-1:free"),
          QStringLiteral("gpt-6.1-sol")}) {
        const QString title =
            model == QStringLiteral("gpt-6.1-sol") ? QStringLiteral("GPT-6.1 Sol") :
            model == QStringLiteral("particle-ai/particle-1:free") ? QStringLiteral("Particle-1（免费）") : model;
        auto* option = new QPushButton(title, modelOptions);
        if (model == QStringLiteral("particle-ai/particle-1:free"))
            option->setToolTip(QStringLiteral("免费主模型有额度限制；外部工具按各自规则计费。"));
        option->setObjectName(QStringLiteral("agentModelOption-") + model);
        option->setProperty("model", model);
        option->setCheckable(true);
        option->setAutoExclusive(true);
        option->setFixedHeight(UiZoom::s(38));
        UiZoom::setStyle(option,
                         QStringLiteral("QPushButton{padding-left:20px;text-align:left;background:#f5f5f5;}"
                                        "QPushButton:hover{background:#f0f0f0;}"
                                        "QPushButton:checked{background:#f0f0f0;color:#171717;font-weight:600;}"));
        modelOptionsLayout->addWidget(option);
        runtime_->modelOptionButtons.append(option);
        connect(option, &QPushButton::clicked, this, [this, actionPanel, model] {
            actionPanel->hide();
            // 先持久化再更新选中值；Key 缺失或 busy 不得留下乐观选中的假状态。
            refreshModelConfiguration();
            emit modelChangeRequested(model);
        });
    }
    actionLayout->addWidget(modelOptions);
    modelOptions->hide();
    auto* modelDivider = new QFrame(actionPanel);
    modelDivider->setFrameShape(QFrame::HLine);
    UiPalette::setStyleSheet(modelDivider, QStringLiteral("color:#f0f0f0;"));
    actionLayout->addWidget(modelDivider);

    auto* effortSection =
        makeSummary(QStringLiteral("agentEffortSection"), QStringLiteral("思考强度"),
                    QStringLiteral("标准"), &runtime_->effortSectionValue);
    runtime_->effortSection = effortSection;
    actionLayout->addWidget(effortSection);
    auto* effortOptions = new QWidget(actionPanel);
    runtime_->effortOptions = effortOptions;
    UiZoom::setStyle(effortOptions, QStringLiteral("background:#f5f5f5;border-radius:8px;"));
    auto* effortOptionsLayout = new QVBoxLayout(effortOptions);
    effortOptionsLayout->setContentsMargins(0, UiZoom::s(4), 0, UiZoom::s(4));
    effortOptionsLayout->setSpacing(0);
    const QList<QPair<QString, QString>> efforts = {{QStringLiteral("低"), QStringLiteral("low")},
                                                    {QStringLiteral("中"), QStringLiteral("medium")},
                                                    {QStringLiteral("高"), QStringLiteral("high")},
                                                    {QStringLiteral("超高"), QStringLiteral("xhigh")},
                                                    {QStringLiteral("最高"), QStringLiteral("max")}};
    for (const auto& effort : efforts) {
        auto* option = new QPushButton(effort.first, effortOptions);
        option->setObjectName(QStringLiteral("agentEffortOption-") + effort.second);
        option->setProperty("reasoningEffort", effort.second);
        option->setVisible(maiIsValidReasoningEffort(toUtf8(effort.second)));
        option->setCheckable(true);
        option->setAutoExclusive(true);
        option->setFixedHeight(UiZoom::s(38));
        UiZoom::setStyle(option,
                         QStringLiteral("QPushButton{padding-left:20px;text-align:left;background:#f5f5f5;}"
                                        "QPushButton:hover{background:#f0f0f0;}"
                                        "QPushButton:checked{background:#f0f0f0;color:#171717;font-weight:600;}"));
        effortOptionsLayout->addWidget(option);
        runtime_->effortOptionButtons.append(option);
        connect(option, &QPushButton::clicked, this, [this, actionPanel, effort] {
            actionPanel->hide();
            refreshModelConfiguration();
            emit reasoningEffortChangeRequested(effort.second);
        });
    }
    actionLayout->addWidget(effortOptions);
    effortOptions->hide();
    auto* effortDivider = new QFrame(actionPanel);
    effortDivider->setFrameShape(QFrame::HLine);
    UiPalette::setStyleSheet(effortDivider, QStringLiteral("color:#f0f0f0;"));
    actionLayout->addWidget(effortDivider);

    auto* policySection = makeSummary(QStringLiteral("agentPolicySection"), QStringLiteral("操作权限"),
                                      QStringLiteral("请求批准"), &runtime_->policySectionValue);
    runtime_->policySection = policySection;
    actionLayout->addWidget(policySection);
    auto* policyOptions = new QWidget(actionPanel);
    runtime_->policyOptions = policyOptions;
    UiZoom::setStyle(policyOptions, QStringLiteral("background:#f5f5f5;border-radius:8px;"));
    auto* policyOptionsLayout = new QVBoxLayout(policyOptions);
    policyOptionsLayout->setContentsMargins(0, UiZoom::s(4), 0, UiZoom::s(4));
    policyOptionsLayout->setSpacing(0);
    const QList<QPair<QString, MaiApprovalPolicy>> policies = {
        {QStringLiteral("请求批准"), MaiApprovalPolicy::OnRequest},
        {QStringLiteral("帮我批准"), MaiApprovalPolicy::UnlessTrusted},
        {QStringLiteral("完全访问"), MaiApprovalPolicy::Never}};
    for (const auto& choice : policies) {
        auto* option = new QPushButton(choice.first, policyOptions);
        option->setObjectName(QStringLiteral("agentPolicyOption-") + choice.first);
        option->setProperty("policyValue", static_cast<int>(choice.second));
        option->setCheckable(true);
        option->setAutoExclusive(true);
        option->setFixedHeight(UiZoom::s(38));
        UiZoom::setStyle(option,
                         QStringLiteral("QPushButton{padding-left:20px;text-align:left;background:#f5f5f5;}"
                                        "QPushButton:hover{background:#f0f0f0;}"
                                        "QPushButton:checked{background:#f0f0f0;color:#171717;font-weight:600;}"));
        policyOptionsLayout->addWidget(option);
        runtime_->policyOptionButtons.append(option);
        connect(option, &QPushButton::clicked, this, [this, actionPanel, choice] {
            actionPanel->hide();
            selectApprovalPolicy(choice.second);
        });
    }
    actionLayout->addWidget(policyOptions);
    policyOptions->hide();
    auto* sectionDivider = new QFrame(actionPanel);
    sectionDivider->setFrameShape(QFrame::HLine);
    UiPalette::setStyleSheet(sectionDivider, QStringLiteral("color:#f0f0f0;"));
    actionLayout->addWidget(sectionDivider);
    auto* workspaceRow = new QWidget(actionPanel);
    auto* workspaceLayout = new QHBoxLayout(workspaceRow);
    workspaceLayout->setContentsMargins(0, 0, 0, 0);
    workspaceLayout->setSpacing(UiZoom::s(2));
    workspaceRow->setFixedHeight(UiZoom::s(54));
    actionLayout->addWidget(workspaceRow);
    auto* divider = new QFrame(actionPanel);
    divider->setFrameShape(QFrame::HLine);
    UiPalette::setStyleSheet(divider, QStringLiteral("color:#f0f0f0;"));
    actionLayout->addWidget(divider);
    auto* clearButton = new QPushButton(QStringLiteral("清空当前对话"), actionPanel);
    clearButton->setObjectName(QStringLiteral("agentClearConversation"));
    clearButton->setFixedHeight(UiZoom::s(42));
    actionLayout->addWidget(clearButton);
    connect(clearButton, &QPushButton::clicked, this, [this, actionPanel] {
        actionPanel->hide();
        onClear();
    });
    const auto positionPopup = [actionPanel, moreButton] {
        actionPanel->adjustSize();
        QPoint position = moreButton->mapToGlobal(
            QPoint(moreButton->width() - actionPanel->width(), moreButton->height() + UiZoom::s(6)));
        QScreen* screen = QGuiApplication::screenAt(position);
        if (!screen) screen = QGuiApplication::primaryScreen();
        if (screen) {
            const QRect available = screen->availableGeometry();
            position.setX(qBound(available.left(), position.x(), available.right() - actionPanel->width() + 1));
            if (position.y() + actionPanel->height() > available.bottom())
                position.setY(moreButton->mapToGlobal(QPoint(0, 0)).y() - actionPanel->height() - UiZoom::s(6));
        }
        actionPanel->move(position);
    };
    connect(modelSection, &QPushButton::clicked, this,
            [modelOptions, effortOptions, policyOptions, positionPopup] {
                const bool expand = !modelOptions->isVisible();
                effortOptions->hide();
                policyOptions->hide();
                modelOptions->setVisible(expand);
                positionPopup();
            });
    connect(effortSection, &QPushButton::clicked, this,
            [modelOptions, effortOptions, policyOptions, positionPopup] {
                const bool expand = !effortOptions->isVisible();
                modelOptions->hide();
                policyOptions->hide();
                effortOptions->setVisible(expand);
                positionPopup();
            });
    connect(policySection, &QPushButton::clicked, this,
            [modelOptions, effortOptions, policyOptions, positionPopup] {
                const bool expand = !policyOptions->isVisible();
                modelOptions->hide();
                effortOptions->hide();
                policyOptions->setVisible(expand);
                positionPopup();
            });
    connect(moreButton, &QPushButton::clicked, this, [actionPanel, positionPopup] {
        if (actionPanel->isVisible())
            actionPanel->hide();
        else {
            positionPopup();
            actionPanel->show();
            actionPanel->raise();
        }
    });
    updateApprovalPolicyUi();
    runtime_->send = new QPushButton(runtime_->editor);
    runtime_->send->setObjectName(QStringLiteral("agentSendButton"));
    runtime_->send->setCursor(Qt::PointingHandCursor);
    runtime_->send->setFixedSize(UiZoom::s(36), UiZoom::s(36));
    runtime_->send->setIconSize(QSize(UiZoom::s(18), UiZoom::s(18)));
    runtime_->editor->setCornerAction(runtime_->send);
    runtime_->stop = new QPushButton(runtime_->editor);
    runtime_->stop->setObjectName(QStringLiteral("agentStopButton"));
    runtime_->stop->setAccessibleName(QStringLiteral("停止当前任务"));
    runtime_->stop->setToolTip(QStringLiteral("停止当前任务"));
    runtime_->stop->setCursor(Qt::PointingHandCursor);
    runtime_->stop->setFixedSize(UiZoom::s(36), UiZoom::s(36));
    runtime_->stop->setIconSize(QSize(UiZoom::s(18), UiZoom::s(18)));
    runtime_->stop->setIcon(makeComposerActionIcon(true, QColor(QString::fromLatin1(kDanger))));
    UiPalette::setStyleSheet(runtime_->stop, UiZoom::scaleQss(
        QStringLiteral("QPushButton#agentStopButton{background:#f5f5f5;border:1px solid #d4d4d4;border-radius:18px;}"
                       "QPushButton#agentStopButton:hover{background:#ededed;}")));
    runtime_->stop->hide();
    runtime_->editor->setSecondaryLeadingAction(runtime_->stop);
    connect(runtime_->stop, &QPushButton::clicked, this, [this] {
        // Stop 只触及点击时的会话，不清理正在编辑的内容或附件。
        const QString session = runtime_->sessionId;
        const QString turn = fromUtf8(runtime_->controller->agent().activeTurnId(toUtf8(session)));
        if (!session.isEmpty() && !runtime_->controller->interrupt(session, turn))
            appendNotice(runtime_->controller->lastError(), true);
    });

    runtime_->chooseWorkspace = new QPushButton(workspaceRow);
    runtime_->chooseWorkspace->setObjectName(QStringLiteral("agentChooseWorkspaceButton"));
    runtime_->chooseWorkspace->setAccessibleName(QStringLiteral("切换当前会话工作目录"));
    runtime_->chooseWorkspace->setCursor(Qt::PointingHandCursor);
    runtime_->chooseWorkspace->setFixedHeight(UiZoom::s(54));
    runtime_->chooseWorkspace->setToolTip(QStringLiteral("切换当前会话工作目录"));
    auto* workspaceButtonLayout = new QHBoxLayout(runtime_->chooseWorkspace);
    workspaceButtonLayout->setContentsMargins(UiZoom::s(12), 0, 0, 0);
    workspaceButtonLayout->setSpacing(UiZoom::s(10));
    auto* folderIcon = new QLabel(runtime_->chooseWorkspace);
    folderIcon->setPixmap(style()->standardIcon(QStyle::SP_DirIcon).pixmap(UiZoom::s(18), UiZoom::s(18)));
    UiPalette::setStyleSheet(folderIcon, QStringLiteral("background:transparent;border:0;"));
    folderIcon->setAttribute(Qt::WA_TransparentForMouseEvents);
    workspaceButtonLayout->addWidget(folderIcon);
    auto* workspaceText = new QVBoxLayout;
    workspaceText->setContentsMargins(0, 0, 0, 0);
    workspaceText->setSpacing(UiZoom::s(2));
    auto* workspaceTitle = new QLabel(QStringLiteral("工作目录"), runtime_->chooseWorkspace);
    UiZoom::setStyle(
        workspaceTitle,
        QStringLiteral("QLabel{background:transparent;border:0;color:#171717;font-size: @detail;font-weight:600;}"));
    workspaceTitle->setAttribute(Qt::WA_TransparentForMouseEvents);
    workspaceText->addWidget(workspaceTitle);
    runtime_->workspaceSectionValue = new QLabel(QStringLiteral("未选择"), runtime_->chooseWorkspace);
    UiZoom::setStyle(runtime_->workspaceSectionValue,
                     QStringLiteral("QLabel{background:transparent;border:0;color:#737373;font-size: @metadata;}"));
    runtime_->workspaceSectionValue->setAttribute(Qt::WA_TransparentForMouseEvents);
    workspaceText->addWidget(runtime_->workspaceSectionValue);
    workspaceButtonLayout->addLayout(workspaceText, 1);
    workspaceLayout->addWidget(runtime_->chooseWorkspace, 1);
    connect(runtime_->chooseWorkspace, &QPushButton::clicked, this, [this] {
        runtime_->actionPanel->hide();
        QString initial = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        if (!runtime_->directory.isEmpty()) initial = runtime_->directory;
        const QString selected = QFileDialog::getExistingDirectory(this, QStringLiteral("选择创作中心工作目录"),
                                                                   initial, QFileDialog::ShowDirsOnly);
        if (!selected.isEmpty()) openSessionInDirectory(selected);
    });
    auto* openWorkspace = new QPushButton(QStringLiteral("↗"), workspaceRow);
    openWorkspace->setObjectName(QStringLiteral("agentOpenWorkspaceButton"));
    openWorkspace->setCursor(Qt::PointingHandCursor);
    openWorkspace->setFixedSize(UiZoom::s(36), UiZoom::s(36));
    openWorkspace->setAccessibleName(QStringLiteral("打开当前工作目录"));
    openWorkspace->setToolTip(QStringLiteral("打开当前工作目录"));
    workspaceLayout->addWidget(openWorkspace);
    connect(openWorkspace, &QPushButton::clicked, this, [this] {
        runtime_->actionPanel->hide();
        requestHistoryRead(0, {}, {}, [this] {
            if (runtime_->historyRead->exists)
                QDesktopServices::openUrl(
                    QUrl::fromLocalFile(fromUtf8(runtime_->historyRead->session.directory)));
        });
    });

    auto* messageComposerSplitter = new ComposerResizeSplitter(this);
    runtime_->composerSplitter = messageComposerSplitter;
    messageComposerSplitter->setObjectName(QStringLiteral("agentMessageComposerSplitter"));
    messageComposerSplitter->setChildrenCollapsible(false);
    UiPalette::setStyleSheet(messageComposerSplitter,
        QStringLiteral("QSplitter::handle{background:transparent;}"
                       "QSplitter::handle:vertical{height:1px;}"
                       "QSplitter::handle:hover{background:transparent;}"));
    messageComposerSplitter->addWidget(conversationSurface);
    messageComposerSplitter->addWidget(composerHost);
    messageComposerSplitter->setStretchFactor(0, 1);
    messageComposerSplitter->setStretchFactor(1, 0);
    messageComposerSplitter->setSizes(QList<int>() << UiZoom::s(620) << UiZoom::s(140));
    root->addWidget(messageComposerSplitter, 1);

    setRunning(false);
    connect(runtime_->send, &QPushButton::clicked, this, &AgentChatPanel::onSend);

    // ---- 接事件 ----
    // 这些信号全部已经在主线程上了（AgentController
    // 负责把它们从核心的线程搬过来）。控件在这里更新，存储读取仍交给同一个 worker。
    // **每一条都要先认会话。**
    //
    // 子 Agent 是并发跑在另一个会话里的。不认的话它的正文会接进父的回答里、
    // 它跑完会把发送按钮从「停止」翻回「发送」、它的标题会顶掉头部那一行——
    // 而用户看到的是「AI 自己说了些我没问的话」。
    //
    // 以前只有一个会话在跑，忽略 sessionId 是无害的；现在不是了。
    connect(&controller, &AgentController::turnStarted, this, [this](const QString& sessionId, const QString& turnId) {
        if (!isCurrentSession(sessionId) ||
            runtime_->controller->agent().activeTurnId(toUtf8(sessionId)) != toUtf8(turnId))
            return;
        // 绑定/调度等入口不经过 onSend；由实际受理轮次开启同一等待 UI。
        // 本地 onSend 的即时反馈仍可保留，startPendingThinking 本身去重。
        refreshCompactionNotice(nullptr);
        setRunning(true);
        refreshTurnFailureNotice();
        startPendingThinking();
        scrollToBottom();
    });
    connect(&controller, &AgentController::contextStatusChanged, this, [this](const QString& sessionId) {
        if (isCurrentSession(sessionId)) refreshContextSize();
    });
    connect(&controller, &AgentController::modelRequestRetrying, this,
            [this](const QString& sessionId, const QString&, int, int, qint64, bool) {
                if (isCurrentSession(sessionId)) {
                    refreshModelRetryProgress();
                    scrollToBottom();
                }
            });
    connect(&controller, &AgentController::modelRequestRetryCleared, this,
            [this](const QString& sessionId, const QString&) {
                if (!isCurrentSession(sessionId) || refreshModelRetryProgress()) return;
                if (runtime_->pendingThinking) runtime_->pendingThinking->setCaption(QStringLiteral("正在思考…"));
                if (!runtime_->controller->agent().isBusy(toUtf8(sessionId))) clearPendingThinking();
            });
    connect(&controller, &AgentController::textDelta, this,
            [this](const QString& sessionId, const QString& messageId, const QString& partId, const QString& delta) {
                if (!isCurrentSession(sessionId)) {
                    noteOtherSession(sessionId, delta, partId);
                    return;
                }
                clearPendingThinking();
                appendAnswerDelta(messageId, partId, delta);
            });
    connect(&controller, &AgentController::userMessageAdded, this,
            [this](const QString& sessionId, const QString& messageId) {
                if (!isCurrentSession(sessionId) || runtime_->renderedUserMessages.contains(messageId)) return;
                requestHistoryRead(0, {}, {messageId}, [this, sessionId, messageId] {
                    MaiSession session;
                    MaiMessage message;
                    if (readSession(sessionId, session) &&
                        readMessage(sessionId, messageId, message)) {
                        appendStoredUserMessage(message, session);
                        scrollToBottom();
                    }
                });
            });
    connect(&controller, &AgentController::toolPartChanged, this,
            [this](const QString& sessionId, const QString& messageId, const QString& partId) {
                receiveStoredToolChange(sessionId, messageId, partId);
            });
    connect(&controller, &AgentController::permissionAsked, this,
            [this](const QString& permissionId, const QString& sessionId) {
                // 当前会话和它的子 Agent 可以在这里审批；其它根会话的审批留在
                // 它自己的会话中，切回去时从核心待审批列表恢复。
                (void)sessionId;
                showApproval(permissionId);
            });
    connect(&controller, &AgentController::questionAsked, this,
            [this](const QString& questionId, const QString& sessionId, const QString& partId) {
                markQuestionHistoryDirty(sessionId, partId);
                showQuestion(questionId);
            });
    connect(&controller, &AgentController::questionAnswered, this,
            [this](const QString& questionId, const QString& sessionId) {
                markQuestionHistoryDirty(sessionId);
                if (runtime_->pendingQuestionId == questionId) clearQuestion();
                showQuestion(QString());
            });
    connect(&controller, &AgentController::turnFinished, this, [this](const QString& sessionId) {
        requestHistoryRead(1, {}, {}, [this, sessionId] {
            if (readBelongsToSession(sessionId)) {
                reconcileQuestion();
                showQuestion(QString());
            }
            if (!isCurrentSession(sessionId)) {
                noteOtherSession(sessionId, QString());
                return;
            }
            clearPendingThinking();
            setRunning(false);
            refreshTaskEntry();
            refreshTurnFailureNotice();
            emit sessionListChanged();
            flushAnswers();
            MaiSession current;
            if (readSession(runtime_->sessionId, current)) {
                for (const QString& id : runtime_->loadedMessageIds) appendQuoteAction(id);
                const auto recent = runtime_->historyRead->page;
                if (!recent.empty() && recent.front().role == MaiRole::Assistant &&
                    recent.front().completed != 0)
                    appendTextMediaCards(fromUtf8(recent.front().id),
                                         fromUtf8(recent.front().text()),
                                         fromUtf8(current.directory));
            }
            refreshContextSize();
            scrollToBottom();
        });
    });
    connect(&controller, &AgentController::turnFailed, this,
            [this](const QString& sessionId, const QString& message) {
                requestHistoryRead(0, {}, {}, [this, sessionId, message] {
                    if (readBelongsToSession(sessionId)) {
                        reconcileQuestion();
                        showQuestion(QString());
                    }
                    if (!isCurrentSession(sessionId)) {
                        noteOtherSession(sessionId, message);
                        return;
                    }
                    clearPendingThinking();
                    setRunning(false);
                    refreshTaskEntry();
                    flushAnswers();
                    refreshTurnFailureNotice(&message);
                });
            });
    connect(&controller, &AgentController::sessionTitleChanged, this, [this](const QString&, const QString&) {
        // 列表展示所有会话。后台会话改名也要刷新，不能因用户已经切走而遗漏；
        // 当前页的标题和消息仍由各自的会话过滤处理。
        emit sessionListChanged();
        refreshModelConfiguration();
    });
    connect(&controller, &AgentController::sessionStructureChanged, this, [this] {
        auto sessions = std::make_shared<std::vector<MaiSession>>();
        runtime_->controller->readOnWorker(
            this, [sessions](MaiAgent& agent) { *sessions = agent.listSessions(); },
            [this, sessions] {
                QSet<QString> current;
                for (const auto& session : *sessions) current.insert(fromUtf8(session.id));
                for (const auto& saved : runtime_->savedConversations.keys()) {
                    if (current.contains(saved)) continue;
                    runtime_->savedConversations.remove(saved);
                    runtime_->savedConversationLru.removeAll(saved);
                }
                if (!runtime_->sessionId.isEmpty() && !current.contains(runtime_->sessionId)) {
                    for (const auto& session : *sessions) {
                        if (session.isRoot()) {
                            openSession(fromUtf8(session.id));
                            return;
                        }
                    }
                    openSession();
                    return;
                }
                emit sessionListChanged();
                // A newly discovered child can be created after the active
                // page's dependency list was captured. Reconcile that actual
                // structure on the worker, including question/child controls.
                requestHistoryRead(0, {}, {}, [this] {
                    if (!runtime_->historyRead->exists) return;
                    if (runtime_->directory != fromUtf8(runtime_->historyRead->session.directory)) {
                        openSession(runtime_->sessionId);
                        return;
                    }
                    restoreConversationControls(runtime_->running && runtime_->pendingThinking == nullptr &&
                        runtime_->pendingQuestionId.isEmpty(), false);
                    refreshModelConfiguration();
                });
            });
    });
}

void AgentChatPanel::receiveStoredToolChange(const QString& sessionId, const QString& messageId,
                                             const QString& partId) {
    if (!runtime_->historyRead) {
        requestHistoryRead(0, {}, {sessionId + QChar(0x1f) + messageId},
                           [this, sessionId, messageId, partId] {
                               receiveStoredToolChange(sessionId, messageId, partId);
                           });
        return;
    }
    // This authoritative tool read can finish after a newer Core retry event.
    // Reconcile the current activity at callback exit, including early returns;
    // the completed tool's old generic-thinking cleanup cannot own that state.
    const QPointer<AgentChatPanel> alive(this);
    const auto keepCurrentRecovery = qScopeGuard([alive] {
        if (!alive) return;
        const auto retry = alive->runtime_->controller->modelRetryProgress(alive->runtime_->sessionId);
        if (retry && !alive->runtime_->pendingThinking) {
            qInfo("model_retry_projection_restored source=tool-snapshot attempt=%d limit=%d waiting=%d",
                retry->status.attempt, retry->status.limit, retry->status.waitingForConnection ? 1 : 0);
        }
        alive->refreshModelRetryProgress();
    });
    // QuestionAnswered precedes tool persistence. Invalidate dormant
    // pages again on the canonical part update, including nested children.
    bool knownQuestion = runtime_->questionPartIds.contains(partId);
    for (auto it = runtime_->savedConversations.cbegin();
         !knownQuestion && it != runtime_->savedConversations.cend(); ++it)
        knownQuestion = it.value()->questionPartIds.contains(partId);
    MaiMessage persisted;
    if (knownQuestion && readMessage(sessionId, messageId, persisted))
        for (const auto& part : persisted.parts) {
            const auto* tool = std::get_if<MaiToolPart>(&part.body);
            if (fromUtf8(part.id) != partId || !tool || tool->tool != "question") continue;
            markQuestionHistoryDirty(sessionId);
            if (readBelongsToSession(sessionId)) {
                reconcileQuestion();
                showQuestion(QString());
                appendQuestionPart(sessionId, messageId, part);
                scrollToBottom();
            }
            return;
        }
    // 问题也可能因取消或超时结束，并没有真实的用户回答事件。
    // 工具状态落库后检查权威列表；子任务仍由父页面处理提问。
    if (readBelongsToSession(sessionId)) reconcileQuestion();
    if (!isCurrentSession(sessionId)) {
        if (!readBelongsToSession(sessionId)) return;
        MaiMessage questionMessage;
        if (readMessage(sessionId, messageId, questionMessage))
            for (const auto& part : questionMessage.parts)
                if (fromUtf8(part.id) == partId && appendQuestionPart(sessionId, messageId, part)) {
                    scrollToBottom();
                    return;
                }
        ToolCard* card = runtime_->toolCards.value(partId, nullptr);
        ToolGroupCard* group = runtime_->toolCardGroups.value(partId, nullptr);
        if (!card || !group) return;
        MaiMessage message;
        if (!readMessage(sessionId, messageId, message)) return;
        {
            for (const MaiMessagePart& part : message.parts) {
                if (fromUtf8(part.id) != partId) continue;
                const auto* tool = std::get_if<MaiToolPart>(&part.body);
                if (!tool) return;
                card->apply(tool->state,
                            card->isWaitingForUser() && tool->state == MaiToolState::Pending);
                card->setDetail(tool->state == MaiToolState::Error ? fromUtf8(tool->error)
                                                                   : fromUtf8(tool->output));
                group->setSummary(message, runtime_->toolCards);
                return;
            }
        }
        return;
    }
    clearPendingThinking();
    refreshToolCard(messageId, partId);
}

AgentChatPanel::~AgentChatPanel() {
    runtime_->historyCancellation->store(true);
    for (auto it = runtime_->pendingImports.cbegin(); it != runtime_->pendingImports.cend(); ++it) {
        it->canceled->store(true);
        removeComposerMediaDirectory(it.key());
    }
    for (const QString& path : runtime_->unsentImportedPaths) {
        QFile::remove(path);
        QDir().rmdir(QFileInfo(path).absolutePath());
    }
}

bool AgentChatPanel::isCurrentSession(const QString& sessionId) const {
    return sessionId == runtime_->sessionId;
}

QString AgentChatPanel::sessionId() const {
    return runtime_->sessionId;
}

void AgentChatPanel::setModelLabel(const QString& label, bool configured) {
    const QString displayLabel =
        label == QStringLiteral("gpt-6.1-sol") ? QStringLiteral("GPT-6.1 Sol") :
        label == QStringLiteral("particle-ai/particle-1:free") ? QStringLiteral("Particle-1（免费）") : label;
    // The raw identifier remains the capability/selection source; only its visible label changes.
    runtime_->modelChip->setText(label);
    runtime_->modelConfigured = configured && label != QStringLiteral("未配置模型") && !label.trimmed().isEmpty();
    runtime_->modelChip->setEnabled(runtime_->modelConfigured && !runtime_->running);
    if (runtime_->modelSectionValue) runtime_->modelSectionValue->setText(displayLabel);
    if (runtime_->modelSection)
        runtime_->modelSection->setAccessibleName(QStringLiteral("主模型：%1").arg(displayLabel));
    for (QPushButton* option : runtime_->modelOptionButtons) {
        // 自定义/本地型号不属于云选项时，旧云选中状态也必须清掉。
        option->setAutoExclusive(false);
        option->setChecked(option->property("model").toString() == label);
        option->setAutoExclusive(true);
    }
    {
        // Host labels can describe connection state rather than identify a model.
        // An existing session's effective configuration is authoritative, even
        // while credentials are pending or the displayed label names another
        // model. A blank page filters only a recognized cloud model ID; without
        // an actual ID it shows the public directory using the registry's empty
        // model contract. No display text is passed to capability gates.
        QString actualModel;
        if (!runtime_->sessionId.isEmpty()) {
            AgentController::SessionModelConfiguration configuration;
            if (runtime_->historyRead && runtime_->historyRead->exists &&
                runtime_->controller->sessionModelConfiguration(runtime_->historyRead->session, configuration))
                actualModel = configuration.model;
            else if (!runtime_->historyRead)
                refreshModelConfiguration();
        } else {
            const QString candidate = label.trimmed();
            if (maiCloudModelInfo(toUtf8(candidate))) actualModel = candidate;
        }
        const auto info = maiCloudModelInfo(toUtf8(actualModel));
        QString provider;
        if (info) {
            if (info->provider == "openai")
                provider = QStringLiteral("OpenAI");
            else if (info->provider == "glm")
                provider = QStringLiteral("智谱 GLM");
            else if (info->provider == "deepseek")
                provider = QStringLiteral("DeepSeek");
            else if (info->provider == "openrouter")
                provider = QStringLiteral("OpenRouter");
        }
        if (provider.isEmpty() && !actualModel.isEmpty()) provider = QStringLiteral("提供商未确认");
        runtime_->modelProvider->setText(provider);
        runtime_->modelProvider->setToolTip(QStringLiteral("模型提供商：%1\n当前模型：%2").arg(provider, actualModel));
        runtime_->modelProvider->setVisible(!provider.isEmpty());
        if (runtime_->welcomeView)
            static_cast<WelcomeView*>(runtime_->welcomeView)
                ->setTools(runtime_->controller->availableToolSpecs(actualModel));
    }
}

void AgentChatPanel::setReasoningEffortLabel(const QString& effort) {
    if (!runtime_->sessionId.isEmpty() && !runtime_->historyRead) {
        requestHistoryRead(0, {}, {}, [this, effort] { setReasoningEffortLabel(effort); });
        return;
    }
    QString model = runtime_->modelChip->text();
    AgentController::SessionModelConfiguration configuration;
    if (runtime_->historyRead && runtime_->historyRead->exists &&
        runtime_->controller->sessionModelConfiguration(runtime_->historyRead->session, configuration))
        model = configuration.model;
    const QString normalized = fromUtf8(maiNormalizeReasoningEffortForModel(toUtf8(model), toUtf8(effort)));
    const QString title = normalized == QStringLiteral("low")      ? QStringLiteral("低")
                          : normalized == QStringLiteral("medium") ? QStringLiteral("中")
                          : normalized == QStringLiteral("xhigh")  ? QStringLiteral("超高")
                          : normalized == QStringLiteral("max")    ? QStringLiteral("最高")
                          : normalized.isEmpty()                   ? QStringLiteral("跟随默认")
                                                                   : QStringLiteral("高");
    if (runtime_->effortSectionValue) runtime_->effortSectionValue->setText(title);
    if (runtime_->effortSection) runtime_->effortSection->setAccessibleName(QStringLiteral("思考强度：%1").arg(title));
    for (QPushButton* option : runtime_->effortOptionButtons) {
        const QString value = option->property("reasoningEffort").toString();
        option->setVisible(maiIsValidReasoningEffortForModel(toUtf8(model), toUtf8(value)));
        option->setChecked(value == normalized);
    }
}

bool AgentChatPanel::applySelectedModel(const QString& model) {
    const QString selected = model.trimmed();
    if (runtime_->sessionId.isEmpty()) openSession();
    const bool applied = !runtime_->sessionId.isEmpty() &&
                         runtime_->controller->setSessionModelConfiguration(runtime_->sessionId, selected);
    if (!applied) {
        appendNotice(runtime_->controller->lastError(), true);
        return false;
    }
    refreshModelConfiguration();
    return true;
}

void AgentChatPanel::refreshModelConfiguration() {
    if (!runtime_->historyRead) {
        requestHistoryRead(0, {}, {}, [this] { refreshModelConfiguration(); });
        return;
    }
    AgentController::SessionModelConfiguration configuration;
    if (!runtime_->historyRead->exists || !runtime_->controller->sessionModelConfiguration(
                                              runtime_->historyRead->session, configuration))
        return;
    const QString directory =
        QDir::toNativeSeparators(fromUtf8(runtime_->historyRead->session.directory));
    QString name = QFileInfo(directory).fileName();
    if (name.isEmpty()) name = directory;
    runtime_->workspaceSectionValue->setText(
        runtime_->workspaceSectionValue->fontMetrics().elidedText(
            name, Qt::ElideMiddle, runtime_->actionPanel->width() - UiZoom::s(128)));
    runtime_->chooseWorkspace->setToolTip(
        QStringLiteral("当前工作目录：%1\n点击切换当前会话工作目录").arg(directory));
    setModelLabel(configuration.model, configuration.configured);
    setReasoningEffortLabel(configuration.reasoningEffort);
}

void AgentChatPanel::setOpenVideoCallback(std::function<void(const QString&, const QStringList&)> callback) {
    openVideo_ = std::move(callback);
}

QStringList AgentChatPanel::currentVideoPaths() const {
    MaiSession session;
    if (!runtime_->controller->agent().getSession(toUtf8(runtime_->sessionId), session)) return {};
    const QString workspace = fromUtf8(session.directory);
    QStringList paths;
    for (const MaiMessage& message : runtime_->controller->agent().listMessages(toUtf8(runtime_->sessionId))) {
        if (message.role != MaiRole::Assistant) continue;
        for (const MaiMessagePart& part : message.parts) {
            const auto* tool = std::get_if<MaiToolPart>(&part.body);
            if (!tool || tool->tool != "agent_send_media" || tool->state != MaiToolState::Completed) continue;
            const QJsonObject artifact = QJsonDocument::fromJson(fromUtf8(tool->output).toUtf8()).object();
            if (artifact.value(QStringLiteral("delivery")).toString() != QStringLiteral("current_ai_session") ||
                artifact.value(QStringLiteral("type")).toString() != QStringLiteral("video"))
                continue;
            const QString path = fromUtf8(
                maiResolvePathWithinRoot(toUtf8(workspace), toUtf8(artifact.value(QStringLiteral("path")).toString())));
            if (QFileInfo(path).isFile() && !paths.contains(path)) paths.append(path);
        }
        for (const LocalMediaMention& mention : localMediaMentions(fromUtf8(message.text()), workspace)) {
            if (mention.video && QFileInfo(mention.path).isFile() && !paths.contains(mention.path))
                paths.append(mention.path);
        }
    }
    return paths;
}

void AgentChatPanel::setForwardMediaCallback(std::function<void(const QString&, const QString&)> callback) {
    forwardMedia_ = std::move(callback);
}

void AgentChatPanel::setConversationHostBinder(ConversationMessageView::HostBinder binder) {
    runtime_->hostBinder = std::move(binder);
}

void AgentChatPanel::setVideoCircleAvailable(bool available) {
    runtime_->videoCircleAvailable = available;
    runtime_->videoCircleButton->setVisible(available);
    for (auto it = runtime_->videoCirclePublishButtons.begin(); it != runtime_->videoCirclePublishButtons.end();) {
        if (!*it) {
            it = runtime_->videoCirclePublishButtons.erase(it);
        } else {
            (*it)->setVisible(available);
            ++it;
        }
    }
}

void AgentChatPanel::setCloudDriveAvailable(bool available) {
    runtime_->cloudDriveAvailable = available;
    for (auto it = runtime_->cloudDriveSaveButtons.begin(); it != runtime_->cloudDriveSaveButtons.end();) {
        if (!*it) {
            it = runtime_->cloudDriveSaveButtons.erase(it);
        } else {
            (*it)->setVisible(available);
            ++it;
        }
    }
}

void AgentChatPanel::selectApprovalPolicy(MaiApprovalPolicy policy) {
    if (!runtime_->controller->setApprovalPolicy(policy)) {
        appendNotice(runtime_->controller->lastError(), true);
        return;
    }
    QSettings settings;
    settings.setValue(QStringLiteral("agent/approvalPolicy"),
                      policy == MaiApprovalPolicy::Never           ? QStringLiteral("never")
                      : policy == MaiApprovalPolicy::UnlessTrusted ? QStringLiteral("unless_trusted")
                                                                   : QStringLiteral("on_request"));
    settings.sync();
    updateApprovalPolicyUi();
}

void AgentChatPanel::updateApprovalPolicyUi() {
    const MaiApprovalPolicy policy = runtime_->controller->approvalPolicy();
    for (QAction* action : runtime_->hint->menu()->actions()) {
        action->setChecked(action->data().toInt() == static_cast<int>(policy));
    }
    if (policy == MaiApprovalPolicy::Never) {
        runtime_->hint->setText(QStringLiteral("完全访问"));
        runtime_->hint->setToolTip(QStringLiteral("一般操作不逐次询问；付费操作仍会确认。"));
    } else if (policy == MaiApprovalPolicy::UnlessTrusted) {
        runtime_->hint->setText(QStringLiteral("帮我批准"));
        runtime_->hint->setToolTip(
            QStringLiteral("每个文件首次变更先询问，此后本会话免问；网络和高风险命令仍会询问。"));
    } else {
        runtime_->hint->setText(QStringLiteral("请求批准"));
        runtime_->hint->setToolTip(QStringLiteral("文件变更、访问网络或执行高风险命令前会询问；可单独授权文件。"));
    }
    if (runtime_->policySectionValue) runtime_->policySectionValue->setText(runtime_->hint->text());
    if (runtime_->policySection)
        runtime_->policySection->setAccessibleName(QStringLiteral("操作权限：%1").arg(runtime_->hint->text()));
    for (QPushButton* option : runtime_->policyOptionButtons) {
        const bool selected = option->property("policyValue").toInt() == static_cast<int>(policy);
        option->setChecked(selected);
    }
}

void AgentChatPanel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    refreshTaskEntry();
}

void AgentChatPanel::refreshTaskEntry() {
    if (!isVisible() || runtime_->sessionId.isEmpty()) return;
    const QString owner = runtime_->sessionId;
    runtime_->tasksButton->refreshTasks([this, owner](const QJsonObject& request,
                                                      AgentSessionTaskDialog::Completion done) {
        runtime_->controller->manageSessionTasks(owner, request, this, std::move(done));
    });
}

void AgentChatPanel::openSession(const QString& sessionId) {
    openSessionInternal(sessionId, false);
}

void AgentChatPanel::openSessionInternal(const QString& sessionId, bool keepBlankDraft) {
    ConversationLoadProfile profile("open");
    if (sessionId.isEmpty()) {
        const QString directory = defaultWorkspaceDirectory(defaultWorkspaceDirectory_, defaultWorkspaceConfigured_);
        if (directory.isEmpty()) {
            appendNotice(QStringLiteral("无法创建创作中心工作目录"), true);
            return;
        }
        createSessionInDirectory(directory);
        return;
    }
    const QString nextSession = sessionId;
    const bool adoptingBlankDraft = keepBlankDraft && runtime_->sessionId.isEmpty();
    cancelHistoryRead();
    std::shared_ptr<ConversationState> retained;
    if (runtime_->sessionId != nextSession) {
        runtime_->tasksButton->forgetTasks();
        if (runtime_->taskDialog) runtime_->taskDialog->close();
        // Remove the destination before saving the current page: at capacity,
        // the requested page must not be evicted while making room for this one.
        retained = runtime_->savedConversations.take(nextSession);
        runtime_->savedConversationLru.removeAll(nextSession);
        saveConversationPage();
        clearQuote();
        if (!runtime_->sessionId.isEmpty()) {
            if (runtime_->editor->document()->isEmpty())
                runtime_->composerDrafts.remove(runtime_->sessionId);
            else
                runtime_->composerDrafts.insert(runtime_->sessionId,
                                                QTextDocumentFragment(runtime_->editor->document()));
        }
        runtime_->sessionId = nextSession;
        // 首次在空白页选模型/强度属于这份草稿的会话初始化，保留同一 document、
        // 光标、附件标记和 undo 栈；不能先 clear 再重建一份看似相同的文字。
        if (!adoptingBlankDraft) runtime_->editor->clear();
        if (!adoptingBlankDraft && runtime_->composerDrafts.contains(nextSession)) {
            QTextCursor cursor = runtime_->editor->textCursor();
            cursor.insertFragment(runtime_->composerDrafts.take(nextSession));
            cursor.movePosition(QTextCursor::End);
            runtime_->editor->setTextCursor(cursor);
        }
    }

    refreshTaskEntry();
    profile.mark("leave_page");
    if (retained) {
        static_cast<ConversationState&>(*runtime_) = std::move(*retained);
        runtime_->view->restorePage(runtime_->retainedPage);
        runtime_->retainedPage.reset();
    }

    profile.mark("restore_page");
    if (runtime_->directory.isEmpty())
        reloadFromStore();
    else
        requestHistoryRead(40, {}, {}, [this] {
            refreshConversationFromStore(runtime_->historyRead->session);
            refreshModelConfiguration();
        });
    profile.mark("transcript");
    refreshComposerMediaTray();
    profile.mark("composer_media");
    profile.mark("model_controls");
}

void AgentChatPanel::setDefaultWorkspaceDirectory(const QString& directory) {
    defaultWorkspaceDirectory_ = directory;
    defaultWorkspaceConfigured_ = true;
}

bool AgentChatPanel::chooseDirectoryAndCreateSession() {
    QString initial = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    MaiSession current;
    if (runtime_->controller->agent().getSession(toUtf8(runtime_->sessionId), current)) {
        initial = fromUtf8(current.directory);
    } else if (QFileInfo(defaultWorkspaceDirectory_).isDir()) {
        initial = defaultWorkspaceDirectory_;
    }
    const QString selected = QFileDialog::getExistingDirectory(this, QStringLiteral("选择新对话的工作目录"), initial,
                                                               QFileDialog::ShowDirsOnly);
    if (selected.isEmpty()) return false;
    const QString previous = runtime_->sessionId;
    openNewSessionInDirectory(selected);
    return !runtime_->sessionId.isEmpty() && runtime_->sessionId != previous;
}

void AgentChatPanel::openNewSessionInDirectory(const QString& directory) {
    createSessionInDirectory(directory);
}

void AgentChatPanel::openSessionInDirectory(const QString& directory) {
    const QFileInfo selected(directory);
    if (!selected.isDir()) {
        appendNotice(QStringLiteral("工作目录不存在或不可访问：%1").arg(directory), true);
        return;
    }
    if (runtime_->sessionId.isEmpty()) {
        createSessionInDirectory(directory);
        return;
    }
    if (!runtime_->controller->setSessionDirectory(runtime_->sessionId, directory)) {
        appendNotice(runtime_->controller->lastError(), true);
        return;
    }
    openSession(runtime_->sessionId);
}

void AgentChatPanel::createSessionInDirectory(const QString& directory) {
    const QFileInfo selected(directory);
    if (!selected.isDir()) {
        appendNotice(QStringLiteral("工作目录不存在或不可访问：%1").arg(directory), true);
        return;
    }
    const QString sessionId = runtime_->controller->createSession(selected.canonicalFilePath());
    if (sessionId.isEmpty()) {
        appendNotice(runtime_->controller->lastError(), true);
        return;
    }
    openSessionInternal(sessionId, true);
}

// ── 重画 ────────────────────────────────────────────────────────

void AgentChatPanel::saveConversationPage() {
    flushAnswers();
    // Retaining a page must not retain audible playback. The player keeps its
    // position, and returning to this conversation never starts it implicitly.
    for (auto* player : runtime_->view->viewport()->findChildren<DesktopAudioPlayback*>()) {
        if (player->state() == DesktopAudioPlayback::State::Playing ||
            player->state() == DesktopAudioPlayback::State::Starting)
            player->pause();
    }
    if (!runtime_->sessionId.isEmpty()) {
        // Raw payloads only change while their page is active/reconciled.
        // Sample live typed cards now; do not dereference dormant raw pointers
        // later. Guarded renderer roots are re-sampled separately for images.
        runtime_->retainedSourceBytes = 0;
        for (const QString& answer : runtime_->answers)
            runtime_->retainedSourceBytes += quint64(answer.capacity()) * sizeof(QChar);
        for (const ToolCard* card : runtime_->toolCards) runtime_->retainedSourceBytes += card->retainedSourceBytes();
        for (const SubAgentCard* card : runtime_->subAgentCards)
            runtime_->retainedSourceBytes += card->retainedSourceBytes();
        runtime_->retainedSourceBytes += quint64(runtime_->loadedMessageIds.size() + runtime_->messageShapes.size() +
                                                 runtime_->pendingHistoryIds.size()) *
                                         512;
        auto saved = std::make_shared<ConversationState>(std::move(static_cast<ConversationState&>(*runtime_)));
        saved->retainedPage = runtime_->view->takePage();
        // Returning to a retained page always verifies existence on the worker.
        runtime_->savedConversations.insert(runtime_->sessionId, std::move(saved));
        runtime_->savedConversationLru.removeAll(runtime_->sessionId);
        runtime_->savedConversationLru.append(runtime_->sessionId);
    }
    static_cast<ConversationState&>(*runtime_) = ConversationState();
    runtime_->pendingQuestionId.clear();
    // Ordinary text conversations may retain twenty recent UI pages. Heavy
    // widgets, shaped text, collapsed receipts and media also consume a 256MiB
    // inactive-page estimate budget; neither limit changes stored history.
    // Re-sample saved pages at admission so late thumbnail deliveries count.
    quint64 retainedBytes = 0;
    QHash<QString, quint64> pageBytes;
    for (const QString& id : runtime_->savedConversationLru) {
        const auto page = runtime_->savedConversations.value(id);
        if (!page) continue;
        quint64 bytes = MarkdownView::estimatedRetainedBytes(page->retainedPage);
        bytes += page->retainedSourceBytes;
        pageBytes.insert(id, bytes);
        retainedBytes += bytes;
    }
    // Dropping PageState releases its own retained widgets, never another page's.
    while (!runtime_->savedConversationLru.isEmpty() &&
           (runtime_->savedConversationLru.size() > 19 || retainedBytes > 256ULL * 1024 * 1024)) {
        const QString oldest = runtime_->savedConversationLru.takeFirst();
        retainedBytes -= pageBytes.value(oldest);
        runtime_->savedConversations.remove(oldest);
    }
    if (qEnvironmentVariableIsSet("MAICHAT_SESSION_SWITCH_PROFILE"))
        qInfo("session_cache inactive_pages=%lld estimated_bytes=%llu", qint64(runtime_->savedConversationLru.size()), retainedBytes);
}

void AgentChatPanel::reloadFromStore() {
    // Only a cold or invalidated page is destroyed. Normal session switches use
    // takePage/restorePage and retain the documents, layouts and embedded cards.
    cancelHistoryRead();
    runtime_->flushTimer->stop();
    runtime_->view->clear();
    static_cast<ConversationState&>(*runtime_) = ConversationState();
    runtime_->pendingQuestionId.clear();
    runtime_->editor->setPlaceholderText(QStringLiteral("交给它做点什么…"));
    requestHistoryRead(40, {}, {}, [this] {
        const auto& read = *runtime_->historyRead;
        if (!read.exists) {
            updateWelcomeVisibility();
            notifyHistoryPageReady();
            return;
        }
        runtime_->directory = fromUtf8(read.session.directory);
        const auto& page = read.page;
        runtime_->oldestMessage = page.empty() ? QString() : fromUtf8(page.back().id);
        runtime_->historyBeforeMessage = runtime_->oldestMessage;
        runtime_->hasEarlierHistory = page.size() == 40;
        const std::size_t firstBatch = qMin<std::size_t>(6, page.size());
        for (std::size_t index = firstBatch; index < page.size(); ++index)
            runtime_->pendingHistoryIds.append(fromUtf8(page[index].id));
        bool active = false;
        runtime_->view->beginBatchUpdates();
        for (std::size_t index = firstBatch; index > 0; --index)
            active |= appendStoredMessage(page[index - 1], read.session);
        runtime_->view->endBatchUpdates();
        restoreConversationControls(active);
        refreshModelConfiguration();
        schedulePendingHistory(30);
        notifyHistoryPageReady();
    });
}

void AgentChatPanel::refreshConversationFromStore(const MaiSession& session) {
    ConversationLoadProfile profile("warm");
    // The oldest retained message is a bounded history identity check. Clearing
    // and immediately repopulating a session must not resurrect its old widgets.
    MaiMessage anchor;
    if (runtime_->directory != fromUtf8(session.directory) ||
        (!runtime_->oldestMessage.isEmpty() &&
         !readMessage(runtime_->sessionId, runtime_->oldestMessage, anchor))) {
        reloadFromStore();
        return;
    }
    profile.mark("anchor_check");
    const auto& page = runtime_->historyRead->page;
    profile.mark("store_read");
    if (runtime_->historyBeforeMessage.isEmpty() && !page.empty()) {
        // An initially empty page can gain live widgets before it is retained.
        // Establish its cursor from this authoritative DB page without replacing
        // those widgets or inferring a boundary from delayed display events.
        runtime_->historyBeforeMessage = fromUtf8(page.back().id);
        runtime_->hasEarlierHistory = page.size() == 40;
    }
    if (page.size() == 40 && std::none_of(page.cbegin(), page.cend(), [this](const MaiMessage& message) {
            const QString id = fromUtf8(message.id);
            return runtime_->loadedMessageIds.contains(id) || runtime_->pendingHistoryIds.contains(id);
        })) {
        // More than one complete page arrived while dormant. Start from a
        // contiguous recent page so the older-history cursor cannot skip a gap.
        reloadFromStore();
        return;
    }
    // Hash each authoritative snapshot once for both invalidation and append;
    // do not reuse these values across reads or skip completed-receipt checks.
    QHash<QString, QByteArray> pageFingerprints;
    for (const MaiMessage& message : page) {
        const QString id = fromUtf8(message.id);
        if (runtime_->pendingHistoryIds.contains(id) && !runtime_->loadedMessageIds.contains(id)) continue;
        const QByteArray fingerprint = storedMessageFingerprint(message);
        pageFingerprints.insert(id, fingerprint);
        const auto previous = runtime_->messageShapes.constFind(id);
        if (previous == runtime_->messageShapes.constEnd()) continue;
        const QStringList shape = storedMessageShape(message);
        const bool appendedOnly =
            previous->size() <= shape.size() && std::equal(previous->cbegin(), previous->cend(), shape.cbegin());
        const bool changedUser =
            message.role == MaiRole::User && runtime_->messageFingerprints.value(id) != fingerprint;
        const bool changedCompletedAnswer = message.role == MaiRole::Assistant && message.completed != 0 &&
                                            !runtime_->unfinishedMessages.contains(id) &&
                                            runtime_->messageFingerprints.contains(id) &&
                                            runtime_->messageFingerprints.value(id) != fingerprint;
        // Completed media/PDF controls capture their artifact paths when they
        // are created. A changed completed receipt invalidates those derived
        // controls; ordinary in-progress completion still updates incrementally.
        if (!appendedOnly || changedUser || changedCompletedAnswer) {
            reloadFromStore();
            return;
        }
    }
    profile.mark("snapshot_compare");
    runtime_->pendingQuestionId.clear();
    updateComposerPlaceholder();
    bool activeAssistantHasVisibleActivity = false;
    runtime_->view->beginBatchUpdates();
    QSet<QString> refreshed;
    for (auto it = page.rbegin(); it != page.rend(); ++it) {
        const QString id = fromUtf8(it->id);
        // Returning before the initial fill finishes must not synchronously
        // project the remaining thirty-four messages. Live events may already
        // have exposed an owner; those displayed owners still reconcile now.
        if (runtime_->pendingHistoryIds.contains(id) && !runtime_->loadedMessageIds.contains(id)) continue;
        activeAssistantHasVisibleActivity |=
            appendStoredMessage(*it, session, pageFingerprints.value(fromUtf8(it->id)));
        refreshed.insert(id);
    }
    // Steering can place many user messages after the still-active assistant.
    // Refresh those explicitly retained in-progress owners even outside the
    // newest page; this remains bounded by already displayed activity.
    const QSet<QString> unfinished = runtime_->unfinishedMessages;
    for (const QString& id : unfinished) {
        if (refreshed.contains(id)) continue;
        MaiMessage message;
        if (readMessage(runtime_->sessionId, id, message))
            activeAssistantHasVisibleActivity |= appendStoredMessage(message, session);
    }
    profile.mark("reconcile_messages");
    runtime_->view->endBatchUpdates();
    profile.mark("markdown_layout");
    restoreConversationControls(activeAssistantHasVisibleActivity);
    profile.mark("controls");
    schedulePendingHistory(30);
    notifyHistoryPageReady();
}

void AgentChatPanel::restoreConversationControls(bool activeAssistantHasVisibleActivity, bool scrollToLatest) {
    const bool sessionBusy = runtime_->historyRead->busy;
    setRunning(sessionBusy);
    refreshTurnFailureNotice();
    // Approval state belongs to Core, never to a retained button. A previously
    // approved card may already say Running when this page is saved, so refresh
    // every recorded owner before restoring authoritative pending permissions.
    for (auto it = runtime_->approvalOwners.cbegin(); it != runtime_->approvalOwners.cend(); ++it) {
        ToolCard* card = runtime_->toolCards.value(it.key(), nullptr);
        if (!card) continue;
        MaiMessage message;
        if (readMessage(it->first, it->second, message)) {
            for (const MaiMessagePart& part : message.parts) {
                if (fromUtf8(part.id) != it.key()) continue;
                if (const auto* tool = std::get_if<MaiToolPart>(&part.body)) {
                    card->apply(tool->state, false);
                    card->setDetail(fromUtf8(tool->state == MaiToolState::Error ? tool->error : tool->output));
                    if (ToolGroupCard* group = runtime_->toolCardGroups.value(it.key(), nullptr))
                        group->setSummary(message, runtime_->toolCards);
                }
                break;
            }
        } else {
            card->apply(MaiToolState::Canceled, false);
        }
    }
    // 权限事件只交付一次。切换会话后从审批闸门恢复可操作状态，
    // 不能把存储中的 Pending 片段直接绘成“排队中”。
    for (const MaiPermissionRequest& pending : runtime_->historyRead->permissions) {
        showApproval(fromUtf8(pending.id));
    }
    // Retained pages reuse their question projection until a question event
    // changes it; ordinary token deltas and warm switches do not scan children.
    if (runtime_->questionHistoryDirty) {
        const auto& transcript = runtime_->historyRead->questions;
        runtime_->view->beginBatchUpdates();
        for (const auto& entry : transcript.childMessages)
            for (const auto& part : entry.message.parts)
                appendQuestionPart(fromUtf8(entry.ownerSessionId), fromUtf8(entry.message.id), part);
        runtime_->view->endBatchUpdates();
        runtime_->questionHistoryDirty = false;
    }
    showQuestion(QString());
    const bool recovering = sessionBusy && runtime_->pendingQuestionId.isEmpty() && refreshModelRetryProgress();
    if (!recovering) {
        if (!sessionBusy || activeAssistantHasVisibleActivity || !runtime_->pendingQuestionId.isEmpty())
            clearPendingThinking();
        else
            startPendingThinking();
    }
    // Child progress can advance while this root page is dormant. Reconcile a
    // bounded latest message per child rather than delivering events to hidden
    // controls or rebuilding the complete child history.
    for (const MaiSubAgentInfo& info : runtime_->historyRead->children) {
        const QString childId = fromUtf8(info.sessionId);
        noteOtherSession(childId, QString());
        // A child outside this history page has no displayed spawn receipt.
        // Do not read its report while restoring only the current page's cards.
        SubAgentCard* card = runtime_->subAgentCards.value(childId, nullptr);
        if (!card) continue;
        const auto foundLatest = runtime_->historyRead->childLatest.constFind(childId);
        const std::vector<MaiMessage> latest =
            foundLatest == runtime_->historyRead->childLatest.cend()
                ? std::vector<MaiMessage>{}
                : std::vector<MaiMessage>{foundLatest.value()};
        if (!latest.empty() && latest.front().role == MaiRole::Assistant) {
            for (auto part = latest.front().parts.crbegin(); part != latest.front().parts.crend(); ++part) {
                const auto* text = std::get_if<MaiTextPart>(&part->body);
                if (!text) continue;
                const QString partId = fromUtf8(part->id);
                const QString live = runtime_->controller->livePartText(childId, partId);
                card->replaceLatestText(partId, live.isEmpty() ? fromUtf8(text->text) : live);
                break;
            }
        }
    }
    for (const auto& button : runtime_->videoCirclePublishButtons)
        if (button) button->setVisible(runtime_->videoCircleAvailable);
    for (const auto& button : runtime_->cloudDriveSaveButtons)
        if (button) button->setVisible(runtime_->cloudDriveAvailable);
    updateWelcomeVisibility();
    refreshContextSize();
    if (scrollToLatest) {
        // Explicit opens follow the latest message, while a user scroll made
        // before the deferred layout must take precedence over this follow-up.
        runtime_->view->scrollToBottom();
        const QString selected = runtime_->sessionId;
        const quint64 generation = runtime_->historyGeneration;
        QTimer::singleShot(0, this, [this, selected, generation] {
            if (runtime_->sessionId == selected && runtime_->historyGeneration == generation &&
                runtime_->view->isAtBottom())
                runtime_->view->scrollToBottom();
        });
    }
}

bool AgentChatPanel::appendStoredMessage(const MaiMessage& message, const MaiSession& selectedSession,
                                         const QByteArray& snapshotFingerprint) {
    const QString messageId = fromUtf8(message.id);
    const QByteArray fingerprint =
        snapshotFingerprint.isEmpty() ? storedMessageFingerprint(message) : snapshotFingerprint;
    if (message.completed != 0 && runtime_->messageFingerprints.value(messageId) == fingerprint) return false;
    runtime_->messageFingerprints.insert(messageId, fingerprint);
    runtime_->messageShapes.insert(messageId, storedMessageShape(message));
    runtime_->loadedMessageIds.insert(messageId);
    if (runtime_->oldestMessage.isEmpty() || messageId < runtime_->oldestMessage) runtime_->oldestMessage = messageId;
    if (message.role == MaiRole::Assistant && message.completed == 0)
        runtime_->unfinishedMessages.insert(messageId);
    else
        runtime_->unfinishedMessages.remove(messageId);
    bool activeAssistantHasVisibleActivity = false;

    const auto historical = maiProjectIMHistoryForDisplay(message);
    if (historical.state != MaiIMHistoryDisplayState::NotImported) {
        // Imported model context stays byte-for-byte in Core. Only this passive
        // presentation is decoded; it cannot create live/tool/media deliveries.
        const auto label = [&](const QString& suffix, const QString& value) {
            const QString id = messageId + suffix;
            auto* text = new QLabel(value);
            text->setObjectName(QStringLiteral("agentHistoryMetadata"));
            text->setTextFormat(Qt::PlainText);
            text->setWordWrap(true);
            UiPalette::setStyleSheet(text, QStringLiteral("color:#737373;padding:2px 0;"));
            runtime_->view->addWidget(id, text);
            recordMessageItem(messageId, id);
        };
        if (historical.state == MaiIMHistoryDisplayState::Unavailable) {
            runtime_->view->addItem(messageId, MarkdownView::Style::Document,
                                    QStringLiteral("历史消息暂不可显示"));
            recordMessageItem(messageId, messageId);
        } else {
            const auto& record = historical.record;
            if (!record.text.empty()) {
                runtime_->view->addItem(messageId, MarkdownView::Style::Document, fromUtf8(record.text));
                recordMessageItem(messageId, messageId);
            }
            if (record.quote)
                label(QStringLiteral("-history-quote"), QStringLiteral("引用摘要：%1").arg(fromUtf8(record.quote->digest)));
            for (std::size_t index = 0; index < record.media.size(); ++index) {
                const auto& media = record.media[index];
                const QString name = media.name.empty() ? QStringLiteral("附件") : fromUtf8(media.name);
                label(QStringLiteral("-history-media-%1").arg(index),
                      QStringLiteral("历史附件 · %1（仅保留引用信息）").arg(name));
            }
            if (record.text.empty() && !record.quote && record.media.empty()) {
                runtime_->view->addItem(messageId, MarkdownView::Style::Document, QStringLiteral("历史消息"));
                recordMessageItem(messageId, messageId);
            }
        }
        updateWelcomeVisibility();
        return false;
    }

    if (message.role == MaiRole::User) {
        appendStoredUserMessage(message, selectedSession);
        return false;
    }
    QStringList textFragments;
    for (const MaiMessagePart& part : message.parts) {
        const QString partId = fromUtf8(part.id);
        if (const auto* text = std::get_if<MaiTextPart>(&part.body)) {
            const QString stored = fromUtf8(text->text);
            const QString live =
                message.completed == 0 ? runtime_->controller->livePartText(runtime_->sessionId, partId) : QString();
            const QString content = live.isEmpty() ? stored : live;
            textFragments.push_back(content);
            if (message.completed == 0 && !content.isEmpty()) activeAssistantHasVisibleActivity = true;
            runtime_->answers.insert(partId, content);
            if (!runtime_->view->contains(partId))
                runtime_->view->addItem(partId, MarkdownView::Style::Document, content);
            else
                runtime_->view->updateItem(partId, content);
            recordMessageItem(fromUtf8(message.id), partId);
        } else if (std::get_if<MaiReasoningPart>(&part.body)) {
            // 历史思考正文不进入界面；仍在执行的会话统一显示短状态。
            continue;
        } else if (const auto* image = std::get_if<MaiImagePart>(&part.body)) {
            const bool shown = appendStoredImagePart(fromUtf8(message.id), partId, fromUtf8(image->path),
                                                     fromUtf8(selectedSession.directory));
            if (message.completed == 0 && shown) activeAssistantHasVisibleActivity = true;
        } else if (const auto* tool = std::get_if<MaiToolPart>(&part.body)) {
            if (message.completed == 0 &&
                (tool->state == MaiToolState::Pending || tool->state == MaiToolState::Running))
                activeAssistantHasVisibleActivity = true;
            if (appendQuestionPart(runtime_->sessionId, messageId, part)) continue;
            if (tool->state == MaiToolState::Completed &&
                ((tool->tool == "agent_send_media" &&
                  appendAgentMediaCard(fromUtf8(message.id), partId, fromUtf8(tool->output),
                                       fromUtf8(selectedSession.directory))) ||
                 (tool->tool == "agent_send_file" &&
                  appendAgentFileCard(fromUtf8(message.id), partId, fromUtf8(tool->output),
                                      fromUtf8(selectedSession.directory))))) {
                // A pending generic tool card may have become a media card
                // while this conversation was hidden. Reuse the normal live
                // transition to remove that obsolete generic card.
                if (runtime_->toolCards.contains(partId)) refreshToolCard(messageId, partId);
                continue;
            }
            ToolCard* card = toolCardFor(partId, message);
            card->setCall(fromUtf8(tool->tool), fromUtf8(tool->input));
            card->apply(tool->state, false);
            card->setDetail(tool->state == MaiToolState::Error ? fromUtf8(tool->error) : fromUtf8(tool->output));
            recordSubAgentSpawn(messageId, part);
            if (tool->state == MaiToolState::Completed && tool->tool == "generate_pdf")
                appendPdfPreview(fromUtf8(message.id), partId, fromUtf8(tool->output),
                                 fromUtf8(selectedSession.directory));
        }
    }
    QSet<ToolGroupCard*> groups;
    for (const MaiMessagePart& part : message.parts)
        if (ToolGroupCard* group = runtime_->toolCardGroups.value(fromUtf8(part.id), nullptr)) groups.insert(group);
    for (ToolGroupCard* group : groups) group->setSummary(message, runtime_->toolCards);
    if (message.completed != 0)
        appendTextMediaCards(fromUtf8(message.id), textFragments.join(QLatin1Char('\n')),
                             fromUtf8(selectedSession.directory));
    appendQuoteAction(fromUtf8(message.id));
    return activeAssistantHasVisibleActivity;
}

void AgentChatPanel::loadEarlierMessages() {
    if (qEnvironmentVariableIsSet("MAICHAT_SESSION_SWITCH_PROFILE"))
        qInfo("creator_history_load_earlier read_active=%d pending=%lld has_more=%d",
            runtime_->historyReadInFlight ? 1 : 0, qint64(runtime_->pendingHistoryIds.size()),
            runtime_->hasEarlierHistory ? 1 : 0);
    if (runtime_->sessionId.isEmpty() || runtime_->historyBeforeMessage.isEmpty() ||
        runtime_->earlierPageRequestPending)
        return;
    // The fetched page's cursor already precedes its pending owners. Exhaust
    // those identities before requesting another page, otherwise owners are skipped.
    if (runtime_->pendingHistoryIds.isEmpty()) {
        if (!runtime_->hasEarlierHistory) return;
        runtime_->earlierPageRequestPending = true;
        const quint64 requestEpoch = ++runtime_->earlierPageRequestEpoch;
        startEarlierPageRead(runtime_->sessionId, runtime_->historyGeneration, requestEpoch,
                             runtime_->historyBeforeMessage);
        return;
    }
    projectPendingHistory();
}

void AgentChatPanel::startEarlierPageRead(const QString& sessionId, quint64 pageGeneration,
                                          quint64 requestEpoch, const QString& before) {
    if (runtime_->sessionId != sessionId || runtime_->historyGeneration != pageGeneration) return;
    if (runtime_->earlierPageRequestEpoch != requestEpoch || !runtime_->earlierPageRequestPending) {
        // A popped dispatcher may have been canceled before its queued turn.
        // Release the next control read rather than stranding the serial queue.
        resumeHistoryWork();
        return;
    }
    if (runtime_->historyReadInFlight) {
        // The shared trigger already accepted this user's older-page intent.
        // Serialize behind metadata/control work without losing or duplicating
        // that request. A reset/downward cancellation revokes this epoch.
        runtime_->queuedHistoryReads.append(
            [this, sessionId, pageGeneration, requestEpoch, before] {
                startEarlierPageRead(sessionId, pageGeneration, requestEpoch, before);
            });
        return;
    }
    requestHistoryRead(40, before, {}, [this, requestEpoch] {
        if (runtime_->earlierPageRequestEpoch != requestEpoch ||
            !runtime_->earlierPageRequestPending)
            return;
        runtime_->earlierPageRequestPending = false;
        const auto& page = runtime_->historyRead->page;
        if (!page.empty()) {
            runtime_->historyBeforeMessage = fromUtf8(page.back().id);
            if (runtime_->oldestMessage.isEmpty() ||
                runtime_->historyBeforeMessage < runtime_->oldestMessage)
                runtime_->oldestMessage = runtime_->historyBeforeMessage;
        }
        runtime_->hasEarlierHistory = page.size() == 40;
        for (const auto& message : page) runtime_->pendingHistoryIds.append(fromUtf8(message.id));
        if (page.empty()) {
            restoreConversationControls(runtime_->running && runtime_->pendingThinking == nullptr &&
                                            runtime_->pendingQuestionId.isEmpty(),
                                        false);
            notifyHistoryPageReady();
        } else {
            schedulePendingHistory();
        }
    });
}

bool AgentChatPanel::eventFilter(QObject* watched, QEvent* event) {
    // Every user wheel can supersede a deferred anchor. The shared trigger
    // alone classifies paging intent; modified code scrolling passes through.
    if (runtime_->view && watched == runtime_->view->viewport() && event->type() == QEvent::Wheel)
        ++runtime_->historyScrollRevision;
    return QWidget::eventFilter(watched, event);
}

void AgentChatPanel::notifyHistoryPageReady() {
    if (!runtime_->pendingHistoryIds.isEmpty()) return;
    const QString sessionId = runtime_->sessionId;
    const quint64 generation = runtime_->historyGeneration;
    // Open/reload callers may still be updating composer metadata above us.
    // Deliver only after that stack unwinds so direct slots can safely replace
    // the page or delete the panel without leaving a caller using its old state.
    QTimer::singleShot(0, this, [this, sessionId, generation] {
        if (runtime_->sessionId != sessionId || runtime_->historyGeneration != generation ||
            !runtime_->pendingHistoryIds.isEmpty())
            return;
        if (qEnvironmentVariableIsSet("MAICHAT_SESSION_SWITCH_PROFILE"))
            qInfo("creator_history_ready read_active=%d queued_reads=%lld has_more=%d",
                runtime_->historyReadInFlight ? 1 : 0, qint64(runtime_->queuedHistoryReads.size()),
                runtime_->hasEarlierHistory ? 1 : 0);
        emit historyPageReady(sessionId);
    });
}

void AgentChatPanel::schedulePendingHistory(int delayMs) {
    if (runtime_->pendingHistoryIds.isEmpty() ||
        runtime_->historyFillScheduledGeneration == runtime_->historyGeneration)
        return;
    const QString sessionId = runtime_->sessionId;
    const quint64 generation = runtime_->historyGeneration;
    runtime_->historyFillScheduledGeneration = generation;
    QTimer::singleShot(delayMs, this, [this, sessionId, generation] {
        if (runtime_->sessionId != sessionId || runtime_->historyGeneration != generation) return;
        runtime_->historyFillScheduledGeneration = 0;
        projectPendingHistory();
    });
}

void AgentChatPanel::projectPendingHistory() {
    if (runtime_->pendingHistoryIds.isEmpty()) return;
    if (runtime_->historyReadInFlight || runtime_->view->verticalScrollBar()->isSliderDown()) {
        if (qEnvironmentVariableIsSet("MAICHAT_SESSION_SWITCH_PROFILE"))
            qInfo("creator_history_fill_deferred read_active=%d thumb_held=%d pending=%lld",
                runtime_->historyReadInFlight ? 1 : 0,
                runtime_->view->verticalScrollBar()->isSliderDown() ? 1 : 0,
                qint64(runtime_->pendingHistoryIds.size()));
        return;
    }
    requestHistoryRead(0, {}, runtime_->pendingHistoryIds.mid(0, 6),
                       [this] { applyPendingHistory(); });
}

void AgentChatPanel::applyPendingHistory() {
    if (runtime_->pendingHistoryIds.isEmpty()) return;
    ConversationLoadProfile profile("fill");
    flushAnswers();
    const QString sessionId = runtime_->sessionId;
    const quint64 generation = runtime_->historyGeneration;
    MaiSession session;
    if (!readSession(sessionId, session)) {
        runtime_->pendingHistoryIds.clear();
        runtime_->hasEarlierHistory = false;
        return;
    }
    if (runtime_->directory != fromUtf8(session.directory)) {
        // Remote workspace changes use the Controller without reopening this
        // panel. Re-enter the normal same-session path to refresh metadata and
        // invalidate relative-path controls, while keeping the composer draft.
        openSession(sessionId);
        return;
    }
    profile.mark("metadata");

    auto* bar = runtime_->view->verticalScrollBar();
    const bool followsBottom = runtime_->view->isAtBottom();
    QString anchor;
    qreal anchorTop = 0;
    qreal offset = 0;
    for (auto message = runtime_->messageItems.cbegin(); message != runtime_->messageItems.cend(); ++message)
        for (const QString& id : message.value()) {
            if (!runtime_->view->contains(id)) continue;
            const QRectF frame = runtime_->view->itemRect(id);
            if (frame.bottom() > bar->value() && (anchor.isEmpty() || frame.top() < anchorTop)) {
                anchor = id;
                anchorTop = frame.top();
                offset = frame.top() - bar->value();
            }
        }

    // An old historical question can remove the current thinking row while it
    // is projected. Reconcile it from the same live busy/question state after
    // the batch; do not infer a new waiting period merely from older messages.
    bool activeAssistantHasVisibleActivity =
        runtime_->running && runtime_->pendingThinking == nullptr && runtime_->pendingQuestionId.isEmpty();
    QElapsedTimer timer;
    timer.start();
    int ownersRead = 0;
    int consumed = 0;
    runtime_->view->beginBatchUpdates();
    for (int count = 0; count < 6 && !runtime_->pendingHistoryIds.isEmpty(); ++count) {
        const QString id = runtime_->pendingHistoryIds.takeFirst();
        ++consumed;
        MaiMessage message;
        // No captured payload survives a turn/tool update, an edit or a cache
        // round trip. Missing messages cannot be resurrected by a queued batch.
        if (readMessage(sessionId, id, message)) {
            ++ownersRead;
            activeAssistantHasVisibleActivity |= appendStoredMessage(message, session);
        }
        // Parsing one complete owner is atomic. Layout at endBatchUpdates may
        // exceed this budget for a single huge table; it is not a frame deadline.
        if (timer.nsecsElapsed() >= 8 * 1000 * 1000) break;
    }
    profile.mark("authority_projection");
    runtime_->view->endBatchUpdates();
    profile.mark("layout");
    restoreConversationControls(activeAssistantHasVisibleActivity, false);
    profile.mark("controls");

    // Keep the actual visible item's offset rather than a raw scroll value.
    // Deferred widget geometry must not move another page or a cleared history.
    const auto restore = [this, sessionId, generation, followsBottom, anchor, offset] {
        if (runtime_->sessionId != sessionId || runtime_->historyGeneration != generation) return;
        if (followsBottom)
            runtime_->view->scrollToBottom();
        else if (!anchor.isEmpty() && runtime_->view->contains(anchor))
            runtime_->view->verticalScrollBar()->setValue(qRound(runtime_->view->itemRect(anchor).top() - offset));
    };
    restore();
    const int expectedPosition = bar->value();
    const int expectedMaximum = bar->maximum();
    QTimer::singleShot(0, this,
                       [this, sessionId, generation, followsBottom, expectedPosition, expectedMaximum, restore] {
                           if (runtime_->sessionId != sessionId || runtime_->historyGeneration != generation) return;
                           const auto* currentBar = runtime_->view->verticalScrollBar();
                           // Queued geometry may clamp a position or advance an existing bottom
                           // follower. A different reading position belongs to newer user input
                           // and must not be replaced by this older batch's anchor.
                           const bool clampedByGeometry = currentBar->maximum() != expectedMaximum &&
                                                          expectedPosition > currentBar->maximum() &&
                                                          currentBar->value() == currentBar->maximum();
                           if (currentBar->value() == expectedPosition || clampedByGeometry ||
                               (followsBottom && runtime_->view->isAtBottom()))
                               restore();
                       });
    schedulePendingHistory();
    profile.mark("viewport");
    if (qEnvironmentVariableIsSet("MAICHAT_SESSION_SWITCH_PROFILE"))
        qInfo("session_fill rendered=%lld pending=%lld consumed=%d owners_read=%d",
              qint64(runtime_->loadedMessageIds.size()), qint64(runtime_->pendingHistoryIds.size()), consumed,
              ownersRead);
    notifyHistoryPageReady();
}

void AgentChatPanel::appendStoredUserMessage(const MaiMessage& message, const MaiSession& session) {
    if (message.role != MaiRole::User) return;
    const QString messageId = fromUtf8(message.id);
    if (runtime_->renderedUserMessages.contains(messageId)) return;
    runtime_->messageFingerprints.insert(messageId, storedMessageFingerprint(message));
    runtime_->messageShapes.insert(messageId, storedMessageShape(message));
    runtime_->renderedUserMessages.insert(messageId);
    runtime_->loadedMessageIds.insert(messageId);
    if (runtime_->oldestMessage.isEmpty() || messageId < runtime_->oldestMessage) runtime_->oldestMessage = messageId;
    runtime_->userTextCharacters.insert(messageId, fromUtf8(message.text()).size());
    QStringList images;
    QStringList videos;
    for (const MaiMessagePart& part : message.parts) {
        if (const auto* image = std::get_if<MaiImagePart>(&part.body)) {
            const QString stored = fromUtf8(image->path);
            images.push_back(QFileInfo(stored).isAbsolute() ? stored
                                                            : QDir(fromUtf8(session.directory)).filePath(stored));
        } else if (const auto* video = std::get_if<MaiVideoPart>(&part.body)) {
            const QString stored = fromUtf8(video->path);
            videos.push_back(QFileInfo(stored).isAbsolute() ? stored
                                                            : QDir(fromUtf8(session.directory)).filePath(stored));
        }
    }
    const QString sourceText = fromUtf8(message.text());
    QString userText = sourceText;
    for (const MaiMessagePart& part : message.parts)
        if (const auto* quote = std::get_if<MaiQuotePart>(&part.body))
            userText = QStringLiteral("> ↩ %1\n\n%2").arg(fromUtf8(quote->preview).simplified(), userText);
    if (!images.isEmpty() && userText.trimmed() == QStringLiteral("请查看这些图片。")) userText.clear();
    if (!userText.isEmpty()) {
        runtime_->view->addItem(messageId, MarkdownView::Style::Bubble, userText);
        recordMessageItem(messageId, messageId);
    }
    appendUserImages(messageId, images);
    appendUserVideos(messageId, videos);
    appendTextMediaCards(messageId, sourceText, fromUtf8(session.directory));
    appendQuoteAction(messageId);
    // A queued user message is an atomic timeline anchor, including its media
    // and quote footer. Later question parts must retain their actual position.
    if (!message.parts.empty()) {
        QStringList anchors = runtime_->messageItems.value(messageId);
        const QString footer = messageId + QStringLiteral("-quote-action");
        if (runtime_->view->contains(footer)) anchors.append(footer);
        runtime_->questionTimeline[fromUtf8(message.parts.back().id)] = anchors;
        positionQuestionTranscript();
    }
    updateWelcomeVisibility();
}

// 流式期间往某条回答后面追加。第一段到的时候先把条目建出来，
// 用户立刻看得见有东西在长；后面的靠定时器攒着批量刷。
void AgentChatPanel::appendAnswerDelta(const QString& messageId, const QString& partId, const QString& delta) {
    runtime_->unfinishedMessages.insert(messageId);
    QString& source = runtime_->answers[partId];
    const bool isNew = source.isEmpty() && !runtime_->view->contains(partId);
    source += delta;
    if (isNew) {
        runtime_->view->addItem(partId, MarkdownView::Style::Document, source);
        recordMessageItem(messageId, partId);
        updateWelcomeVisibility();
        scrollToBottom();
        return;
    }
    runtime_->dirtyAnswers.insert(partId);
    if (!runtime_->flushTimer->isActive()) runtime_->flushTimer->start();
}

void AgentChatPanel::flushAnswers() {
    runtime_->flushTimer->stop();
    if (runtime_->dirtyAnswers.isEmpty()) return;
    const bool wasAtBottom = runtime_->view->isAtBottom();
    for (const QString& partId : runtime_->dirtyAnswers) {
        runtime_->view->updateItem(partId, runtime_->answers.value(partId));
    }
    runtime_->dirtyAnswers.clear();
    // 正在看历史的时候不要把人拽回底部。
    if (wasAtBottom) runtime_->view->scrollToBottom();
}

void AgentChatPanel::appendUserBubble(const QString& text, const QString& quotedPreview) {
    // 只有用户这一侧保留气泡。人发的消息短，气泡合适；
    // 而且右侧那块底色让"谁说的"一眼可辨，不用头像也不用名字。
    //
    // 宽度不用自己量了：视图先按上限排一遍、再按**量出来的**自然宽度收窄。
    // 原来是拿 QFontMetrics 估的，估窄了最后一个字会被挤到下一行
    // （"你好"两个字排成两行就是这么来的）。
    const QString displayed =
        quotedPreview.isEmpty() ? text : QStringLiteral("> ↩ %1\n\n%2").arg(quotedPreview.simplified(), text);
    runtime_->view->addItem(QStringLiteral("local-%1").arg(++runtime_->noticeSerial), MarkdownView::Style::Bubble,
                            displayed);
    updateWelcomeVisibility();
    scrollToBottom();
}

void AgentChatPanel::appendQuoteAction(const QString& messageId) {
    if (messageId.isEmpty() || runtime_->projectedQuestionMessages.contains(messageId)) return;
    const auto items = runtime_->messageItems.value(messageId);
    QString anchor;
    for (auto it = items.crbegin(); it != items.crend(); ++it)
        if (runtime_->view->contains(*it)) {
            anchor = *it;
            break;
        }
    // 还没有可见正文/工具的 assistant 不显示空引用占位。
    if (anchor.isEmpty()) return;
    const QString id = messageId + QStringLiteral("-quote-action");
    if (runtime_->view->contains(id)) {
        runtime_->view->moveItemAfter(id, anchor);
        return;
    }
    auto* button = new QPushButton(QStringLiteral("↩  引用"));
    button->setObjectName(QStringLiteral("agentQuoteAction"));
    button->setProperty("messageId", messageId);
    button->setAccessibleName(QStringLiteral("引用这条消息"));
    button->setCursor(Qt::PointingHandCursor);
    button->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    UiZoom::setStyle(button, QStringLiteral("QPushButton{background:transparent;border:none;color:#737373;"
                                            "font-size: @metadata;padding:2px 0;text-align:left;}"
                                            "QPushButton:hover{color:#171717;}"));
    connect(button, &QPushButton::clicked, this, [this, messageId] { beginQuote(messageId); });
    runtime_->view->addWidget(id, button);
    runtime_->view->moveItemAfter(id, anchor);
}

void AgentChatPanel::recordMessageItem(const QString& messageId, const QString& itemId) {
    if (messageId.isEmpty() || !runtime_->view->contains(itemId)) return;
    runtime_->loadedMessageIds.insert(messageId);
    auto& items = runtime_->messageItems[messageId];
    if (!items.contains(itemId)) {
        QString anchor;
        for (auto it = items.crbegin(); it != items.crend(); ++it)
            if (runtime_->view->contains(*it)) {
                anchor = *it;
                break;
            }
        if (anchor.isEmpty()) {
            // 消息 ID 按核心存储的时间序排序。所属消息尚无可见条目时，
            // 以前一条已显示消息的末尾为锚，避免迟到首片段落到新用户消息之后。
            auto previous = runtime_->messageItems.lowerBound(messageId);
            while (previous != runtime_->messageItems.begin() && anchor.isEmpty()) {
                --previous;
                const QString footer = previous.key() + QStringLiteral("-quote-action");
                if (runtime_->view->contains(footer))
                    anchor = footer;
                else
                    for (auto it = previous.value().crbegin(); it != previous.value().crend(); ++it)
                        if (runtime_->view->contains(*it)) {
                            anchor = *it;
                            break;
                        }
            }
        }
        if (!anchor.isEmpty())
            runtime_->view->moveItemAfter(itemId, anchor);
        else {
            auto successor = runtime_->messageItems.upperBound(messageId);
            QString next;
            while (successor != runtime_->messageItems.end() && next.isEmpty()) {
                for (const QString& id : successor.value())
                    if (runtime_->view->contains(id)) {
                        next = id;
                        break;
                    }
                ++successor;
            }
            if (next.isEmpty() && !runtime_->pendingThinkingItemId.isEmpty()) next = runtime_->pendingThinkingItemId;
            if (!next.isEmpty()) runtime_->view->moveItemBefore(itemId, next);
        }
        items.append(itemId);
    }
    const QString footer = messageId + QStringLiteral("-quote-action");
    if (runtime_->view->contains(footer)) appendQuoteAction(messageId);
    // Core part IDs are time-ordered. Track the actual displayed part anchors,
    // so a later root part cannot be inserted before an earlier child question
    // merely because the root message itself began first.
    QString timelineId;
    if (itemId.startsWith(QStringLiteral("tool-group-prt_")))
        timelineId = itemId.mid(11);
    else if (itemId.startsWith(QStringLiteral("prt_")) && !itemId.endsWith(QStringLiteral("-question")) &&
             !itemId.endsWith(QStringLiteral("-answer")))
        timelineId = itemId;
    if (!timelineId.isEmpty()) runtime_->questionTimeline[timelineId] = QStringList{itemId};
    positionQuestionTranscript();
}

void AgentChatPanel::positionQuestionTranscript() {
    if (runtime_->questionTimelineParts.isEmpty()) return;
    for (auto it = runtime_->questionTimeline.cbegin(); it != runtime_->questionTimeline.cend(); ++it) {
        if (!runtime_->questionTimelineParts.contains(it.key()) || it.value().isEmpty()) continue;
        QString anchor;
        auto previous = it;
        while (previous != runtime_->questionTimeline.cbegin() && anchor.isEmpty()) {
            --previous;
            for (auto item = previous.value().crbegin(); item != previous.value().crend(); ++item)
                if (runtime_->view->contains(*item)) {
                    anchor = *item;
                    break;
                }
        }
        if (!anchor.isEmpty())
            runtime_->view->moveItemAfter(it.value().front(), anchor);
        else {
            auto next = it;
            ++next;
            for (; next != runtime_->questionTimeline.cend(); ++next) {
                if (!next.value().isEmpty() && runtime_->view->contains(next.value().front())) {
                    runtime_->view->moveItemBefore(it.value().front(), next.value().front());
                    break;
                }
            }
        }
        for (int index = 1; index < it.value().size(); ++index)
            runtime_->view->moveItemAfter(it.value()[index], it.value()[index - 1]);
        const QString owner = runtime_->questionMessageIds.value(it.key());
        if (runtime_->view->contains(owner + QStringLiteral("-quote-action"))) appendQuoteAction(owner);
    }
}

void AgentChatPanel::beginQuote(const QString& messageId) {
    if (!runtime_->historyRead) {
        requestHistoryRead(0, {}, {messageId}, [this, messageId] { beginQuote(messageId); });
        return;
    }
    MaiMessage message;
    if (!readMessage(runtime_->sessionId, messageId, message)) return;
    // History is passive source data, not a fresh user/assistant message. Do not
    // let an old cached action insert its internal model envelope into composer.
    if (maiProjectIMHistoryForDisplay(message).state != MaiIMHistoryDisplayState::NotImported) return;
    {
        QStringList media;
        for (const MaiMessagePart& part : message.parts) {
            if (std::get_if<MaiImagePart>(&part.body))
                media << QStringLiteral("图片");
            else if (std::get_if<MaiVideoPart>(&part.body))
                media << QStringLiteral("视频");
            else if (const auto* tool = std::get_if<MaiToolPart>(&part.body)) {
                if (tool->tool != "agent_send_media" || tool->state != MaiToolState::Completed) continue;
                const QJsonObject artifact = QJsonDocument::fromJson(fromUtf8(tool->output).toUtf8()).object();
                const QString type = artifact.value(QStringLiteral("type")).toString();
                if (type == QStringLiteral("video"))
                    media << QStringLiteral("视频");
                else if (type == QStringLiteral("image"))
                    media << QStringLiteral("图片");
                else if (type == QStringLiteral("audio"))
                    media << QStringLiteral("音频");
            }
        }
        const QString text = fromUtf8(message.text()).simplified();
        runtime_->quotedMessageId = messageId;
        runtime_->quotedPreview =
            (media.isEmpty() ? QString() : QStringLiteral("[%1] ").arg(media.join(QStringLiteral("、")))) +
            (text.isEmpty() ? QStringLiteral("消息") : text.left(80));
        runtime_->quoteLabel->setText(
            QStringLiteral("↩  %1\n%2")
                .arg(message.role == MaiRole::User ? QStringLiteral("引用你的消息") : QStringLiteral("引用 AI 消息"),
                     runtime_->quotedPreview));
        runtime_->quoteStrip->show();
        runtime_->editor->setFocus();
        return;
    }
}

void AgentChatPanel::clearQuote() {
    runtime_->quotedMessageId.clear();
    runtime_->quotedPreview.clear();
    runtime_->quoteStrip->hide();
}

void AgentChatPanel::appendNotice(const QString& text, bool isError) {
    runtime_->view->addItem(QStringLiteral("notice-%1").arg(++runtime_->noticeSerial),
                            isError ? MarkdownView::Style::Error : MarkdownView::Style::Notice, text);
    updateWelcomeVisibility();
    scrollToBottom();
}

void AgentChatPanel::refreshTurnFailureNotice(const QString* liveError) {
    if (!runtime_->historyRead) {
        const std::optional<QString> error =
            liveError ? std::optional<QString>(*liveError) : std::nullopt;
        requestHistoryRead(0, {}, {},
                           [this, error] { refreshTurnFailureNotice(error ? &*error : nullptr); });
        return;
    }
    const QString id = QStringLiteral("session-turn-failure");
    QString text;
    QString turn;
    if (liveError) {
        // SessionError precedes finishOutcome. The live event is authoritative
        // even while Core is finishing; an older/Running outcome cannot replace it.
        text = liveError->isEmpty() ? QStringLiteral("请求失败") : *liveError;
        turn = fromUtf8(runtime_->controller->agent().activeTurnId(toUtf8(runtime_->sessionId)));
        if (turn.isEmpty()) {
            const auto& outcome = runtime_->historyRead->outcome;
            if (outcome) turn = fromUtf8(outcome->turnId);
        }
    } else if (!runtime_->controller->agent().isBusy(toUtf8(runtime_->sessionId))) {
        const auto& outcome = runtime_->historyRead->outcome;
        if (outcome && outcome->status == MaiTurnStatus::Failed && outcome->error) {
            turn = fromUtf8(outcome->turnId);
            text = fromUtf8(outcome->error.message());
            if (text.isEmpty()) text = QStringLiteral("请求失败");
        }
    }
    if (!turn.isEmpty() && runtime_->dismissedFailureTurns.value(runtime_->sessionId) == turn)
        text.clear();
    runtime_->visibleFailureTurn = text.isEmpty() ? QString() : turn;
    // A new active/queued turn, success, interruption or unknown old history
    // must not resurrect a previous failure. Stable IDs also deduplicate replay.
    if (text.isEmpty()) runtime_->view->removeItem(id);
    else runtime_->view->addItem(id, MarkdownView::Style::Error, text);
    updateWelcomeVisibility();
    if (liveError) scrollToBottom();
}

void AgentChatPanel::dismissTurnFailureForInput() {
    const QString id = QStringLiteral("session-turn-failure");
    if (!runtime_->view || runtime_->editor->document()->isEmpty() || !runtime_->view->contains(id)) return;
    if (!runtime_->visibleFailureTurn.isEmpty())
        runtime_->dismissedFailureTurns.insert(runtime_->sessionId, runtime_->visibleFailureTurn);
    runtime_->visibleFailureTurn.clear();
    runtime_->view->removeItem(id);
    updateWelcomeVisibility();
}

void AgentChatPanel::startPendingThinking() {
    if (runtime_->pendingThinking != nullptr) return;
    runtime_->pendingThinkingItemId = QStringLiteral("pending-thinking-%1").arg(++runtime_->noticeSerial);
    runtime_->pendingThinking = new ThinkingLine;
    runtime_->view->addWidget(runtime_->pendingThinkingItemId, runtime_->pendingThinking);
    updateWelcomeVisibility();
}

void AgentChatPanel::clearPendingThinking() {
    if (runtime_->pendingThinking == nullptr) return;
    runtime_->pendingThinking->hide();
    runtime_->view->removeItem(runtime_->pendingThinkingItemId);
    runtime_->pendingThinking = nullptr;
    runtime_->pendingThinkingItemId.clear();
}

bool AgentChatPanel::refreshModelRetryProgress() {
    const auto progress = runtime_->controller->modelRetryProgress(runtime_->sessionId);
    if (!progress) return false;
    // Core owns recovery and its budget. This changes one existing activity row;
    // it never resubmits a prompt, executes a tool or starts another wait loop.
    setRunning(true);
    startPendingThinking();
    const auto& status = progress->status;
    runtime_->pendingThinking->setCaption(status.waitingForConnection
        ? QStringLiteral("正在等待网络连接，恢复后自动继续")
        : QStringLiteral("正在重新连接 %1/%2，稍后自动继续").arg(status.attempt).arg(status.limit));
    return true;
}

AgentChatPanel::ToolGroupCard* AgentChatPanel::toolGroupFor(const QString& partId, const MaiMessage& message) {
    if (ToolGroupCard* group = runtime_->toolCardGroups.value(partId, nullptr)) return group;
    QString groupId = partId;
    // 首个工具 part.id 是稳定的组身份。正文与有独立可见产物的工具断组，
    // 隐藏 reasoning 不断组；流式更新和重新加载历史使用同一个判定。
    // 消息由外层已有查询借入，避免历史重放时每张工具卡再次加载整个会话。
    QString firstTool;
    for (const MaiMessagePart& part : message.parts) {
        if (std::holds_alternative<MaiReasoningPart>(part.body)) continue;
        const auto* tool = std::get_if<MaiToolPart>(&part.body);
        if (!tool) {
            firstTool.clear();
            continue;
        }
        // 这些工具在正文流中插入问答或独立产物，后续工具不能跨过它合组。
        const bool separateArtifact =
            tool->tool == "agent_send_media" || tool->tool == "agent_send_file" ||
            tool->tool == "generate_pdf" || tool->tool == "question" ||
            tool->tool == "spawn_agent";
        if (separateArtifact || firstTool.isEmpty()) firstTool = fromUtf8(part.id);
        if (fromUtf8(part.id) == partId) {
            groupId = firstTool;
            break;
        }
        if (separateArtifact) firstTool.clear();
    }
    auto found = runtime_->toolGroups.constFind(groupId);
    if (found != runtime_->toolGroups.constEnd()) return found.value();
    auto* group = new ToolGroupCard(groupId);
    runtime_->view->addWidget(QStringLiteral("tool-group-") + groupId, group);
    recordMessageItem(fromUtf8(message.id), QStringLiteral("tool-group-") + groupId);
    runtime_->toolGroups.insert(groupId, group);
    return group;
}

AgentChatPanel::ToolCard* AgentChatPanel::toolCardFor(const QString& partId, const MaiMessage& message) {
    auto found = runtime_->toolCards.constFind(partId);
    if (found != runtime_->toolCards.constEnd()) return found.value();

    ToolGroupCard* group = toolGroupFor(partId, message);
    auto* card = new ToolCard(group);
    card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    group->addCard(card);
    runtime_->toolCards.insert(partId, card);
    runtime_->toolCardGroups.insert(partId, group);

    connect(card->allowButton(), &QPushButton::clicked, this, [this, partId] { replyForPart(partId, false, true); });
    connect(card->alwaysButton(), &QPushButton::clicked, this, [this, partId] { replyForPart(partId, true, true); });
    connect(card->denyButton(), &QPushButton::clicked, this, [this, partId] { replyForPart(partId, false, false); });
    return card;
}

void AgentChatPanel::replyForPart(const QString& partId, bool forSession, bool approve) {
    for (const MaiPermissionRequest& pending : runtime_->controller->agent().listPendingPermissions()) {
        if (fromUtf8(pending.partId) != partId) continue;
        const QString permissionId = fromUtf8(pending.id);
        if (approve) {
            runtime_->controller->approvePermission(permissionId, forSession);
        } else {
            runtime_->controller->denyPermission(permissionId);
        }
        if (ToolCard* card = runtime_->toolCards.value(partId, nullptr)) {
            card->apply(MaiToolState::Running, false);
        }
        return;
    }
}

void AgentChatPanel::refreshToolCard(const QString& messageId, const QString& partId) {
    if (!runtime_->historyRead) {
        requestHistoryRead(0, {}, {messageId},
                           [this, messageId, partId] { refreshToolCard(messageId, partId); });
        return;
    }
    MaiMessage message;
    if (!readMessage(runtime_->sessionId, messageId, message)) return;
    {
        for (const MaiMessagePart& part : message.parts) {
            if (fromUtf8(part.id) != partId) continue;
            if (const auto* image = std::get_if<MaiImagePart>(&part.body)) {
                // Screen/tool observations are durable typed images, not tool JSON.
                // Forwarding does not consume them; render the same part locally too.
                if (message.role != MaiRole::Assistant || message.contextImportOrigin) return;
                MaiSession session;
                if (readSession(runtime_->sessionId, session)) {
                    appendStoredImagePart(messageId, partId, fromUtf8(image->path), fromUtf8(session.directory));
                    scrollToBottom();
                }
                return;
            }
            const auto* tool = std::get_if<MaiToolPart>(&part.body);
            if (tool == nullptr) return;
            if (appendQuestionPart(runtime_->sessionId, messageId, part)) {
                scrollToBottom();
                return;
            }

            if ((tool->tool == "agent_send_media" || tool->tool == "agent_send_file") &&
                tool->state == MaiToolState::Completed) {
                MaiSession session;
                if (readSession(runtime_->sessionId, session) &&
                    (tool->tool == "agent_send_file"
                         ? appendAgentFileCard(messageId, partId, fromUtf8(tool->output),
                                               fromUtf8(session.directory))
                         : appendAgentMediaCard(messageId, partId, fromUtf8(tool->output),
                                                fromUtf8(session.directory)))) {
                    ToolCard* existing = runtime_->toolCards.take(partId);
                    ToolGroupCard* group = runtime_->toolCardGroups.take(partId);
                    if (existing && group) group->removeCard(existing);
                    if (group && group->cardCount() == 0) {
                        runtime_->toolGroups.remove(group->id());
                        runtime_->view->removeItem(QStringLiteral("tool-group-") + group->id());
                    } else if (group) {
                        group->setSummary(message, runtime_->toolCards);
                    }
                    scrollToBottom();
                    return;
                }
            }

            ToolCard* card = toolCardFor(partId, message);
            card->setCall(fromUtf8(tool->tool), fromUtf8(tool->input));
            // 还在等人点头的话，卡片保持授权态——那个状态由 permissionAsked 打开，
            // 这里不要把它关掉。
            const bool waiting = card->isWaitingForUser();
            card->apply(tool->state, waiting && tool->state == MaiToolState::Pending);
            if (tool->state == MaiToolState::Completed && !tool->output.empty()) {
                card->setDetail(fromUtf8(tool->output));
                if (tool->tool == "generate_pdf") {
                    MaiSession session;
                    if (readSession(runtime_->sessionId, session))
                        appendPdfPreview(messageId, partId, fromUtf8(tool->output), fromUtf8(session.directory));
                }
            } else if (tool->state == MaiToolState::Error || tool->state == MaiToolState::Canceled) {
                card->setDetail(fromUtf8(tool->error));
            }
            runtime_->toolCardGroups.value(partId)->setSummary(message, runtime_->toolCards);
            recordSubAgentSpawn(messageId, part);
            scrollToBottom();
            return;
        }
        return;
    }
}

bool AgentChatPanel::appendAgentFileCard(const QString& messageId, const QString& partId, const QString& output,
                                         const QString& workspace) {
    const QString id = partId + QStringLiteral("-agent-file");
    if (runtime_->view->contains(id)) return true;
    const auto artifact = QJsonDocument::fromJson(output.toUtf8()).object();
    const QString relative = artifact.value(QStringLiteral("path")).toString();
    const QString name = artifact.value(QStringLiteral("name")).toString();
    const QString mime = artifact.value(QStringLiteral("mime_type")).toString();
    const qint64 bytes = artifact.value(QStringLiteral("bytes")).toInteger(-1);
    if (artifact.value(QStringLiteral("delivery")).toString() != QStringLiteral("current_ai_session") ||
        artifact.value(QStringLiteral("type")).toString() != QStringLiteral("file") || relative.isEmpty() ||
        QFileInfo(relative).isAbsolute() || name.isEmpty() || mime.isEmpty() || bytes <= 0 ||
        bytes > 512LL * 1024 * 1024)
        return false;

    // 原生按钮不把自有布局计入 sizeHint；显式沿布局测量，兼顾 Cocoa 和窄聊天列。
    class FileCardButton final : public QPushButton {
    public:
        using QPushButton::QPushButton;
        QSize sizeHint() const override {
            return {UiZoom::s(340), heightForWidth(UiZoom::s(340))};
        }
        QSize minimumSizeHint() const override {
            return {64, 0};
        }
        bool hasHeightForWidth() const override {
            // QWidgetItem reads our layout directly: a hidden/failed preview has
            // no HFW layout, so advertise its metadata sizeHint instead of -1.
            return layout() && layout()->hasHeightForWidth();
        }
        int heightForWidth(int width) const override {
            if (!layout()) return QPushButton::sizeHint().height();
            const int height = layout()->totalHeightForWidth(width);
            return height >= 0 ? height : layout()->sizeHint().height();
        }
    };
    auto* card = new QWidget;
    card->setObjectName(QStringLiteral("agentFileCard"));
    card->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    card->setMaximumWidth(UiZoom::s(340));
    auto* column = new QVBoxLayout(card);
    column->setContentsMargins(0, 0, 0, 0);
    auto* open = new FileCardButton(card);
    open->setObjectName(QStringLiteral("agentFileOpen"));
    open->setAccessibleName(QStringLiteral("打开文件 %1").arg(name));
    open->setCursor(Qt::PointingHandCursor);
    open->setMaximumWidth(UiZoom::s(340));
    UiZoom::setStyle(
        open,
        QStringLiteral("QPushButton{background:#f5f5f5;border:1px solid #dedede;"
                       "border-radius:12px;text-align:left;color:#171717;} QPushButton:hover{background:#f0f0f0;}"));
    auto* buttonColumn = new QVBoxLayout(open);
    buttonColumn->setContentsMargins(UiZoom::s(14), UiZoom::s(12), UiZoom::s(14), UiZoom::s(12));
    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    buttonColumn->addLayout(row);
    auto* symbol = new QLabel(QStringLiteral("▤"), open);
    UiZoom::setStyle(symbol, QStringLiteral("font-size:@heading3;color:#171717;background:transparent;"));
    row->addWidget(symbol);
    auto* labels = new QVBoxLayout;
    auto* title = new QLabel(name, open);
    title->setTextFormat(Qt::PlainText);
    title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    title->setObjectName(QStringLiteral("agentFileName"));
    UiZoom::setStyle(title, QStringLiteral("font-size:@detail;color:#171717;background:transparent;"));
    title->setToolTip(name);
    title->setText(title->fontMetrics().elidedText(name, Qt::ElideMiddle, UiZoom::s(270)));
    labels->addWidget(title);
    auto* detail = new QLabel(QStringLiteral("正在检查文件…"), open);
    detail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    detail->setObjectName(QStringLiteral("agentFileDetail"));
    UiZoom::setStyle(detail, QStringLiteral("font-size:@metadata;color:#737373;background:transparent;"));
    labels->addWidget(detail);
    row->addLayout(labels, 1);
    column->addWidget(open);
    const QString caption = artifact.value(QStringLiteral("caption")).toString();
    if (!caption.isEmpty()) {
        auto* label = new QLabel(caption, card);
        label->setWordWrap(true);
        UiZoom::setStyle(label, QStringLiteral("font-size:@metadata;color:#737373;"));
        column->addWidget(label);
    }

    const QPointer<AgentChatPanel> panel(this);
    const QPointer<QWidget> cardGuard(card);
    const QString ownerSession = runtime_->sessionId;
    const auto ownsWorkspace = [panel, ownerSession, workspace] {
        MaiSession current;
        return panel && panel->runtime_->controller->agent().getSession(toUtf8(ownerSession), current) &&
               current.directory == toUtf8(workspace);
    };
    AgentDocumentThumbnailView* thumbnail = nullptr;
    if (agentDocumentThumbnailKind(relative, mime) != AgentDocumentThumbnailKind::Unsupported) {
        thumbnail = new AgentDocumentThumbnailView(
            open, ownsWorkspace,
            [] { return std::make_pair(UiZoom::markdownScale(), UiZoom::fontFamilies().first()); },
            [cardGuard, openGuard = QPointer<QPushButton>(open)] {
                if (!cardGuard || !openGuard) return;
                // MarkdownView observes the outer row, not nested layout requests.
                // Remeasure loading/fallback transitions before the next paint so
                // a newly visible preview cannot squeeze metadata into a few pixels.
                if (openGuard->layout()) openGuard->layout()->invalidate();
                openGuard->updateGeometry();
                if (cardGuard->layout()) cardGuard->layout()->invalidate();
                cardGuard->updateGeometry();
                QEvent request(QEvent::LayoutRequest);
                QApplication::sendEvent(cardGuard.data(), &request);
            });
        buttonColumn->addWidget(thumbnail);
    }
    // 首次展示与点击都复用普通 Core 校验，元数据 I/O 不挤占 GUI 或模型事件回调。
    const auto validate = [panel, cardGuard, open, detail, thumbnail, workspace, relative, name, mime, bytes,
                           ownerSession, ownsWorkspace](bool preview) {
        if (!panel || !cardGuard) return;
        open->setEnabled(false);
        // 同一个 session 可换工作区；排队前和回填时都核对所属 session 的原始目录。
        if (!ownsWorkspace()) {
            if (thumbnail) thumbnail->clear();
            if (!panel || !cardGuard) return;  // Layout notification may remove the card.
            detail->setText(QStringLiteral("文件已移动或不可用"));
            return;
        }
        auto* watcher = new QFutureWatcher<MaiResult<MaiAgentFile>>(cardGuard);
        QObject::connect(
            watcher, &QFutureWatcher<MaiResult<MaiAgentFile>>::finished, cardGuard,
            [watcher, panel, cardGuard, open, detail, thumbnail, workspace, name, mime, bytes, preview, ownerSession,
             ownsWorkspace] {
                const auto result = watcher->result();
                watcher->deleteLater();
                if (!panel || !cardGuard) return;
                const bool valid = ownsWorkspace() && result && result.value().name == toUtf8(name) &&
                                   result.value().mimeType == toUtf8(mime) &&
                                   result.value().bytes == std::uint64_t(bytes);
                detail->setText(valid ? QStringLiteral("%1 · 预览或另存为").arg(QLocale().formattedDataSize(bytes))
                                      : QStringLiteral("文件已移动或不可用"));
                QString path;
                if (valid) {
                    path = QDir(workspace).filePath(fromUtf8(result.value().relativePath));
                    if (thumbnail) {
                        AgentDocumentThumbnailRequest request;
                        request.path = path;
                        request.allowedRoot = workspace;
                        request.mimeType = mime;
                        thumbnail->setDocument(request);
                    }
                } else if (thumbnail) {
                    thumbnail->clear();
                }
                if (!panel || !cardGuard) return;  // Synchronous row remeasurement can delete its owner.
                open->setEnabled(valid);
                // A 的存活卡片即使暂时切到 B，也应完成元数据回填；只有预览要求 A 可见。
                if (!valid || !preview || panel->sessionId() != ownerSession) return;
                // 与 IM 文件卡片共用现有 PDF/Markdown/HTML 预览和其它类型的另存为。
                if (auto* main = dynamic_cast<MainWindow*>(panel->window()))
                    main->openFilePreview(RemoteIMFileAttachment{path, name, mime, bytes});
            });
        watcher->setFuture(QtConcurrent::run([workspace, relative] {
            MaiToolContext context;
            context.root = toUtf8(workspace);
            return maiPrepareAgentFile(toUtf8(relative), context);
        }));
    };
    connect(open, &QPushButton::clicked, card, [validate] { validate(true); });
    validate(false);
    runtime_->view->addWidget(id, card);
    recordMessageItem(messageId, id);
    scrollToBottom();
    return true;
}

void AgentChatPanel::appendPdfPreview(const QString& messageId, const QString& partId, const QString& output,
                                      const QString& workspace) {
    const QString id = partId + QStringLiteral("-pdf-preview");
    if (runtime_->view->contains(id)) return;
    const QJsonObject artifact = QJsonDocument::fromJson(output.toUtf8()).object();
    QString relative;
    if (artifact.value(QStringLiteral("mime_type")).toString() == QStringLiteral("application/pdf")) {
        relative = artifact.value(QStringLiteral("path")).toString();
    } else if (output.startsWith(QStringLiteral("Created ")) && output.endsWith(QStringLiteral(" bytes)."))) {
        const int end = output.lastIndexOf(QStringLiteral(" ("));
        if (end > 8) relative = output.mid(8, end - 8);
    }
    if (relative.isEmpty() || !relative.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) return;

    auto* button = new QPushButton(QStringLiteral("PDF  %1   ·   预览").arg(QFileInfo(relative).fileName()));
    button->setObjectName(QStringLiteral("agentPdfPreviewButton"));
    button->setCursor(Qt::PointingHandCursor);
    button->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    UiPalette::setStyleSheet(button,
        UiZoom::scaleQss(QStringLiteral("QPushButton{background:#f5f5f5;border:1px solid "
                                        "#dedede;border-radius:9px;"
                                        "color:#171717;padding:10px 15px;text-align:left;font-size: @detail;}"
                                        "QPushButton:hover{background:#f0f0f0;border-color:#171717;}")));
    connect(button, &QPushButton::clicked, this, [this, workspace, relative] {
        const QString path =
            QFileInfo(relative).isAbsolute() ? QDir::cleanPath(relative) : QDir(workspace).absoluteFilePath(relative);
        showPdfPreview(this, path, QFileInfo(relative).fileName());
    });
    runtime_->view->addWidget(id, button);
    recordMessageItem(messageId, id);
    scrollToBottom();
}

bool AgentChatPanel::appendAgentMediaCard(const QString& messageId, const QString& partId, const QString& output,
                                          const QString& workspace) {
    const QString id = partId + QStringLiteral("-agent-media");
    if (runtime_->view->contains(id)) return true;
    const QJsonObject artifact = QJsonDocument::fromJson(output.toUtf8()).object();
    if (artifact.value(QStringLiteral("delivery")).toString() != QStringLiteral("current_ai_session")) return false;
    const QString relative = artifact.value(QStringLiteral("path")).toString();
    const QString type = artifact.value(QStringLiteral("type")).toString();
    const QString mime = artifact.value(QStringLiteral("mime_type")).toString();
    if (relative.isEmpty() ||
        !QStringList{QStringLiteral("image"), QStringLiteral("video"), QStringLiteral("audio")}.contains(type) ||
        !mime.startsWith(type + QLatin1Char('/')))
        return false;
    const QString path = fromUtf8(maiResolvePathWithinRoot(toUtf8(workspace), toUtf8(relative)));
    if (path.isEmpty() || !QFileInfo(path).isFile()) return false;

    // Only the explicit completed-video receipt establishes publication eligibility.
    // The shared renderer itself accepts ordinary resolved media without tool JSON.
    std::function<void()> publishVideo;
    if (type == QStringLiteral("video")) {
        const QJsonObject completedCard{{QStringLiteral("tool"), QStringLiteral("agent_send_media")},
                                        {QStringLiteral("state"), QStringLiteral("completed")},
                                        {QStringLiteral("output"), artifact}};
        const QByteArray cardBytes = QJsonDocument(completedCard).toJson(QJsonDocument::Compact);
        MaiVideoCircleResult eligibility{};
        mai_video_circle_inspect_card(cardBytes.constData(), &eligibility);
        if (eligibility.status == MAI_VIDEO_CIRCLE_OK)
            publishVideo = [this, cardBytes, path] {
                emit videoCirclePublishRequested(QString::fromUtf8(cardBytes), path);
            };
        mai_video_circle_result_free(&eligibility);
    }
    return appendResolvedMediaCard(messageId, partId, path, type, artifact.value(QStringLiteral("caption")).toString(),
                                   publishVideo);
}

bool AgentChatPanel::appendStoredImagePart(const QString& messageId, const QString& partId, const QString& stored,
                                           const QString& workspace) {
    const QString id = partId + QStringLiteral("-agent-media");
    if (runtime_->view->contains(id)) return true;
    // This path comes from an ordinary stored MaiImagePart. Never discover images
    // by scanning tool arguments or historical import envelopes for file names.
    const QFileInfo file(QFileInfo(stored).isAbsolute() ? stored : QDir(workspace).absoluteFilePath(stored));
    if (!file.isFile() || !file.isReadable() || file.size() <= 0 || file.size() > 32ll * 1024 * 1024) {
        auto* unavailable = new QLabel(QStringLiteral("图片暂不可用"));
        unavailable->setObjectName(QStringLiteral("agentStoredImageUnavailable"));
        runtime_->view->addWidget(id, unavailable);
        recordMessageItem(messageId, id);
        return true;
    }
    return appendResolvedMediaCard(messageId, partId, file.canonicalFilePath(), QStringLiteral("image"), {});
}

bool AgentChatPanel::appendResolvedMediaCard(const QString& messageId, const QString& partId, const QString& path,
                                             const QString& type, const QString& caption,
                                             const std::function<void()>& publishVideo) {
    const QString id = partId + QStringLiteral("-agent-media");
    QString imageKey;
    const auto mergeImageCaption = [&](QLabel* label) {
        if (!label || caption.isEmpty()) return;
        QStringList captions = label->property("imageCaptions").toStringList();
        if (captions.contains(caption)) return;
        captions.append(caption);
        label->setProperty("imageCaptions", captions);
        label->setText(captions.join(QStringLiteral("\n\n")));
        label->show();
    };
    if (type == QStringLiteral("image")) {
        const QFileInfo file(path);
        const QString canonical = file.canonicalFilePath();
        if (canonical.isEmpty()) return false;
        // 只复用当前消息中同一个未变化的文件。相对/绝对路径和符号链接归一，
        // 不按 basename 或图像字节合并；改写同一路径后也保留独立观察。
        imageKey = canonical + QChar(u'\0') + QString::number(file.size()) + QLatin1Char(':') +
                   QString::number(file.lastModified().toMSecsSinceEpoch());
        const auto existing = runtime_->messageImageCards.value(messageId).value(imageKey);
        if (!existing.rowId.isEmpty() && existing.caption && runtime_->view->contains(existing.rowId)) {
            mergeImageCaption(existing.caption.data());
            // 保留首张卡的时间线位置及查看/保存/转发动作；回执仍由调用方正常收起工具卡。
            return true;
        }
    }
    if (runtime_->view->contains(id)) return true;

    auto* card = new QWidget;
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    if (type == QStringLiteral("image") || type == QStringLiteral("video")) {
        const bool video = type == QStringLiteral("video");
        const QSize previewSize = video ? QSize(240, 135) : QSize(220, 180);
        auto* preview = new QFrame(card);
        // 媒体预览必须有可见边界：白底截图贴在白色聊天背景上会完全隐形，
        // 用户分不清哪里是图片。浅灰底 + 中等深度边框保证任何浅色图都有轮廓。
        preview->setObjectName(QStringLiteral("agentMediaPreview"));
        UiPalette::setStyleSheet(preview,
            QStringLiteral("QFrame#agentMediaPreview{background:#f0f0f0;"
                           "border:1px solid #d4d4d4;border-radius:8px;}"));
        preview->setFixedSize(previewSize);
        auto* cover = new QLabel(preview);
        // Reserve the pending delivery as well as any current pixmap; saved
        // pages are re-sampled before subsequent admissions/evictions.
        cover->setProperty("maichatRetainedPixelBytes", quint64(previewSize.width()) * previewSize.height() * 4);
        if (video) {
            cover->setObjectName(QStringLiteral("agentMediaVideoCover"));
            UiPalette::setStyleSheet(cover, QStringLiteral("background:#171717;"));
        }
        cover->setGeometry(QRect(QPoint(0, 0), previewSize));
        cover->setAlignment(Qt::AlignCenter);
        MessageImageLoader::instance().load(
            path, previewSize * 3, cover,
            [cover, previewSize, video](const QPixmap& pixels) {
                cover->setPixmap(pixels.scaled(previewSize,
                                               video ? Qt::KeepAspectRatioByExpanding : Qt::KeepAspectRatio,
                                               Qt::SmoothTransformation));
            },
            {}, video);
        if (type == QStringLiteral("image")) {
            auto* open = new QPushButton(preview);
            open->setObjectName(QStringLiteral("agentMediaImageOpen"));
            open->setGeometry(QRect(QPoint(0, 0), previewSize));
            open->setCursor(Qt::PointingHandCursor);
            UiPalette::setStyleSheet(open, QStringLiteral("background:transparent;border:0"));
            connect(open, &QPushButton::clicked, this, [this, card, path] {
                const QScreen* screen = QGuiApplication::primaryScreen();
                const qreal dpr = screen ? screen->devicePixelRatio() : 1;
                const QSize size = screen ? screen->availableGeometry().size() : QSize(1200, 900);
                MessageImageLoader::instance().load(path, (QSizeF(size) * dpr).toSize(), card,
                                                    [this](const QPixmap& image) {
                                                        ImagePreviewDialog dialog(image, this);
                                                        dialog.exec();
                                                    });
            });
        } else {
            auto* play = new QPushButton(QStringLiteral("▶"), preview);
            play->setObjectName(QStringLiteral("agentMediaVideoPlay"));
            play->setGeometry(96, 52, 48, 48);
            play->setCursor(Qt::PointingHandCursor);
            play->setToolTip(QStringLiteral("播放视频"));
            UiZoom::setStyle(play,
                             QStringLiteral("QPushButton#agentMediaVideoPlay{background:rgba(23,23,23,195);"
                                            "border:1px solid rgba(255,255,255,125);border-radius:24px;"
                                            "color:white;font-size: @title;padding-left:3px;}"
                                            "QPushButton#agentMediaVideoPlay:hover{background:rgba(23,23,23,230);}"));
            connect(play, &QPushButton::clicked, this, [this, path] {
                if (openVideo_) openVideo_(path, currentVideoPaths());
            });
            auto* duration = new QLabel(QStringLiteral("0:00"), preview);
            duration->setAlignment(Qt::AlignCenter);
            duration->setGeometry(186, 107, 46, 22);
            UiPalette::setStyleSheet(duration, QStringLiteral("color:white;background:rgba(0,0,0,175);border-radius:7px;"));
            // 普通 avformat 探测在工作线程执行；卡片展示时长不会打开播放器或音频设备。
            auto* metadata = new DesktopAudioPlayback(preview);
            metadata->setObjectName(QStringLiteral("agentMediaVideoMetadata"));
            duration->setObjectName(QStringLiteral("agentMediaVideoDuration"));
            connect(metadata, &DesktopAudioPlayback::durationChanged, duration, [duration](qint64 microseconds) {
                const qint64 seconds = qMax<qint64>(0, microseconds / 1000000);
                duration->setText(QStringLiteral("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0')));
            });
            connect(metadata, &DesktopAudioPlayback::errorOccurred, duration,
                    [duration](const QString& error) { duration->setToolTip(error); });
            metadata->setSource(path);
        }
        layout->addWidget(preview);
    } else {
        auto* audioCard = new QPushButton(card);
        audioCard->setObjectName(QStringLiteral("agentMediaAudioPlay"));
        audioCard->setAccessibleName(QStringLiteral("播放音频"));
        audioCard->setCursor(Qt::PointingHandCursor);
        audioCard->setFixedSize(240, 58);
        UiPalette::setStyleSheet(audioCard,
            QStringLiteral("QPushButton#agentMediaAudioPlay{background:#f5f5f5;border:0;"
                           "border-radius:12px;text-align:left;}"
                           "QPushButton#agentMediaAudioPlay:hover{background:#f0f0f0;}"));
        auto* row = new QHBoxLayout(audioCard);
        row->setContentsMargins(10, 9, 10, 9);
        row->setSpacing(12);
        auto* symbol = new QLabel(QStringLiteral("▶"), audioCard);
        symbol->setObjectName(QStringLiteral("agentMediaAudioSymbol"));
        symbol->setFixedSize(38, 38);
        symbol->setAlignment(Qt::AlignCenter);
        UiZoom::setStyle(symbol, QStringLiteral("QLabel#agentMediaAudioSymbol{background:#ededed;border-radius:19px;"
                                                "color:#171717;font-size: @heading3;}"));
        row->addWidget(symbol);
        auto* labels = new QVBoxLayout;
        labels->setContentsMargins(0, 0, 0, 0);
        labels->setSpacing(2);
        const QString fileName = QFileInfo(path).fileName();
        auto* name = new QLabel(audioCard);
        name->setText(name->fontMetrics().elidedText(fileName, Qt::ElideMiddle, 160));
        name->setToolTip(fileName);
        UiZoom::setStyle(name, QStringLiteral("color:#171717;background:transparent;border:none;font-size: @detail;"));
        auto* duration = new QLabel(QStringLiteral("0:00"), audioCard);
        duration->setObjectName(QStringLiteral("agentMediaAudioDuration"));
        UiZoom::setStyle(duration,
                         QStringLiteral("color:#737373;background:transparent;border:none;font-size: @metadata;"));
        labels->addWidget(name);
        labels->addWidget(duration);
        row->addLayout(labels, 1);
        auto* audio = new DesktopAudioPlayback(card);
        audio->setObjectName(QStringLiteral("agentInlineAudioPlayback"));
        connect(audioCard, &QPushButton::clicked, audio, [audio] {
            if (audio->state() == DesktopAudioPlayback::State::Playing ||
                audio->state() == DesktopAudioPlayback::State::Starting)
                audio->pause();
            else
                audio->play();
        });
        connect(audio, &DesktopAudioPlayback::stateChanged, audioCard,
                [audioCard, symbol](DesktopAudioPlayback::State state) {
                    const bool playing =
                        state == DesktopAudioPlayback::State::Playing || state == DesktopAudioPlayback::State::Starting;
                    symbol->setText(playing ? QStringLiteral("Ⅱ") : QStringLiteral("▶"));
                    if (state != DesktopAudioPlayback::State::Error) audioCard->setToolTip({});
                    audioCard->setAccessibleName(playing ? QStringLiteral("暂停音频")
                                                 : state == DesktopAudioPlayback::State::Ended
                                                     ? QStringLiteral("重播音频")
                                                     : QStringLiteral("播放音频"));
                });
        connect(audio, &DesktopAudioPlayback::durationChanged, duration, [duration](qint64 microseconds) {
            const qint64 seconds = qMax<qint64>(0, microseconds / 1000000);
            duration->setText(QStringLiteral("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0')));
        });
        connect(audio, &DesktopAudioPlayback::errorOccurred, audioCard,
                [audioCard](const QString& error) { audioCard->setToolTip(error); });
        audio->setSource(path);
        layout->addWidget(audioCard);
    }
    QLabel* imageCaption = nullptr;
    if (type == QStringLiteral("image") || !caption.isEmpty()) {
        auto* label = new QLabel(card);
        label->setWordWrap(true);
        layout->addWidget(label);
        if (type == QStringLiteral("image")) {
            imageCaption = label;
            label->setObjectName(QStringLiteral("agentMediaImageCaption"));
            label->setTextFormat(Qt::PlainText);
            label->hide();
            mergeImageCaption(label);
        } else
            label->setText(caption);
    }
    if (type == QStringLiteral("video")) {
        auto* saveCloud = new QPushButton(QStringLiteral("保存到视频云盘"), card);
        saveCloud->setObjectName(QStringLiteral("agentMediaCloudDriveSave"));
        saveCloud->setAccessibleName(QStringLiteral("将这个视频保存到我的私人云盘"));
        saveCloud->setCursor(Qt::PointingHandCursor);
        UiPalette::setStyleSheet(saveCloud,
            QStringLiteral("QPushButton{background:#f0f0f0;color:#171717;border:0;border-radius:8px;"
                           "padding:8px 13px;text-align:left;font-weight:600;}"
                           "QPushButton:hover{background:#ededed;}"));
        saveCloud->setVisible(runtime_->cloudDriveAvailable);
        runtime_->cloudDriveSaveButtons.append(saveCloud);
        connect(saveCloud, &QPushButton::clicked, this, [this, path] { emit cloudDriveSaveRequested(path); });
        layout->addWidget(saveCloud, 0, Qt::AlignLeft);
        if (publishVideo) {
            auto* publish = new QPushButton(QStringLiteral("发布到视频圈"), card);
            publish->setObjectName(QStringLiteral("agentMediaVideoCirclePublish"));
            publish->setAccessibleName(QStringLiteral("发布这个已完成的 AI 视频到视频圈"));
            publish->setCursor(Qt::PointingHandCursor);
            UiPalette::setStyleSheet(publish,
                QStringLiteral("QPushButton{background:#f0f0f0;color:#171717;border:0;border-radius:8px;"
                               "padding:8px 13px;text-align:left;font-weight:600;}"
                               "QPushButton:hover{background:#ededed;}"));
            publish->setVisible(runtime_->videoCircleAvailable);
            runtime_->videoCirclePublishButtons.append(publish);
            connect(publish, &QPushButton::clicked, this, [publishVideo] { publishVideo(); });
            layout->addWidget(publish, 0, Qt::AlignLeft);
        }
    }
    card->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(card, &QWidget::customContextMenuRequested, this, [this, card, path, type](const QPoint& point) {
        QMenu menu(card);
        QAction* save = menu.addAction(QStringLiteral("保存副本…"));
        QAction* forward = forwardMedia_ ? menu.addAction(QStringLiteral("转发给联系人…")) : nullptr;
        QAction* selected = menu.exec(card->mapToGlobal(point));
        if (selected == save) {
            const QString destination =
                QFileDialog::getSaveFileName(this, QStringLiteral("保存媒体"), QFileInfo(path).fileName());
            if (!destination.isEmpty() && QDir::cleanPath(destination) != QDir::cleanPath(path)) {
                auto* watcher = new QFutureWatcher<bool>(this);
                connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher] {
                    const bool saved = watcher->result();
                    watcher->deleteLater();
                    if (!saved)
                        QMessageBox::warning(this, QStringLiteral("保存失败"),
                                             QStringLiteral("媒体文件无法写入所选位置。"));
                });
                watcher->setFuture(QtConcurrent::run([path, destination] {
                    QFile input(path);
                    QSaveFile output(destination);
                    if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly)) return false;
                    while (!input.atEnd()) {
                        const QByteArray bytes = input.read(1024 * 1024);
                        if (bytes.isEmpty() || output.write(bytes) != bytes.size()) return false;
                    }
                    return output.commit();
                }));
            }
        } else if (selected && selected == forward) {
            forwardMedia_(path, type);
        }
    });
    runtime_->view->addWidget(id, card);
    if (imageCaption)
        runtime_->messageImageCards[messageId].insert(imageKey, ConversationState::ImageCard{id, imageCaption});
    recordMessageItem(messageId, id);
    scrollToBottom();
    return true;
}

void AgentChatPanel::appendTextMediaCards(const QString& messageId, const QString& text, const QString& workspace) {
    // 以整条消息为单位决定：少量实际文件显示气泡，五个及以上仍是原文字清单。
    const QVector<LocalMediaMention> mentions = localMediaMentions(text, workspace);
    for (int index = 0; index < mentions.size(); ++index) {
        const QString id = messageId + QStringLiteral("-text-media-") + QString::number(index);
        if (runtime_->view->contains(id)) continue;
        const LocalMediaMention mention = mentions.at(index);
        auto* button = new QPushButton(QStringLiteral("%1  %2").arg(
            mention.video ? QStringLiteral("▶") : QStringLiteral("♫"), QFileInfo(mention.path).fileName()));
        button->setObjectName(QStringLiteral("agentTextMediaBubble"));
        button->setCursor(Qt::PointingHandCursor);
        button->setMaximumWidth(320);
        button->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        UiPalette::setStyleSheet(button,
            UiZoom::scaleQss(QStringLiteral("QPushButton{background:#f5f5f5;border:1px solid #dedede;"
                                            "border-radius:10px;color:#171717;padding:11px 15px;"
                                            "text-align:left;font-size: @detail;}"
                                            "QPushButton:hover{background:#f0f0f0;border-color:#171717;}")));
        if (mention.video) {
            connect(button, &QPushButton::clicked, this, [this, path = mention.path] {
                if (QFileInfo(path).isFile() && openVideo_)
                    openVideo_(path, currentVideoPaths());
                else
                    appendNotice(QStringLiteral("文件已被移动或删除。"), true);
            });
        } else {
            auto* audio = new DesktopAudioPlayback(button);
            audio->setObjectName(QStringLiteral("agentInlineAudioPlayback"));
            connect(button, &QPushButton::clicked, audio, [audio] {
                if (audio->state() == DesktopAudioPlayback::State::Playing ||
                    audio->state() == DesktopAudioPlayback::State::Starting)
                    audio->pause();
                else
                    audio->play();
            });
            connect(audio, &DesktopAudioPlayback::stateChanged, button,
                    [button, name = QFileInfo(mention.path).fileName()](DesktopAudioPlayback::State state) {
                        const bool playing = state == DesktopAudioPlayback::State::Playing ||
                                             state == DesktopAudioPlayback::State::Starting;
                        button->setText(
                            QStringLiteral("%1  %2").arg(playing ? QStringLiteral("❚❚") : QStringLiteral("♫"), name));
                        if (state != DesktopAudioPlayback::State::Error) button->setToolTip({});
                        button->setAccessibleName(playing ? QStringLiteral("暂停音频")
                                                  : state == DesktopAudioPlayback::State::Ended
                                                      ? QStringLiteral("重播音频")
                                                      : QStringLiteral("播放音频"));
                    });
            connect(audio, &DesktopAudioPlayback::errorOccurred, button,
                    [button](const QString& error) { button->setToolTip(error); });
            audio->setSource(mention.path);
        }
        runtime_->view->addWidget(id, button);
        recordMessageItem(messageId, id);
        scrollToBottom();
    }
}

void AgentChatPanel::noteOtherSession(const QString& sessionId, const QString& text, const QString& partId) {
    if (!runtime_->historyRead) {
        // The Controller already retains live deltas. A pending read will apply
        // its latest full child text; never enqueue one storage read per token.
        if (runtime_->historyReadInFlight) return;
        requestHistoryRead(0, {}, {}, [this, sessionId, text, partId] {
            noteOtherSession(sessionId, text, partId);
        });
        return;
    }
    // 只认自己的孩子。别的根会话（用户在另一个标签页里开的）不关这儿的事。
    if (!runtime_->historyRead->belongs.contains(sessionId) || sessionId == runtime_->sessionId)
        return;

    SubAgentCard* card = subAgentCardFor(sessionId);
    if (card == nullptr) return;
    if (!text.isEmpty()) card->appendLatestText(partId, text);

    // 状态每次都从核心现取，不在这边推算：多端同时开着的时候，
    // 推算出来的状态会和真实情况岔开。
    for (const MaiSubAgentInfo& info : runtime_->historyRead->children) {
        if (fromUtf8(info.sessionId) != sessionId) continue;
        card->setTask(fromUtf8(info.taskName));
        const std::string& status = info.status;
        card->setState(status == "running"  ? QStringLiteral("在跑")
                       : status == "closed" ? QStringLiteral("已收")
                                            : QStringLiteral("完成"));
        return;
    }
}

AgentChatPanel::SubAgentCard* AgentChatPanel::subAgentCardFor(const QString& sessionId) {
    auto found = runtime_->subAgentCards.constFind(sessionId);
    if (found != runtime_->subAgentCards.constEnd()) return found.value();

    // A paged transcript must not pull old children below its newest messages.
    // Visible spawn receipts bypass this guard. Even a newly created child can
    // belong to an old assistant outside this page after many steering inputs.
    // A direct host/API spawn without a receipt retains its tail fallback only
    // when the parent transcript is fully loaded; creation time is not an anchor.
    if (!runtime_->subAgentSpawns.contains(sessionId) &&
        (runtime_->hasEarlierHistory || !runtime_->pendingHistoryIds.isEmpty()))
        return nullptr;

    auto* card = new SubAgentCard;
    runtime_->view->addWidget(QStringLiteral("sub-") + sessionId, card);
    runtime_->subAgentCards.insert(sessionId, card);
    positionSubAgentCard(sessionId);
    updateWelcomeVisibility();
    scrollToBottom();
    return card;
}

void AgentChatPanel::recordSubAgentSpawn(const QString& messageId, const MaiMessagePart& part) {
    const auto* tool = std::get_if<MaiToolPart>(&part.body);
    if (!tool || tool->tool != "spawn_agent" || tool->state != MaiToolState::Completed) return;
    // This is the persisted success contract of MaiSubAgentTools, not a name
    // guessed from the task prompt or the child's latest completion time.
    const QString prefix = QStringLiteral("Started sub-agent ");
    const QString output = fromUtf8(tool->output);
    if (!output.startsWith(prefix)) return;
    const QString childId = output.mid(prefix.size()).section(QLatin1Char(' '), 0, 0);
    if (childId.isEmpty()) return;
    runtime_->subAgentSpawns.insert(childId, qMakePair(messageId, fromUtf8(part.id)));
    // noteOtherSession still verifies parent ownership before creating a card.
    // Metadata can arrive after a replayed receipt, so preserve the association
    // even when this call cannot create the child widget yet.
    if (!runtime_->subAgentCards.contains(childId)) noteOtherSession(childId, QString());
    positionSubAgentCard(childId);
}

void AgentChatPanel::positionSubAgentCard(const QString& sessionId) {
    const auto spawn = runtime_->subAgentSpawns.constFind(sessionId);
    if (spawn == runtime_->subAgentSpawns.constEnd()) return;
    ToolGroupCard* group = runtime_->toolCardGroups.value(spawn->second, nullptr);
    const QString cardId = QStringLiteral("sub-") + sessionId;
    if (!group || !runtime_->view->contains(cardId)) return;
    const QString anchor = QStringLiteral("tool-group-") + group->id();
    auto& items = runtime_->messageItems[spawn->first];
    if (!items.contains(anchor)) return;
    items.removeAll(cardId);
    items.insert(items.indexOf(anchor) + 1, cardId);
    runtime_->view->moveItemAfter(cardId, anchor);
    // Child questions share the same part timeline. Treat the card as the end
    // of this spawn without changing following parent text or the quote footer.
    runtime_->questionTimeline[spawn->second] = QStringList{anchor, cardId};
    positionQuestionTranscript();
    if (runtime_->view->contains(spawn->first + QStringLiteral("-quote-action"))) appendQuoteAction(spawn->first);
}

bool AgentChatPanel::appendQuestionPart(const QString& owner, const QString& messageId, const MaiMessagePart& part) {
    const auto* tool = std::get_if<MaiToolPart>(&part.body);
    if (!tool || tool->tool != "question") return false;
    const QJsonObject input = QJsonDocument::fromJson(QByteArray::fromStdString(tool->input)).object();
    QString text = input.value(QStringLiteral("question")).toString().trimmed();
    if (text.isEmpty()) return false;
    for (const auto& option : input.value(QStringLiteral("options")).toArray())
        if (option.isString() && !option.toString().trimmed().isEmpty())
            text += QStringLiteral("\n\n- ") + option.toString();
    const QString partId = fromUtf8(part.id);
    runtime_->questionPartIds.insert(partId);
    runtime_->questionTimelineParts.insert(partId);
    runtime_->questionMessageIds.insert(partId, messageId);
    const QString questionItem = partId + QStringLiteral("-question");
    if (owner != runtime_->sessionId) {
        runtime_->projectedQuestionMessages.insert(messageId);
    }
    runtime_->view->addItem(questionItem, MarkdownView::Style::Document, text);
    recordMessageItem(messageId, questionItem);
    if (tool->state == MaiToolState::Completed && !tool->output.empty()) {
        const QString answerItem = partId + QStringLiteral("-answer");
        runtime_->view->addItem(answerItem, MarkdownView::Style::Bubble, fromUtf8(tool->output));
        recordMessageItem(messageId, answerItem);
        // Completion can arrive after following assistant text; keep the answer
        // immediately after its question rather than after that later text.
        runtime_->view->moveItemAfter(answerItem, questionItem);
        auto& items = runtime_->messageItems[messageId];
        items.removeAll(answerItem);
        items.insert(items.indexOf(questionItem) + 1, answerItem);
        if (runtime_->view->contains(messageId + QStringLiteral("-quote-action"))) appendQuoteAction(messageId);
    }
    QStringList visible{questionItem};
    if (runtime_->view->contains(partId + QStringLiteral("-answer")))
        visible.append(partId + QStringLiteral("-answer"));
    runtime_->questionTimeline[partId] = visible;
    positionQuestionTranscript();
    clearPendingThinking();
    updateWelcomeVisibility();
    return true;
}

void AgentChatPanel::markQuestionHistoryDirty(const QString& owner, const QString& partId) {
    // Conservative invalidation is cheap for the bounded retained-page LRU.
    // Exact ancestry and pending ownership are resolved on the worker, not by
    // synchronous metadata reads for every dormant root.
    Q_UNUSED(owner);
    runtime_->questionHistoryDirty = true;
    if (!partId.isEmpty()) runtime_->questionPartIds.insert(partId);
    for (auto it = runtime_->savedConversations.begin(); it != runtime_->savedConversations.end(); ++it)
        it.value()->questionHistoryDirty = true;
}

void AgentChatPanel::showQuestion(const QString&) {
    if (!runtime_->historyRead) {
        requestHistoryRead(0, {}, {}, [this] { showQuestion({}); });
        return;
    }
    const auto& transcript = runtime_->historyRead->questions;
    if (transcript.pending.empty()) return;
    // Bind the oldest pending question, not whichever callback arrived last.
    runtime_->pendingQuestionId = fromUtf8(transcript.pending.front().id);
    for (const auto& pending : transcript.pending) {
        MaiMessage message;
        if (readMessage(fromUtf8(pending.sessionId), fromUtf8(pending.messageId), message))
            for (const auto& part : message.parts)
                if (part.id == pending.partId)
                    appendQuestionPart(fromUtf8(pending.sessionId), fromUtf8(pending.messageId), part);
    }
    updateComposerPlaceholder();
    setRunning(runtime_->running);
    scrollToBottom();
}

void AgentChatPanel::clearQuestion() {
    if (runtime_->pendingQuestionId.isEmpty()) return;
    runtime_->pendingQuestionId.clear();
    updateComposerPlaceholder();
    // 按钮和提示交回给 setRunning 管：那一轮多半还在跑，回答完接着跑。
    setRunning(runtime_->running);
}

bool AgentChatPanel::reconcileQuestion() {
    if (runtime_->pendingQuestionId.isEmpty()) return false;
    if (!runtime_->historyRead) {
        requestHistoryRead(0, {}, {}, [this] { reconcileQuestion(); });
        return true;
    }
    const auto& transcript = runtime_->historyRead->questions;
    for (const auto& pending : transcript.pending)
        if (fromUtf8(pending.id) == runtime_->pendingQuestionId) return true;
    // 只解除旧路由。草稿和附件属于用户，不能因问题在其它入口结束而清空。
    clearQuestion();
    return false;
}

void AgentChatPanel::showApproval(const QString& permissionId) {
    if (!runtime_->historyRead) {
        requestHistoryRead(0, {}, {}, [this, permissionId] { showApproval(permissionId); });
        return;
    }
    for (const MaiPermissionRequest& pending : runtime_->historyRead->permissions) {
        if (fromUtf8(pending.id) != permissionId) continue;
        const QString owner = fromUtf8(pending.sessionId);
        if (!readBelongsToSession(owner)) return;
        MaiMessage message;
        if (!readMessage(owner, fromUtf8(pending.messageId), message)) return;
        ToolCard* card = toolCardFor(fromUtf8(pending.partId), message);
        runtime_->approvalOwners.insert(fromUtf8(pending.partId), qMakePair(owner, fromUtf8(pending.messageId)));
        card->setCall(fromUtf8(pending.toolName), fromUtf8(pending.arguments));
        const int fileCount = !pending.approvalKeys.empty() && pending.approvalKeys.front().rfind("file:", 0) == 0
                                  ? static_cast<int>(pending.approvalKeys.size())
                                  : 0;
        card->setApprovalBehavior(pending.allowForSession, pending.rememberOnApproval, fileCount);
        card->setDetail(QString());
        card->apply(MaiToolState::Pending, true);
        ToolGroupCard* group = runtime_->toolCardGroups.value(fromUtf8(pending.partId));
        group->setSummary(message, runtime_->toolCards);
        group->showApproval();
        scrollToBottom();
        return;
    }
}

// ── 动作 ────────────────────────────────────────────────────────

bool AgentChatPanel::insertComposerMimeData(const QMimeData* mime) {
    if (!mime) return false;
    bool localFiles = false;
    if (mime->hasUrls()) {
        for (const QUrl& url : mime->urls()) {
            if (!url.isLocalFile()) continue;
            localFiles = true;
            if (!url.host().isEmpty()) {
                appendNotice(QStringLiteral("请添加本机上的文件。"), true);
                continue;
            }
            insertComposerFile(url.toLocalFile());
        }
        // A rejected local file must not fall back to inserting its file:// URL
        // as plain text. Ordinary text/remote-URL paste still follows the editor.
        if (localFiles) return true;
    }
    if (mime->hasImage()) {
        const QImage image = qvariant_cast<QImage>(mime->imageData());
        if (!image.isNull()) {
            insertComposerImage(image);
            return true;
        }
    }
    return false;
}

void AgentChatPanel::insertComposerFile(const QString& path) {
    // File selection and URL drops share validation and the media import path.
    // Generic files and directories remain references; attaching never sends their body to a model
    // or grants a tool permission, uploads them, executes them, or submits a turn.
    if (path.startsWith(QStringLiteral("//")) || path.startsWith(QStringLiteral("\\\\"))) {
        appendNotice(QStringLiteral("请添加本机上的文件。"), true);
        return;
    }
    const QFileInfo file(path);
    const bool directory = file.isDir();
    if ((!file.isFile() && !directory) || !file.isReadable()) {
        appendNotice(QStringLiteral("无法添加文件：%1（请选择可读取的文件或文件夹）").arg(file.fileName()), true);
        return;
    }
    const QString absolute = file.absoluteFilePath();
    // Reject duplicates and a full draft before opening or probing the source.
    // Media imports keep their existing destination identity; generic references
    // and already-attached native paths can be deduplicated without reading data.
    const QStringList files = composerFilePaths();
    const QStringList images = composerImagePaths();
    const QStringList videos = composerVideoPaths();
    if (files.contains(absolute) || images.contains(absolute) || videos.contains(absolute)) return;
    if (files.size() + images.size() + videos.size() +
            runtime_->pendingMediaImports.value(runtime_->sessionId) >= 10) {
        appendNotice(QStringLiteral("每条消息最多添加 10 项附件。"), true);
        return;
    }
    // A directory is only a selected path. Never probe, enumerate, copy or import its contents.
    if (directory) {
        if (runtime_->sessionId.isEmpty()) openSession();
        if (runtime_->sessionId.isEmpty()) return;
        const QString resource = kComposerFilePrefix + QUrl::fromLocalFile(absolute).toString(QUrl::FullyEncoded);
        insertComposerAttachmentMarker(resource, runtime_->sessionId);
        return;
    }
    // A log/archive must not take the synchronous full-image-file reader merely
    // to discover it is not an image. Probe a fixed prefix without QFile's extra
    // read-ahead, then use only in-memory MIME and extension candidates. A prefix
    // is not a strict image parse: JPEG/TIFF/HEIF metadata can be farther away.
    QFile source(absolute);
    if (!source.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) {
        appendNotice(QStringLiteral("无法读取文件：%1").arg(file.fileName()), true);
        return;
    }
    constexpr qint64 probeBytes = 4096;
    const QByteArray prefix = source.read(probeBytes);
    const bool readFailed = source.error() != QFileDevice::NoError;
    source.close();
    if (readFailed) {
        appendNotice(QStringLiteral("无法读取文件：%1").arg(file.fileName()), true);
        return;
    }
    const QMimeDatabase mime;
    const QString extensionMime = mime.mimeTypeForFile(file.fileName(), QMimeDatabase::MatchExtension).name();
    const QString prefixMime = mime.mimeTypeForData(prefix).name();
    const QString suffix = file.suffix().toLower();
    static const QStringList imageSuffixes{
        QStringLiteral("png"), QStringLiteral("apng"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
        QStringLiteral("jpe"), QStringLiteral("jfif"), QStringLiteral("webp"), QStringLiteral("bmp"),
        QStringLiteral("dib"), QStringLiteral("gif"), QStringLiteral("ico"), QStringLiteral("tif"),
        QStringLiteral("tiff"), QStringLiteral("pbm"), QStringLiteral("pgm"), QStringLiteral("ppm"),
        QStringLiteral("pnm"), QStringLiteral("jp2"), QStringLiteral("j2k"), QStringLiteral("j2c"),
        QStringLiteral("jpx"), QStringLiteral("heic"), QStringLiteral("heif"), QStringLiteral("avif")};
    const bool imageCandidate = imageSuffixes.contains(suffix) ||
                                extensionMime.startsWith(QStringLiteral("image/")) ||
                                prefixMime.startsWith(QStringLiteral("image/"));
    const bool videoCandidate = suffix == QStringLiteral("mp4") || suffix == QStringLiteral("mov") ||
                                suffix == QStringLiteral("webm") ||
                                extensionMime.startsWith(QStringLiteral("video/")) ||
                                prefixMime.startsWith(QStringLiteral("video/"));
    if (videoCandidate && !videoMimeType(absolute).isEmpty()) {
        insertComposerVideoFile(absolute);
    } else if (imageCandidate && desktopInspectRasterFile(absolute).error_code == 0) {
        // Only candidates enter the unchanged strict whole-image validation and
        // ordinary asynchronous media import, including unknown-suffix images.
        insertComposerImageFile(absolute);
    } else {
        if (runtime_->sessionId.isEmpty()) openSession();
        if (runtime_->sessionId.isEmpty()) return;
        const QString resource = kComposerFilePrefix + QUrl::fromLocalFile(absolute).toString(QUrl::FullyEncoded);
        insertComposerAttachmentMarker(resource, runtime_->sessionId);
    }
}

void AgentChatPanel::insertComposerImage(const QImage& image) {
    const QString directory = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                                  .filePath(QStringLiteral("maichat-ai-paste"));
    if (!QDir().mkpath(directory)) return;
    const QString path =
        QDir(directory).filePath(QStringLiteral("paste-%1.png").arg(QDateTime::currentMSecsSinceEpoch()));
    if (!image.save(path, "PNG")) return;
    importComposerMediaFile(path, false, true);
}

void AgentChatPanel::insertComposerImageFile(const QString& path) {
    importComposerMediaFile(path, false);
}

void AgentChatPanel::insertComposerVideoFile(const QString& path) {
    importComposerMediaFile(path, true);
}

QString AgentChatPanel::composerMediaDirectory() const {
    QString root;
    if (!defaultWorkspaceDirectory_.isEmpty()) {
        root = QFileInfo(defaultWorkspaceDirectory_).absolutePath();
    } else {
        MaiSession session;
        if (runtime_->controller->agent().getSession(toUtf8(runtime_->sessionId), session))
            root = fromUtf8(session.directory);
    }
    if (root.isEmpty() || QDir(root).isRoot()) return {};
    return QDir(root).filePath(QStringLiteral("ComposerMedia"));
}

void AgentChatPanel::insertComposerAttachmentMarker(const QString& resourceName, const QString& sessionId) {
    QTextImageFormat format;
    format.setName(resourceName);
    format.setWidth(1);
    format.setHeight(1);
    if (sessionId == runtime_->sessionId) {
        if (resourceName.startsWith(kComposerVideoPrefix) || resourceName.startsWith(kComposerFilePrefix)) {
            QImage marker(1, 1, QImage::Format_ARGB32_Premultiplied);
            marker.fill(Qt::transparent);
            runtime_->editor->document()->addResource(QTextDocument::ImageResource, QUrl(format.name()), marker);
        }
        QTextCursor oldCursor = runtime_->editor->textCursor();
        QTextCursor cursor(runtime_->editor->document());
        cursor.movePosition(QTextCursor::End);
        cursor.insertImage(format);
        runtime_->editor->setTextCursor(oldCursor);
        refreshComposerMediaTray();
    } else {
        QTextDocument document;
        QTextCursor cursor(&document);
        if (runtime_->composerDrafts.contains(sessionId))
            cursor.insertFragment(runtime_->composerDrafts.value(sessionId));
        cursor.movePosition(QTextCursor::End);
        cursor.insertImage(format);
        runtime_->composerDrafts.insert(sessionId, QTextDocumentFragment(&document));
    }
}

void AgentChatPanel::importComposerMediaFile(const QString& path, bool video, bool removeSourceAfterCopy) {
    const QFileInfo file(path);
    if (!file.isFile() || (video ? videoMimeType(path).isEmpty() : desktopInspectRasterFile(path).error_code != 0)) {
        appendNotice(QStringLiteral("%1无法读取：%2")
                         .arg(video ? QStringLiteral("视频") : QStringLiteral("图片"), file.fileName()),
                     true);
        return;
    }
    if (runtime_->sessionId.isEmpty()) openSession();
    const QString targetSession = runtime_->sessionId;
    if (targetSession.isEmpty()) return;
    const int existing = composerImagePaths().size() + composerVideoPaths().size() + composerFilePaths().size();
    if (existing + runtime_->pendingMediaImports.value(targetSession) >= 10) {
        appendNotice(QStringLiteral("每条消息最多添加 10 项附件。"), true);
        return;
    }
    const QString storage = composerMediaDirectory();
    if (storage.isEmpty()) {
        appendNotice(QStringLiteral("无法创建创作中心媒体工作目录。"), true);
        return;
    }
    const QString directory = QDir(storage).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QString destination = QDir(directory).filePath(file.fileName());
    runtime_->pendingMediaImports[targetSession] += 1;
    auto canceled = std::make_shared<std::atomic<bool>>(false);
    auto* watcher = new QFutureWatcher<QString>(this);
    watcher->setObjectName(QStringLiteral("agentMediaImportWatcher"));
    auto* deadline = new QTimer(watcher);
    deadline->setObjectName(QStringLiteral("agentMediaImportDeadline"));
    deadline->setSingleShot(true);
    runtime_->pendingImports.insert(destination, {targetSession, canceled, deadline});
    qInfo().noquote() << "[composer-import] queued id=" << QFileInfo(directory).fileName()
                      << "video=" << video << "bytes=" << file.size()
                      << "shared-pool=" << QThreadPool::globalInstance()->activeThreadCount()
                      << "/" << QThreadPool::globalInstance()->maxThreadCount();
    refreshComposerMediaTray();
    connect(deadline, &QTimer::timeout, this, [this, destination, targetSession, canceled] {
        canceled->store(true);
        if (!finishComposerMediaImport(destination)) return;
        // Cleanup is independent of the watcher: the panel may disappear before
        // an already completed future's queued GUI notification is delivered.
        removeComposerMediaDirectory(destination);
        qWarning() << "[composer-import] deadline reached";
        if (targetSession == runtime_->sessionId) {
            appendNotice(QStringLiteral("媒体导入超时，已停止等待。输入内容已保留，可重试或继续发送文字。"), true);
            refreshComposerMediaTray();
        }
    });
    // Bound the UI wait even if a storage operation cannot be interrupted yet.
    // A late worker result is discarded using its job's cancellation flag.
    deadline->start(60000);
    connect(watcher, &QFutureWatcher<QString>::finished, this,
            [this, watcher, targetSession, video, destination, canceled, fileName = file.fileName()] {
                const bool pending = finishComposerMediaImport(destination);
                QString imported;
                try {
                    imported = watcher->result();
                } catch (...) {
                    // A failed future must settle its pending count as well.
                    qWarning() << "[composer-import] worker failed";
                }
                watcher->deleteLater();
                if (!pending || canceled->load()) {
                    removeComposerMediaDirectory(destination);
                    return;
                }
                MaiSession session;
                if (!runtime_->controller->agent().getSession(toUtf8(targetSession), session)) {
                    removeComposerMediaDirectory(destination);
                } else if (imported.isEmpty()) {
                    removeComposerMediaDirectory(destination);
                    if (targetSession == runtime_->sessionId)
                        appendNotice(QStringLiteral("媒体导入失败：%1").arg(fileName), true);
                } else {
                    runtime_->unsentImportedPaths.insert(imported);
                    insertComposerAttachmentMarker(video ? videoResourceName(imported) : imported, targetSession);
                }
                if (targetSession == runtime_->sessionId) refreshComposerMediaTray();
            });
    watcher->setFuture(QtConcurrent::run(composerMediaImportPool(),
        [source = file.absoluteFilePath(), directory, destination, removeSourceAfterCopy, canceled] {
        qInfo() << "[composer-import] copying id=" << QFileInfo(directory).fileName();
        const QString imported = copyComposerMediaFile(source, directory, destination, removeSourceAfterCopy, canceled);
        qInfo() << "[composer-import] copy returned success=" << !imported.isEmpty();
        return imported;
    }));
}

bool AgentChatPanel::finishComposerMediaImport(const QString& destination) {
    const auto it = runtime_->pendingImports.find(destination);
    if (it == runtime_->pendingImports.end()) return false;
    const QString sessionId = it->sessionId;
    it->deadline->stop();
    runtime_->pendingImports.erase(it);
    const int remaining = runtime_->pendingMediaImports.value(sessionId) - 1;
    if (remaining > 0)
        runtime_->pendingMediaImports[sessionId] = remaining;
    else
        runtime_->pendingMediaImports.remove(sessionId);
    return true;
}

void AgentChatPanel::cancelComposerMediaImports() {
    const QString sessionId = runtime_->sessionId;
    QStringList destinations;
    for (auto it = runtime_->pendingImports.cbegin(); it != runtime_->pendingImports.cend(); ++it) {
        if (it->sessionId != sessionId) continue;
        it->canceled->store(true);
        destinations.append(it.key());
    }
    for (const QString& destination : destinations) {
        finishComposerMediaImport(destination);
        removeComposerMediaDirectory(destination);
    }
    if (!destinations.isEmpty()) {
        appendNotice(QStringLiteral("已取消媒体导入，输入内容已保留。"), false);
        refreshComposerMediaTray();
    }
}

QStringList AgentChatPanel::composerImagePaths() const {
    QStringList paths;
    const QTextDocument* document = runtime_->editor->document();
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) continue;
            const QString path = fragment.charFormat().toImageFormat().name();
            if (path.startsWith(kComposerVideoPrefix) || path.startsWith(kComposerFilePrefix)) continue;
            if (QFileInfo(path).isFile() && !paths.contains(path)) paths.push_back(path);
        }
    }
    return paths;
}

QStringList AgentChatPanel::composerVideoPaths() const {
    QStringList paths;
    const QTextDocument* document = runtime_->editor->document();
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) continue;
            const QString path = videoPathFromResource(fragment.charFormat().toImageFormat().name());
            if (QFileInfo(path).isFile() && !paths.contains(path)) paths.push_back(path);
        }
    }
    return paths;
}

QStringList AgentChatPanel::composerFilePaths() const {
    QStringList paths;
    const QTextDocument* document = runtime_->editor->document();
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) continue;
            const QString name = fragment.charFormat().toImageFormat().name();
            if (!name.startsWith(kComposerFilePrefix)) continue;
            const QString path = composerResourcePath(name);
            // Keep missing references visible so Send can report and retain the
            // draft, rather than silently dropping a moved/deleted attachment.
            if (!path.isEmpty() && !paths.contains(path)) paths.append(path);
        }
    }
    return paths;
}

void AgentChatPanel::removeComposerMedia(const QString& resourceName) {
    QTextDocument* document = runtime_->editor->document();
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat() ||
                fragment.charFormat().toImageFormat().name() != resourceName)
                continue;
            QTextCursor cursor(document);
            cursor.setPosition(fragment.position());
            cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
            cursor.removeSelectedText();
            refreshComposerMediaTray();
            return;
        }
    }
}

void AgentChatPanel::refreshComposerMediaTray() {
    QStringList resources;
    QTextDocument* document = runtime_->editor->document();
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) continue;
            const QString name = fragment.charFormat().toImageFormat().name();
            const QString path = composerResourcePath(name);
            if ((name.startsWith(kComposerFilePrefix) || QFileInfo(path).isFile()) && !resources.contains(name))
                resources.push_back(name);
        }
    }
    if (runtime_->visibleDraftSession == runtime_->sessionId) {
        for (const QString& old : runtime_->visibleDraftMedia) {
            if (resources.contains(old) || old.startsWith(kComposerFilePrefix)) continue;
            const QString path = composerResourcePath(old);
            if (!runtime_->unsentImportedPaths.remove(path)) continue;
            QtConcurrent::run([path] { QDir(QFileInfo(path).absolutePath()).removeRecursively(); });
        }
    }
    runtime_->visibleDraftSession = runtime_->sessionId;
    const int pending = runtime_->pendingMediaImports.value(runtime_->sessionId);
    if (resources != runtime_->visibleDraftMedia || pending != runtime_->visiblePendingImports) {
        runtime_->visibleDraftMedia = resources;
        runtime_->visiblePendingImports = pending;
        QHBoxLayout* row = runtime_->mediaTrayLayout;
        while (QLayoutItem* item = row->takeAt(0)) {
            if (QWidget* widget = item->widget()) {
                widget->hide();
                widget->deleteLater();
            }
            delete item;
        }
        for (const QString& name : resources) {
            const bool video = name.startsWith(kComposerVideoPrefix);
            const bool file = name.startsWith(kComposerFilePrefix);
            const QString path = composerResourcePath(name);
            const bool directory = file && QFileInfo(path).isDir();
            auto* card = new QWidget(runtime_->mediaTray);
            card->setObjectName(file ? QStringLiteral("agentFileDraftCard")
                                     : video ? QStringLiteral("agentVideoDraftCard") : QStringLiteral("agentImageDraftCard"));
            card->setToolTip(QStringLiteral("<qt>%1</qt>").arg(path.toHtmlEscaped()));
            card->setFixedSize(UiZoom::s(136), UiZoom::s(90));
            UiZoom::setStyle(card, QStringLiteral("QWidget#agentFileDraftCard, QWidget#agentImageDraftCard, "
                                                  "QWidget#agentVideoDraftCard{background:#ffffff;"
                                                  "border:1px solid #ededed;border-radius:10px;}"));
            auto* cover = new QLabel(card);
            cover->setGeometry(0, 0, UiZoom::s(136), UiZoom::s(70));
            cover->setScaledContents(true);
            cover->setTextFormat(Qt::PlainText);
            if (file) {
                QImage marker(1, 1, QImage::Format_ARGB32_Premultiplied);
                marker.fill(Qt::transparent);
                document->addResource(QTextDocument::ImageResource, QUrl(name), marker);
                cover->setAlignment(Qt::AlignCenter);
                if (directory) {
                    // Only the platform folder icon is rendered; directory contents stay unread.
                    cover->setObjectName(QStringLiteral("agentDirectoryDraftIcon"));
                    cover->setGeometry(0, 0, UiZoom::s(136), UiZoom::s(48));
                    cover->setScaledContents(false);
                    cover->setPixmap(style()->standardIcon(QStyle::SP_DirIcon).pixmap(UiZoom::s(32), UiZoom::s(32)));
                } else {
                    cover->setText(QStringLiteral("文件\n%1").arg(QFileInfo(path).suffix().left(12).toUpper()));
                }
                UiZoom::setStyle(cover, QStringLiteral("background:#f5f5f5;color:#171717;"
                                                       "border:none;border-radius:9px;font-size:@metadata;"));
            } else if (video) {
                QImage marker(1, 1, QImage::Format_ARGB32_Premultiplied);
                marker.fill(Qt::transparent);
                document->addResource(QTextDocument::ImageResource, QUrl(name), marker);
                cover->setPixmap(QPixmap::fromImage(videoDraftImage({})));
                MessageImageLoader::instance().load(path, QSize(480, 270), cover, [cover, path](const QPixmap& pixels) {
                    cover->setPixmap(QPixmap::fromImage(videoDraftImage(pixels.toImage())));
                }, {}, true);
            } else {
                MessageImageLoader::instance().loadInto(path, QSize(272, 140), cover);
            }
            auto* open = new QPushButton(card);
            open->setObjectName(video ? QStringLiteral("agentDraftVideoPreview")
                                      : QStringLiteral("agentDraftImagePreview"));
            open->setVisible(!file); // File/directory references are never decoded or launched by a draft card.
            open->setAccessibleName(
                QStringLiteral("预览%1 %2")
                    .arg(video ? QStringLiteral("视频") : QStringLiteral("图片"), QFileInfo(path).fileName()));
            open->setGeometry(0, 0, UiZoom::s(136), UiZoom::s(70));
            open->setCursor(Qt::PointingHandCursor);
            UiPalette::setStyleSheet(open, QStringLiteral("QPushButton{background:transparent;border:0;}"));
            if (!file) connect(open, &QPushButton::clicked, this, [this, video, path, card] {
                if (video) {
                    if (openVideo_) openVideo_(path, composerVideoPaths());
                } else {
                    const QScreen* screen = QGuiApplication::primaryScreen();
                    const QSize size = screen ? screen->availableGeometry().size() : QSize(1200, 900);
                    MessageImageLoader::instance().load(path, size, card, [this](const QPixmap& pixels) {
                        ImagePreviewDialog dialog(pixels, this);
                        dialog.exec();
                    });
                }
            });
            auto* remove = new QPushButton(QStringLiteral("×"), card);
            remove->setObjectName(QStringLiteral("agentRemoveDraftMedia"));
            remove->setAccessibleName(
                QStringLiteral("移除%1 %2")
                    .arg(directory ? QStringLiteral("文件夹") : file ? QStringLiteral("文件")
                                                               : video ? QStringLiteral("视频") : QStringLiteral("图片"),
                         QFileInfo(path).fileName()));
            remove->setGeometry(UiZoom::s(109), UiZoom::s(2), UiZoom::s(25), UiZoom::s(25));
            remove->setCursor(Qt::PointingHandCursor);
            UiZoom::setStyle(remove, QStringLiteral("QPushButton{background:#ffffff;border:1px solid #ededed;"
                                                    "border-radius:12px;color:#a3a3a3;}"
                                                    "QPushButton:hover{background:#f5f5f5;border-color:#dedede;"
                                                    "color:#c62828;}"));
            connect(remove, &QPushButton::clicked, this, [this, name] { removeComposerMedia(name); });
            QString displayName = QFileInfo(path).fileName();
            if (displayName.isEmpty()) displayName = QDir::toNativeSeparators(path);
            auto* label = new QLabel(displayName.replace(QLatin1Char('\n'), QLatin1Char(' ')), card);
            label->setTextFormat(Qt::PlainText);
            label->setGeometry(UiZoom::s(4), UiZoom::s(directory ? 50 : 72), UiZoom::s(128), UiZoom::s(16));
            label->setText(label->fontMetrics().elidedText(label->text(), Qt::ElideMiddle, UiZoom::s(124)));
            UiZoom::setStyle(label, QStringLiteral("color:#171717;background:transparent;"
                                                   "border:none;font-size: @metadata;"));
            if (directory) {
                auto* subtitle = new QLabel(QStringLiteral("文件夹"), card);
                subtitle->setTextFormat(Qt::PlainText);
                subtitle->setGeometry(UiZoom::s(4), UiZoom::s(70), UiZoom::s(128), UiZoom::s(16));
                UiZoom::setStyle(subtitle, QStringLiteral("color:#737373;background:transparent;"
                                                          "border:none;font-size:@metadata;"));
            }
            row->addWidget(card);
        }
        if (pending > 0) {
            auto* loading = new QWidget(runtime_->mediaTray);
            loading->setObjectName(QStringLiteral("agentPendingMediaImport"));
            loading->setFixedSize(UiZoom::s(160), UiZoom::s(90));
            auto* layout = new QVBoxLayout(loading);
            layout->setContentsMargins(UiZoom::s(6), UiZoom::s(8), UiZoom::s(6), UiZoom::s(8));
            auto* label = new QLabel(QStringLiteral("正在导入媒体（%1）…").arg(pending), loading);
            label->setAlignment(Qt::AlignCenter);
            layout->addWidget(label);
            auto* cancel = new QPushButton(QStringLiteral("取消导入"), loading);
            cancel->setObjectName(QStringLiteral("agentCancelMediaImports"));
            cancel->setCursor(Qt::PointingHandCursor);
            connect(cancel, &QPushButton::clicked, this, &AgentChatPanel::cancelComposerMediaImports);
            layout->addWidget(cancel);
            UiZoom::setStyle(
                loading,
                QStringLiteral("QWidget{color:#737373;background:#f5f5f5;border-radius:8px;font-size: @metadata;}"
                               "QPushButton{color:#171717;border:0;padding:3px;}"));
            row->addWidget(loading);
        }
        row->addStretch(1);
    }
    runtime_->mediaTray->setVisible(!resources.isEmpty() || pending > 0);
    if (runtime_->composerHost && runtime_->composerSplitter) {
        const bool hasMedia = !resources.isEmpty() || pending > 0;
        const int expanded = UiZoom::s(250) + (runtime_->quoteStrip->isVisible() ? UiZoom::s(42) : 0);
        const QList<int> sizes = runtime_->composerSplitter->sizes();
        const int current = sizes.size() > 1 ? sizes.at(1) : 0;
        if (hasMedia && !runtime_->mediaAutoExpanded && current < expanded) {
            runtime_->mediaAutoExpanded = true;
            runtime_->composerSizeBeforeMedia = current;
        }
        runtime_->composerHost->setMinimumHeight(hasMedia ? expanded : UiZoom::s(112));
        if (hasMedia && current < expanded) {
            const int available = runtime_->composerSplitter->height() - runtime_->composerSplitter->handleWidth();
            runtime_->composerSplitter->setSizes(QList<int>() << qMax(0, available - expanded) << expanded);
        } else if (!hasMedia && runtime_->mediaAutoExpanded) {
            runtime_->mediaAutoExpanded = false;
            if (current <= expanded + UiZoom::s(10)) {
                const int previous = qMax(runtime_->composerSizeBeforeMedia, UiZoom::s(112));
                const int available = runtime_->composerSplitter->height() - runtime_->composerSplitter->handleWidth();
                runtime_->composerSplitter->setSizes(QList<int>() << qMax(0, available - previous) << previous);
            }
        }
    }
    updateComposerPlaceholder();
}

void AgentChatPanel::updateComposerPlaceholder() {
    runtime_->editor->setPlaceholderText(composerFilePaths().isEmpty() && composerImagePaths().isEmpty() &&
                                                 composerVideoPaths().isEmpty() &&
                                                 runtime_->pendingMediaImports.value(runtime_->sessionId) == 0
                                             ? QStringLiteral("交给它做点什么…")
                                             : QStringLiteral("添加说明（可选）"));
}

void AgentChatPanel::appendUserImages(const QString& messageId, const QStringList& paths) {
    for (const QString& path : paths) {
        MaiImageReadOptions options{};
        options.max_output_width = UiZoom::s(560);
        options.max_output_height = UiZoom::s(420);
        const QPixmap pixmap = QPixmap::fromImage(desktopReadRasterFile(path, options).image);
        if (pixmap.isNull()) continue;
        // Keep the sent image at the trailing edge, but give its actual pixels
        // a native button hit target. A passive QLabel cannot open a preview.
        const QPixmap thumbnail =
            pixmap.scaled(UiZoom::s(280), UiZoom::s(210), Qt::KeepAspectRatio, Qt::SmoothTransformation);
        const QSize thumbnailSize = (QSizeF(thumbnail.size()) / thumbnail.devicePixelRatioF()).toSize();
        auto* preview = new QWidget;
        auto* row = new QHBoxLayout(preview);
        row->setContentsMargins(0, 0, 0, 0);
        row->addStretch(1);
        auto* open = new QPushButton(preview);
        open->setObjectName(QStringLiteral("agentUserImageOpen"));
        open->setAutoDefault(false);
        open->setFocusPolicy(Qt::StrongFocus);
        open->setFixedSize(thumbnailSize);
        open->setCursor(Qt::PointingHandCursor);
        UiPalette::setStyleSheet(open, QStringLiteral("background:transparent;border:0;padding:0;"));
        open->setToolTip(QStringLiteral("查看大图：%1").arg(QFileInfo(path).fileName()));
        open->setAccessibleName(QStringLiteral("查看图片 %1").arg(QFileInfo(path).fileName()));
        auto* image = new QLabel(open);
        image->setPixmap(thumbnail);
        image->setAlignment(Qt::AlignCenter);
        image->setGeometry(QRect(QPoint(), thumbnailSize));
        image->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(open);
        const QString id = QStringLiteral("local-image-%1").arg(++runtime_->noticeSerial);
        connect(open, &QPushButton::clicked, this, [this, open, path, id] {
            const QScreen* target = screen();
            const qreal dpr = target ? target->devicePixelRatio() : 1;
            const QSize viewport = target ? target->availableGeometry().size() : QSize(1200, 900);
            const QString session = runtime_->sessionId;
            const QPointer<AgentChatPanel> panel(this);
            // Reuse the ordinary bounded loader and zoom/pan dialog. Bind the
            // result to this retained message item, not its viewport visibility:
            // scrolling may hide a valid item while a large image is decoding.
            MessageImageLoader::instance().load(path, (QSizeF(viewport) * dpr).toSize(), open,
                [panel, session, id](const QPixmap& image) {
                    if (!panel || panel->sessionId() != session || !panel->runtime_->view->contains(id)) return;
                    auto* dialog = new ImagePreviewDialog(image, panel.data());
                    dialog->setAttribute(Qt::WA_DeleteOnClose);
                    dialog->exec();
                },
                [panel, session, id] {
                    if (panel && panel->sessionId() == session && panel->runtime_->view->contains(id))
                        panel->appendNotice(QStringLiteral("图片无法打开，文件可能已移动、删除或损坏。"), true);
                });
        });
        runtime_->view->addWidget(id, preview);
        recordMessageItem(messageId, id);
    }
}

void AgentChatPanel::appendUserVideos(const QString& messageId, const QStringList& paths) {
    for (const QString& path : paths) {
        if (!QFileInfo(path).isFile()) continue;
        auto* card = new QWidget;
        card->setFixedWidth(240);
        auto* layout = new QVBoxLayout(card);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(7);
        auto* preview = new QWidget(card);
        preview->setFixedSize(240, 135);
        auto* cover = new QLabel(preview);
        cover->setGeometry(0, 0, 240, 135);
        cover->setPixmap(
            QPixmap::fromImage(videoDraftImage({})).scaled(240, 135, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        MessageImageLoader::instance().load(path, QSize(480, 270), cover, [cover, path](const QPixmap& pixels) {
            cover->setPixmap(QPixmap::fromImage(videoDraftImage(pixels.toImage()))
                                 .scaled(240, 135, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        }, {}, true);
        auto* play = new QPushButton(preview);
        play->setObjectName(QStringLiteral("agentUserVideoPlay"));
        play->setAccessibleName(QStringLiteral("播放视频 %1").arg(QFileInfo(path).fileName()));
        play->setGeometry(96, 43, 48, 48);
        play->setCursor(Qt::PointingHandCursor);
        UiPalette::setStyleSheet(play,
            QStringLiteral("QPushButton{background:transparent;border:0;}"
                           "QPushButton:hover{background:rgba(255,255,255,45);border-radius:24px;}"));
        connect(play, &QPushButton::clicked, this, [this, path, paths] {
            if (openVideo_) openVideo_(path, paths);
        });
        layout->addWidget(preview);
        auto* name = new QLabel(QFileInfo(path).fileName(), card);
        UiZoom::setStyle(name, QStringLiteral("color:#171717;background:transparent;border:0;font-size: @metadata;"));
        name->setText(name->fontMetrics().elidedText(name->text(), Qt::ElideMiddle, 238));
        name->setToolTip(path);
        layout->addWidget(name);
        const QString id = QStringLiteral("local-video-%1").arg(++runtime_->noticeSerial);
        runtime_->view->addWidget(id, card);
        recordMessageItem(messageId, id);
    }
}

void AgentChatPanel::onSend() {
    // A fast next Send can arrive before the queued QuestionAsked callback.
    // Capture authoritative pending ownership before choosing send versus answer.
    if (runtime_->pendingQuestionId.isEmpty()) showQuestion(QString());
    // 正在等回答时，**先把这一句当答案送出去**。
    //
    // 提问的答案仍优先路由到该问题；一般发送和 Stop 始终是不同动作。
    if (!runtime_->pendingQuestionId.isEmpty()) {
        QString answer = runtime_->editor->toPlainText();
        answer.remove(QChar(0xFFFC));
        answer = answer.trimmed();
        if (answer.isEmpty()) {
            if (!composerFilePaths().isEmpty() || !composerImagePaths().isEmpty() || !composerVideoPaths().isEmpty())
                appendNotice(QStringLiteral("请直接输入文字回答，附件会保留在输入框中。"), false);
            return;
        }
        const QString questionId = runtime_->pendingQuestionId;
        // GUI 队列可能还没收到另一入口的回答/取消通知。失效答案不自动降级成
        // 新 prompt；保留草稿，下一次明确发送才按普通消息处理。
        const QString expiredNotice = QStringLiteral("这个问题已结束。输入内容已保留，可再次发送为新消息。");
        if (!reconcileQuestion()) {
            appendNotice(expiredNotice, false);
            return;
        }
        MaiQuestionRequest captured;
        for (const auto& pending : runtime_->controller->pendingQuestions())
            if (fromUtf8(pending.id) == questionId) captured = pending;
        if (!runtime_->controller->answerQuestion(questionId, answer)) {
            // 校验和提交之间仍可能发生结算；以核心当前状态判断，不能重复报
            // 同一个旧 questionId 的 NotFound，也不能吞掉真正的其它失败。
            if (!reconcileQuestion())
                appendNotice(expiredNotice, false);
            else
                appendNotice(runtime_->controller->lastError(), true);
            return;
        }
        // Consume text only. File/media markers and quoted context still
        // belong to the next ordinary message in the same composer.
        QTextDocument* document = runtime_->editor->document();
        QList<QPair<int, int>> textRanges;
        for (QTextBlock block = document->begin(); block.isValid(); block = block.next())
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const QTextFragment fragment = it.fragment();
                if (fragment.isValid() && !fragment.charFormat().isImageFormat())
                    textRanges.append(qMakePair(fragment.position(), fragment.length()));
            }
        QTextCursor cursor(document);
        cursor.beginEditBlock();
        for (auto it = textRanges.crbegin(); it != textRanges.crend(); ++it) {
            cursor.setPosition(it->first);
            cursor.setPosition(it->first + it->second, QTextCursor::KeepAnchor);
            cursor.removeSelectedText();
        }
        cursor.endEditBlock();
        if (composerFilePaths().isEmpty() && composerImagePaths().isEmpty() && composerVideoPaths().isEmpty())
            runtime_->editor->clear();
        const QString answerItem = fromUtf8(captured.partId) + QStringLiteral("-answer");
        runtime_->view->addItem(answerItem, MarkdownView::Style::Bubble, answer);
        recordMessageItem(fromUtf8(captured.messageId), answerItem);
        const QString questionItem = fromUtf8(captured.partId) + QStringLiteral("-question");
        runtime_->view->moveItemAfter(answerItem, questionItem);
        auto& items = runtime_->messageItems[fromUtf8(captured.messageId)];
        items.removeAll(answerItem);
        items.insert(items.indexOf(questionItem) + 1, answerItem);
        runtime_->questionTimeline[fromUtf8(captured.partId)] = QStringList{questionItem, answerItem};
        positionQuestionTranscript();
        clearQuestion();
        showQuestion(QString());
        runtime_->view->scrollToBottom();
        return;
    }

    if (runtime_->pendingMediaImports.value(runtime_->sessionId) > 0) {
        appendNotice(QStringLiteral("媒体还在导入，请稍候再发送。"), false);
        return;
    }
    QString text = runtime_->editor->toPlainText();
    text.remove(QChar(0xFFFC));
    text = text.trimmed();
    const QStringList imagePaths = composerImagePaths();
    const QStringList videoPaths = composerVideoPaths();
    const QStringList filePaths = composerFilePaths();
    if (text.isEmpty() && imagePaths.isEmpty() && videoPaths.isEmpty() && filePaths.isEmpty()) return;
    for (const QString& path : filePaths) {
        const QFileInfo file(path);
        if ((!file.isFile() && !file.isDir()) || !file.isReadable()) {
            appendNotice(QStringLiteral("附件已移动、删除或无法读取：%1。请移除或重新添加，输入内容已保留。")
                             .arg(file.fileName()), true);
            return;
        }
    }
    if (!filePaths.isEmpty()) {
        // Files and folders use the same local reference contract, without reading/uploading bodies.
        // JSON preserves path characters without shell syntax; existing tools and approvals still
        // decide whether and how the model can read a selected path.
        if (!text.isEmpty()) text += QStringLiteral("\n\n");
        text += QStringLiteral("本地文件和文件夹路径引用（尚未读取，请按需使用已有工具）：\n");
        QString references =
            QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(filePaths)).toJson(QJsonDocument::Compact));
        // The appendix names paths, not explicit skill selections. A JSON unicode escape keeps
        // literal dollars intact after parsing without exposing a $skill mention to the Core.
        references.replace(QLatin1Char('$'), QStringLiteral("\\u0024"));
        text += references;
    }
    if (!runtime_->modelConfigured) {
        emit modelConfigurationRequested();
        return;
    }
    if (!imagePaths.isEmpty()) {
        AgentController::SessionModelConfiguration configuration;
        if (runtime_->controller->sessionModelConfiguration(runtime_->sessionId, configuration)) {
            const auto info = maiCloudModelInfo(toUtf8(configuration.model));
            if (info && !info->supportsImages) {
                appendNotice(QStringLiteral("%1 仅支持文本，请先切换到支持图片的模型。")
                                 .arg(configuration.model),
                             true);
                return;
            }
        }
    }

    const QString quotedMessageId = runtime_->quotedMessageId;
    const QString turnId = fromUtf8(runtime_->controller->agent().activeTurnId(toUtf8(runtime_->sessionId)));
    // 发送时绑定当前轮次；此提交的 ID 不会被内部重试重建。核心同步受理并保存
    // 成功后才分离草稿，结束/停止窗口的拒绝不得降级为另一轮 Send。
    const QString requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const bool accepted =
        turnId.isEmpty()
            ? runtime_->controller->sendPrompt(runtime_->sessionId, text, imagePaths, videoPaths, quotedMessageId)
            : runtime_->controller->steerPrompt(runtime_->sessionId, turnId, requestId, text, imagePaths, videoPaths,
                                                quotedMessageId);
    if (!accepted) {
        appendNotice(runtime_->controller->lastError(), true);
        return;
    }
    for (const QString& path : imagePaths) runtime_->unsentImportedPaths.remove(path);
    for (const QString& path : videoPaths) runtime_->unsentImportedPaths.remove(path);
    clearQuote();
    runtime_->editor->clear();
    updateComposerPlaceholder();
    setRunning(true);
    if (turnId.isEmpty()) startPendingThinking();
    runtime_->view->scrollToBottom();
}

void AgentChatPanel::onClear() {
    cancelHistoryRead();
    const QString selected = runtime_->sessionId;
    const quint64 generation = runtime_->historyGeneration;
    auto* controller = runtime_->controller;
    const quint64 acceptedRevision = controller->storageEventRevision(selected);
    runtime_->historyReadInFlight = true;
    auto error = std::make_shared<MaiError>();
    controller->mutateOnWorker(
        this,
        [selected, acceptedRevision, error, controller](MaiAgent& agent) {
            const auto ownerTag = QCryptographicHash::hash(selected.toUtf8(), QCryptographicHash::Sha256).toHex().left(12);
            if (controller->storageEventRevision(selected) != acceptedRevision) {
                *error = {MaiErrorCode::Busy, "Conversation changed while clear was queued"};
                qInfo("creator_clear owner_tag=%s outcome=changed-before-execution", ownerTag.constData());
                return;
            }
            // Core still owns authorization and its atomic busy/clear check.
            // This revision guard protects observed queued changes; it is not
            // an expected-revision transaction across other processes/writers.
            const auto cleared = agent.submit(MaiClearMessages{toUtf8(selected)});
            if (!cleared) *error = cleared.error();
            qInfo("creator_clear owner_tag=%s outcome=%s", ownerTag.constData(),
                cleared ? "completed" : maiErrorCodeToString(error->code()));
        },
        [this, selected, generation, error] {
            if (runtime_->sessionId != selected || runtime_->historyGeneration != generation)
                return;
            runtime_->historyReadInFlight = false;
            if (*error) {
                appendNotice(error->code() == MaiErrorCode::Busy
                    ? QStringLiteral("会话仍在运行或等待期间已有变化，本次未清空。请确认当前状态后重试。")
                    : QStringLiteral("清空失败：%1").arg(fromUtf8(error->message())), true);
                if (!runtime_->queuedHistoryReads.isEmpty()) {
                    auto next = runtime_->queuedHistoryReads.takeFirst();
                    QTimer::singleShot(0, this, std::move(next));
                }
                return;
            }
            clearQuote();
            refreshCompactionNotice(nullptr);
            reloadFromStore();
        });
}

void AgentChatPanel::setRunning(bool running) {
    runtime_->running = running;
    runtime_->send->setText(QString());
    runtime_->send->setIcon(makeComposerActionIcon(false, UiPalette::resolveColor(QColor(QStringLiteral("#ffffff")))));
    runtime_->send->setToolTip(QStringLiteral("发送消息"));
    runtime_->send->setAccessibleName(runtime_->send->toolTip());
    UiPalette::setStyleSheet(runtime_->send,
        UiZoom::scaleQss(QStringLiteral("QPushButton#agentSendButton{background:%1;color:#ffffff;"
                                        "border:none;border-radius:18px;padding:0;}"
                                        "QPushButton#agentSendButton:hover{background:#171717;}"
                                        "QPushButton#agentSendButton:pressed{background:#171717;}"
                                        "QPushButton#agentSendButton:disabled{background:#d4d4d4;"
                                        "color:#f5f5f5;}")
                             .arg(kAccent)));
    runtime_->stop->setVisible(running);
    runtime_->editor->positionCornerAction();
    runtime_->hint->setEnabled(!running);
    runtime_->modelChip->setEnabled(!running && runtime_->modelConfigured);
    if (runtime_->moreButton) runtime_->moreButton->setEnabled(!running);
    if (runtime_->tasksButton) {
        if (runtime_->sessionId.isEmpty()) runtime_->tasksButton->forgetTasks();
        runtime_->tasksButton->setEnabled(!runtime_->sessionId.isEmpty());
        runtime_->tasksButton->setToolTip(runtime_->sessionId.isEmpty()
                                              ? QStringLiteral("请先选择或创建一个会话")
                                              : QStringLiteral("查看和管理当前会话的定时任务"));
    }
    if (running && runtime_->actionPanel) runtime_->actionPanel->hide();
    if (running) {
        runtime_->hint->setText(QStringLiteral("正在执行"));
    } else {
        updateApprovalPolicyUi();
    }
    updateWelcomeVisibility();
}

void AgentChatPanel::updateWelcomeVisibility() {
    if (!runtime_->welcomeView) return;
    const bool show = !runtime_->running && runtime_->pendingQuestionId.isEmpty() && runtime_->view->isEmpty();
    runtime_->welcomeView->setVisible(show);
    if (show) runtime_->welcomeView->raise();
}

void AgentChatPanel::scrollToBottom() {
    if (runtime_->view->isAtBottom()) runtime_->view->scrollToBottom();
}

void AgentChatPanel::refreshContextSize() {
    if (!runtime_->historyRead) {
        requestHistoryRead(0, {}, {}, [this] { refreshContextSize(); });
        return;
    }
    auto status = runtime_->controller->observedContextStatus(runtime_->sessionId);
    if (!status) status = runtime_->historyRead->context;
    refreshCompactionNotice(status ? &*status : nullptr);
    if (!status) {
        runtime_->contextSize->hide();
        if (runtime_->contextUsageBar) runtime_->contextUsageBar->hide();
        return;
    }
    const auto usage = presentAgentContextUsage(status->usage);
    QString text;
    int usagePercent = -1;
    switch (status->phase) {
        case MaiContextPhase::Preparing: text = QStringLiteral("准备上下文…"); break;
        case MaiContextPhase::Summarizing: text = QStringLiteral("正在整理对话…"); break;
        case MaiContextPhase::Deferred: text = QStringLiteral("对话整理暂缓"); break;
        case MaiContextPhase::Failed: text = QStringLiteral("对话整理未完成"); break;
        case MaiContextPhase::Interrupted: text = QStringLiteral("对话整理已中断"); break;
        case MaiContextPhase::Ready:
              if (status->error && !status->usage.samplingValid) text = QStringLiteral("上下文状态暂不可用");
              else {
                  usagePercent = usage.usedPercent.value_or(-1);
                  const auto tone = usagePercent >= 90 ? QStringLiteral("#c62828")
                                    : usagePercent >= 70 ? QStringLiteral("#737373")
                                                         : QStringLiteral("#171717");
                  text = QStringLiteral("<span style='color:#737373;'>%1</span>"
                                        "<span style='color:%2; font-weight:500;'>%3</span>")
                      .arg(status->historyIndexRecovery ? QStringLiteral("摘要不完整 · ")
                                                       : QStringLiteral("上下文 · "),
                           tone, usage.text.toHtmlEscaped());
              }
            break;
    }
    QStringList detail;
    detail << usage.detail;
    const auto estimate = status->phase == MaiContextPhase::Ready || status->phase == MaiContextPhase::Deferred
                            ? status->after : status->before;
    if (status->windowTokens != 0)
          detail << QStringLiteral("发送前预算保护：输入%1 %2 tokens / 窗口 %3；有效输入上限 %4。此计数不作为状态栏实际占用。")
            .arg(estimate.exact ? QStringLiteral("计数") : QStringLiteral("估算"))
            .arg(qulonglong(estimate.tokens)).arg(qulonglong(status->windowTokens))
            .arg(qulonglong(status->inputBudgetTokens));
    if (status->historyIndexRecovery)
        detail << QStringLiteral("语义摘要未完整生成，当前使用部分来源索引继续；遗漏内容须从原始记录回查。");
    else if (status->checkpointRevision != 0)
        detail << QStringLiteral("当前使用已保存的上下文窗口；原始消息仍可回查。");
    if (status->originalUserMessages != 0)
        detail << QStringLiteral("较早用户消息原文已纳入 %1 / %2 条；其余可从原始记录回查。")
            .arg(qulonglong(status->retainedUserMessages)).arg(qulonglong(status->originalUserMessages));
    if (status->requestBodyReduced) {
        text += text.isEmpty() ? QStringLiteral("请求已自动缩减") : QStringLiteral(" · 请求已缩减");
        detail << QStringLiteral("请求体超过供应商上限（已知上限约 %1 KB），本次发送省略了 %2 张图片、缩短了 %3 段长文本；"
                                 "原始消息、图片与工具输出均完整保留，可回查。")
            .arg(qulonglong(status->requestBodyLimitBytes / 1024))
            .arg(qulonglong(status->requestBodyOmittedImages))
            .arg(qulonglong(status->requestBodyTruncatedTexts));
    }
    if (status->error) detail << QStringLiteral("整理未完成，原始记录保留。");
    if (runtime_->contextUsageBar) {
        if (usagePercent >= 0) {
            UiPalette::setStyleSheet(runtime_->contextUsageBar, agentContextProgressStyle(usagePercent));
            runtime_->contextUsageBar->setValue(usagePercent);
            runtime_->contextUsageBar->show();
        } else {
            runtime_->contextUsageBar->hide();
        }
    }
    runtime_->contextSize->setText(text);
    runtime_->contextSize->setToolTip(detail.join(QLatin1Char('\n')));
    runtime_->contextSize->setVisible(!text.isEmpty());
}

void AgentChatPanel::refreshCompactionNotice(const MaiContextStatus* status) {
    const auto bodyKey = [](const MaiContextStatus* value) {
        if (!value || !value->requestBodyReduced) return QString();
        return QStringLiteral("%1/%2/%3").arg(qulonglong(value->requestBodyBytes))
            .arg(qulonglong(value->requestBodyOmittedImages))
            .arg(qulonglong(value->requestBodyTruncatedTexts));
    };
    if (runtime_->compactionNoticeSession != runtime_->sessionId || !status) {
        runtime_->compactionNoticeTimer->stop();
        runtime_->compactionNotice->hide();
        runtime_->compactionNoticeActive = false;
        runtime_->compactionNoticeSession = runtime_->sessionId;
        // 打开会话时已持久化的结果不是新事件，不重复提示。
        runtime_->bodyNoticeKey = bodyKey(status);
    }
    if (!status) return;
    if (const auto key = bodyKey(status); !key.isEmpty() && key != runtime_->bodyNoticeKey) {
        runtime_->bodyNoticeKey = key;
        QStringList parts;
        if (status->requestBodyOmittedImages != 0)
            parts << QStringLiteral("省略 %1 张图片").arg(qulonglong(status->requestBodyOmittedImages));
        if (status->requestBodyTruncatedTexts != 0)
            parts << QStringLiteral("缩短 %1 段长文本").arg(qulonglong(status->requestBodyTruncatedTexts));
        runtime_->compactionNotice->setText(
            QStringLiteral("请求体超过供应商上限，本次已%1后发送；原始记录完整保留。")
                .arg(parts.isEmpty() ? QStringLiteral("缩减内容") : parts.join(QStringLiteral("、"))));
        if (!runtime_->compactionNoticeActive) runtime_->compactionNoticeTimer->start();
        runtime_->compactionNotice->show();
        return;
    }
    if (status->phase == MaiContextPhase::Summarizing) {
        runtime_->compactionNoticeTimer->stop();
        runtime_->compactionNoticeActive = true;
        runtime_->compactionNotice->setText(QStringLiteral("正在压缩上下文，请稍候…"));
        runtime_->compactionNotice->show();
        return;
    }
    // 只有确实观察到本会话的压缩开始才宣布结果，冷历史/普通准备/复用不重复通知。
    if (!runtime_->compactionNoticeActive || status->phase == MaiContextPhase::Preparing) return;
    runtime_->compactionNoticeActive = false;
    switch (status->phase) {
        case MaiContextPhase::Ready:
            if (status->historyIndexRecovery)
                runtime_->compactionNotice->setText(QStringLiteral("摘要不完整，原始记录仍可回查。"));
            else {
                runtime_->compactionNotice->setText(QStringLiteral("上下文已压缩，原始记录仍可回查。"));
                runtime_->compactionNoticeTimer->start();
            }
            break;
        case MaiContextPhase::Deferred:
            runtime_->compactionNotice->setText(QStringLiteral("上下文压缩暂缓，原始记录未删除。"));
            break;
        case MaiContextPhase::Failed:
            runtime_->compactionNotice->setText(QStringLiteral("上下文压缩未完成，原始记录未删除。"));
            break;
        case MaiContextPhase::Interrupted:
            runtime_->compactionNotice->setText(QStringLiteral("上下文压缩已中断，原始记录未删除。"));
            break;
        default: return;
    }
    runtime_->compactionNotice->show();
}
