#include "agent/EditedFilesView.h"
#include "ui/UiZoom.h"
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QHBoxLayout>
#include <climits>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QTextBlock>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
struct Change {
    QString path;
    QString diff;
    QString type;
};
QList<Change> changes(const QString& raw) {
    if (raw.size()>512*1024) return {};
    const auto doc=QJsonDocument::fromJson(raw.toUtf8());
    const auto object=doc.object();
    const auto source=object.value("changes");
    QList<Change> files;
    auto add=[&](QString path,const QJsonObject& item) {
        const auto kind=item["kind"].toObject();
        QString type=kind["type"].toString(item["type"].toString(item["kind"].toString()));
        auto patch=item["diff"].toString(item["unified_diff"].toString(item["content"].toString()));
        if (!path.isEmpty() && !patch.isEmpty()) files.append({path,patch,type});
    };
    if (doc.isArray() || source.isArray()) {
        const auto list=doc.isArray()?doc.array():source.toArray();
        for (auto v:list) add(v.toObject()["path"].toString(),v.toObject());
    } else if (doc.isObject()) {
        const auto entries=source.isObject()?source.toObject():object;
        for (auto it=entries.begin();it!=entries.end();++it) add(it.key(),it.value().toObject());
        if (files.isEmpty()) add(object["path"].toString(),object);
    }
    if (!files.isEmpty()) return files;
    // Also accept the original apply_patch format, including multiple files.
    const auto patch=object["patch"].toString(object["input"].toString(raw));
    if (!patch.trimmed().startsWith("*** Begin Patch")) return {};
    static const QRegularExpression header(R"(^\*\*\* (?:Update|Add|Delete) File: (.+)$)");
    for (const auto& line:patch.split('\n')) {
        const auto match=header.match(line);
        if (match.hasMatch()) files.append({match.captured(1),{},{}});
        else if (!files.isEmpty() && !line.startsWith("*** ")) files.last().diff+=line+"\n";
    }
    return files;
}

// FC1 whole files are literal snapshots, even when their text looks like a hunk.
QPlainTextEdit* sourceView(QWidget* parent,const Change& file,bool published,int& added,int& removed) {
    auto* code=new QPlainTextEdit(parent);
    code->setObjectName("editedFileDiff");
    code->setReadOnly(true);
    code->setFrameShape(QFrame::NoFrame);
    code->setLineWrapMode(QPlainTextEdit::NoWrap);
    code->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    QStringList lines;
    QList<char> colors;
    qint64 before=1,after=1;
    const bool raw=published && (file.type=="add" || file.type=="delete");
    bool numbered=file.type=="add"||file.type=="delete";
    static const QRegularExpression hunk(R"(^@@ -(\d{1,10})(?:,\d+)? \+(\d{1,10})(?:,\d+)? @@)");
    auto source=file.diff.split('\n');
    if (!source.isEmpty() && source.last().isEmpty()) source.removeLast();
    for (auto line:source) {
        if (line.endsWith('\r')) line.chop(1);
        if (raw) {
            lines<<QString("%1   ").arg(after++,5)+line;
            colors<<' ';
            continue;
        }
        const auto match=hunk.match(line);
        if (match.hasMatch()) {
            const auto start=match.captured(2).toLongLong();
            if (start>after) {
                lines<<QObject::tr("    …  %1 行未修改").arg(start-after);
                colors<<'@';
            }
            before=match.captured(1).toLongLong();
            after=start;
            numbered=true;
            continue;
        }
        if (!numbered && (line.startsWith("--- ")||line.startsWith("+++ "))) continue;
        if (published && (!numbered || line.isEmpty() || !QStringLiteral(" +-").contains(line.front()))) {
            lines<<line; colors<<' '; continue;
        }
        char sign=' ';
        if (file.type=="add" || file.type=="delete") sign=file.type=="add"?'+':'-';
        else if (line.startsWith('+')||line.startsWith('-')||line.startsWith(' ')) {
            sign=line.front().toLatin1();
            line.remove(0,1);
        } else if (line.startsWith("@@")) {
            colors<<'@';lines<<line;continue;
        }
        const auto n=sign=='-'?before:after;
        if (sign=='+') ++added;
        if (sign=='-') ++removed;
        if (sign!='-' && after<INT_MAX) ++after;
        if (sign!='+' && before<INT_MAX) ++before;
        lines<<QString("%1 %2 ").arg(numbered?QString::number(n):QString(),5).arg(QChar::fromLatin1(sign))+line;
        colors<<sign;
    }
    const bool dark=code->palette().color(QPalette::Base).lightness()<128;
    code->setPlainText(lines.join('\n'));
    QList<QTextEdit::ExtraSelection> highlights;

    auto block=code->document()->firstBlock();
    for (auto sign:colors) {
        if (sign!=' ') {
            QTextEdit::ExtraSelection sel;
            sel.cursor=QTextCursor(block);
            sel.format.setProperty(QTextFormat::FullWidthSelection,true);
            const QColor bg=sign=='+'?QColor(dark?"#183b29":"#e2f4e6"):
                sign=='-'?QColor(dark?"#4f252a":"#ffe6e5"):code->palette().color(QPalette::AlternateBase);
            sel.format.setBackground(bg);
            highlights.append(sel);
        }
        block=block.next();
    }
    code->setExtraSelections(highlights);
    code->setFixedHeight(qBound(2,int(lines.size()),15)*code->fontMetrics().lineSpacing()+UiZoom::s(25));
    return code;
}

