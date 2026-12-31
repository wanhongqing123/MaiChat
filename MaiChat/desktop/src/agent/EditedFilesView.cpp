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
#include <QPainter>
#include <QScrollBar>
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

// Keep line numbers outside the selectable text. The gutter follows the
// editor's visible blocks, including when the source is scrolled horizontally.
class PublishedSource final : public QPlainTextEdit {
public:
    struct Row { qint64 oldNumber, newNumber; char sign; };
    explicit PublishedSource(QWidget* parent) : QPlainTextEdit(parent), gutter_(new QWidget(this)) {
        gutter_->setObjectName("studioLineNumbers");
        gutter_->installEventFilter(this);
        connect(this,&QPlainTextEdit::updateRequest,gutter_,[this] { gutter_->update(); });
    }
    void setup(QList<Row> rows, bool patch) {
        rows_ = std::move(rows);
        patch_ = patch;
        qint64 maxNumber = 1;
        for (const auto& r : rows_) maxNumber = std::max({maxNumber,r.oldNumber,r.newNumber});
        digits_ = qMax(2,int(QString::number(maxNumber).size()));
        auto mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        mono.setFamilies({"Menlo","Consolas",mono.family()});
        mono.setStyleHint(QFont::TypeWriter);
        UiZoom::setFont(this,UiZoom::TextRole::Detail,mono);
        const bool dark = palette().color(QPalette::Base).lightness()<128;
        UiZoom::setStyle(this,QStringLiteral(
            "QPlainTextEdit{color:%1;background:%2;border:0;border-top:1px solid %3;}")
            .arg(dark?"#ebeff9":"#202838",dark?"#191e29":"#ffffff",dark?"#414b5f":"#dce3ee"));
        refresh();
    }
private:
    QWidget* gutter_;
    QList<Row> rows_;
    int digits_ = 2, column_ = 0;
    bool patch_ = false;

    void refresh() {
        const int space = fontMetrics().horizontalAdvance(QChar('0'));
        setTabStopDistance(4*space);
        column_ = digits_*space + UiZoom::s(18);
        setViewportMargins(patch_ ? 2*column_+UiZoom::s(22) : column_+UiZoom::s(8),UiZoom::s(4),0,0);
        document()->setDocumentMargin(0);
        setFixedHeight(qBound(1,blockCount(),16)*qCeil(QFontMetricsF(font()).height())+UiZoom::s(9)
                       +(horizontalScrollBar()->maximum()>0 ? horizontalScrollBar()->sizeHint().height() : 0));
    }
    void changeEvent(QEvent* event) override {
        QPlainTextEdit::changeEvent(event);
        if (event->type()==QEvent::FontChange && !rows_.isEmpty()) refresh();
    }
    void resizeEvent(QResizeEvent* e) override {
        QPlainTextEdit::resizeEvent(e);
        const auto view=viewport()->geometry();
        gutter_->setGeometry(0,view.top(),view.left(),view.height());
        if (!rows_.isEmpty()) refresh();
    }
    bool eventFilter(QObject* object,QEvent* e) override {
        if (object!=gutter_ || e->type()!=QEvent::Paint) return QPlainTextEdit::eventFilter(object,e);
        const bool dark = palette().color(QPalette::Base).lightness()<128;
        QPainter p(gutter_);
        p.setFont(font());
        const auto base = dark ? QColor("#222a39") : QColor("#f6f8fc");
        const auto ink = dark ? QColor("#b6c2d5") : QColor("#68758a");
        p.fillRect(gutter_->rect(),base);
        const int edge = patch_ ? 2*column_ : column_;
        p.fillRect(edge,0,gutter_->width()-edge,gutter_->height(),palette().base());
        for (auto block = firstVisibleBlock();block.isValid();block=block.next()) {
            const int i=block.blockNumber();
            const int top=qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
            if (top>=gutter_->height() || i>=rows_.size()) break;
            const auto& row=rows_.at(i);
            const int h=qRound(blockBoundingRect(block).height());
            const int y=top+fontMetrics().ascent();
            if (row.sign=='+' || row.sign=='-') {
                const bool plus = row.sign=='+';
                p.fillRect(0,top,gutter_->width(),h,plus ? QColor(dark?"#183b29":"#e2f4e6") :
                           QColor(dark?"#4f252a":"#ffe6e5"));
                p.setPen(plus ? QColor(dark?"#60d88a":"#147437") : QColor(dark?"#ff8d91":"#bd252c"));
                p.drawText(2*column_+UiZoom::s(6),y,plus ? "+" : "−");
            }
            p.setPen(ink);
            const auto number=[&](int end,qint64 n) {
                if (n<=0) return;
                const auto text=QString::number(n);
                p.drawText(end-UiZoom::s(9)-fontMetrics().horizontalAdvance(text),y,text);
            };
            if (patch_) number(column_,row.oldNumber);
            number(patch_ ? 2*column_ : column_,row.newNumber);
        }
        p.setPen(QColor(dark?"#414b5f":"#dce3ee"));
        for (int n=1;n<=(patch_?2:1);++n)
            p.drawLine(n*column_-1,0,n*column_-1,gutter_->height());
        return true;
    }
};

// FC1 whole files are literal snapshots, even when their text looks like a hunk.
QPlainTextEdit* sourceView(QWidget* parent,const Change& file,bool published,int& added,int& removed) {
    auto* snapshot=published ? new PublishedSource(parent) : nullptr;
    QPlainTextEdit* code=snapshot ? snapshot : new QPlainTextEdit(parent);
    QList<PublishedSource::Row> numbers;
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
            numbers.append({0,after++,' '});
            lines<<line;
            colors<<' ';
            continue;
        }
        const auto match=hunk.match(line);
        if (match.hasMatch()) {
            const auto start=match.captured(2).toLongLong();
            if (!published && start>after) {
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
            numbers.append({0,0,' '});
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
        if (published) numbers.append({sign=='+'?0:before,sign=='-'?0:after,sign});
        if (sign=='+') ++added;
        if (sign=='-') ++removed;
        if (sign!='-' && after<INT_MAX) ++after;
        if (sign!='+' && before<INT_MAX) ++before;
        if (published) lines<<line;
        else lines<<QString("%1 %2 ").arg(numbered?QString::number(n):QString(),5).arg(QChar::fromLatin1(sign))+line;
        colors<<sign;
    }
    const bool dark=code->palette().color(QPalette::Base).lightness()<128;
    code->setPlainText(raw ? file.diff : lines.join('\n'));
    if (snapshot) snapshot->setup(std::move(numbers),!raw);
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
    if (!published) code->setFixedHeight(qBound(2,int(lines.size()),15)*code->fontMetrics().lineSpacing()+UiZoom::s(25));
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