void addFile(QVBoxLayout* layout,const Change& file) {
    auto* parent=layout->parentWidget();
    auto* head=new QToolButton(parent);
    head->setObjectName("editedFileHeader");
    head->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    head->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    head->setArrowType(Qt::DownArrow);
    head->setCheckable(true);
    head->setChecked(true);
    head->setAutoRaise(true);
    int added=0,removed=0;
    auto* code=sourceView(parent,file,false,added,removed);
    const bool dark=code->palette().color(QPalette::Base).lightness()<128;
    const auto name=QString(file.path).replace('\\','/').section('/',-1);
    head->setText(QString(name).replace('&',"&&"));
    head->setStyleSheet("QToolButton {text-align:left;border:0;background:transparent;}");
    // A tool may be stretched to the full message viewport. Keep each
    // filename/count line attached to the first code line at every height.
    auto* header=new QWidget(parent);
    header->setFixedHeight(qMax(UiZoom::s(32), head->sizeHint().height()));
    auto* summary=new QHBoxLayout(header);
    summary->setContentsMargins(0,0,UiZoom::s(6),0);
    auto* plus=new QLabel(QString("+%1").arg(added),parent);
    auto* minus=new QLabel(QString("−%1").arg(removed),parent);
    plus->setObjectName("editedLinesAdded");
    minus->setObjectName("editedLinesRemoved");
    plus->setStyleSheet(dark?"color:#60d88a":"color:#147437");
    minus->setStyleSheet(dark?"color:#ff8d91":"color:#bd252c");
    summary->addWidget(head,1);
    summary->addWidget(plus);
    summary->addWidget(minus);
    head->setToolTip(file.path.toHtmlEscaped());
    QObject::connect(head,&QToolButton::toggled,code,[head,code](bool shown){
        head->setArrowType(shown?Qt::DownArrow:Qt::RightArrow);
        code->setVisible(shown);
    });
    layout->addWidget(header);
    layout->addWidget(code);
}
}
bool EditedFilesView::supports(const QString& name) {
    return name=="fileChange" || name=="apply_patch" || name==QStringLiteral("文件修改");
}
QWidget* EditedFilesView::create(const QString& input,QWidget* parent) {
    const auto edits=changes(input);
    // Fall back to the selectable, paged original for unusually large batches.
    if (edits.isEmpty() || edits.size()>32 || input.count('\n')>5000) return nullptr;
    auto* panel=new QWidget(parent);
    panel->setObjectName("editedFiles");
    panel->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Maximum);
    auto* layout=new QVBoxLayout(panel);
    layout->setContentsMargins(0,0,0,0);
    layout->setSpacing(UiZoom::s(3));
    layout->setAlignment(Qt::AlignTop);
    for(const auto& edit:edits) addFile(layout,edit);
    return panel;
}

QWidget* EditedFilesView::published(const QString& action,const QString& content,QWidget* parent) {
    int added=0,removed=0;
    return sourceView(parent,{{},content,action},true,added,removed);
}
