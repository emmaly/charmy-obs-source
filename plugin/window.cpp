// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/window.h"

#include "core/json.h"
#include "core/server.h"
#include "core/wire.h"
#include "plugin/guard.h"

#include <obs-module.h>

#include <QAbstractItemView>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QEvent>
#include <QFont>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace charmy {

namespace {

QString say(const char *key) { return QString::fromUtf8(obs_module_text(key)); }
QString say(const std::string &key) { return say(key.c_str()); }
QString plain(const std::string &s) { return QString::fromStdString(s); }

QLabel *label(const QString &text, QWidget *parent = nullptr) {
    auto *out = new QLabel(text, parent);
    out->setTextFormat(Qt::PlainText);
    out->setWordWrap(true);
    return out;
}

// Box tells a box that was closed from one that was answered, where Qt counts
// closing as a press of the escape button.
class Box final : public QMessageBox {
public:
    using QMessageBox::QMessageBox;
    bool closed = false;

protected:
    void closeEvent(QCloseEvent *event) override {
        closed = true;
        QMessageBox::closeEvent(event);
    }
};

// box is a question that shows its text as plain text.
Box *box(QWidget *parent, const QString &title, const QString &text) {
    auto *out = new Box(QMessageBox::Question, title, text, QMessageBox::NoButton, parent);
    out->setTextFormat(Qt::PlainText);
    out->setAttribute(Qt::WA_DeleteOnClose);
    return out;
}

QScrollArea *scrolled(QWidget *inner) {
    auto *out = new QScrollArea;
    out->setWidget(inner);
    out->setWidgetResizable(true);
    out->setFrameShape(QFrame::NoFrame);
    return out;
}

// Closed keeps a closed combo box from changing. A wheel meant for the page,
// an arrow, or a letter would pass through choices that allow more. Its popup
// is where a choice is made.
class Closed final : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        auto *combo = static_cast<QComboBox *>(watched);
        if (event->type() == QEvent::Wheel) {
            event->ignore(); // it goes to the page
            return true;
        }
        if (event->type() != QEvent::KeyPress) return QObject::eventFilter(watched, event);
        const auto *pressed = static_cast<QKeyEvent *>(event);
        const bool alt = (pressed->modifiers() & Qt::AltModifier) != 0;
        switch (pressed->key()) {
        case Qt::Key_Space:
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_F4:
            if (!pressed->isAutoRepeat()) combo->showPopup();
            return true;
        case Qt::Key_Down:
            if (alt) combo->showPopup();
            return true;
        case Qt::Key_Up:
        case Qt::Key_PageUp:
        case Qt::Key_PageDown:
        case Qt::Key_Home:
        case Qt::Key_End: return true;
        case Qt::Key_Tab:
        case Qt::Key_Backtab:
        case Qt::Key_Escape: return false;
        default: return !pressed->text().isEmpty(); // which would search the choices
        }
    }
};

// line is one entry of the activity, as plain text. Each arg is one call, so
// that a name with a %1 in it stays as it is.
QString line(const Activity::Entry &e) {
    const QLocale locale = QLocale::system();
    const QDateTime when = QDateTime::fromMSecsSinceEpoch(std::chrono::duration_cast<std::chrono::milliseconds>(e.time.time_since_epoch()).count());
    const QString time = locale.toString(when.date(), QLocale::ShortFormat) + " " + locale.toString(when.time(), QStringLiteral("HH:mm:ss"));
    QString what = say("Op." + std::string(operationLabelKey(e.op)));
    if (!e.name.empty()) what = say("Activity.Named").arg(what, plain(inQuotes(e.name)));
    const QString flow = e.flow.empty() ? say("Activity.NoFlow") : say("Activity.Flow").arg(plain(inQuotes(e.flow)));
    return say("Activity.Line").arg(time, flow, what, say("Result." + std::string(resultKey(e))));
}

bool filterRow(Row r) { return r == Row::SeeFilters || r == Row::Filters; }

} // namespace

// RowWidget is one permission row: its name, its choice, and its picker.
class RowWidget final : public QWidget {
public:
    RowWidget(Controller &controller, Row row, QObject *closed) : controller_(controller), row_(row) {
        const std::string rowKey(key(row));
        const QString name = say("Row." + rowKey);
        const QString section = say(isChange(row) ? "Change" : "See");
        auto *all = new QVBoxLayout(this);
        all->setContentsMargins(0, 4, 0, 4);

        auto *line = new QHBoxLayout;
        auto *title = label(name);
        choice_ = new QComboBox;
        choice_->setObjectName("choice." + plain(rowKey));
        choice_->setAccessibleName(section + ": " + name);
        choice_->addItem(say("Choice.Off"), static_cast<int>(Choice::Off));
        if (itemised(row)) {
            choice_->addItem(say("Choice.Chosen"), static_cast<int>(Choice::Chosen));
            choice_->addItem(say("Choice.All"), static_cast<int>(Choice::All));
        } else {
            choice_->addItem(say("Choice.On"), static_cast<int>(Choice::All));
        }
        choice_->setFocusPolicy(Qt::StrongFocus);
        choice_->installEventFilter(closed);
        line->addWidget(title, 1);
        line->addWidget(choice_);
        all->addLayout(line);

        if (!isChange(row)) {
            const QString help = say("Help." + rowKey);
            auto *shown = label(help);
            shown->setAccessibleName(" "); // a screen reader reads it once, with the choice
            all->addWidget(shown);
            choice_->setAccessibleDescription(help);
        }
        if (row == Row::StreamStart || row == Row::StreamStop) {
            const QString warning = say("Warning." + rowKey);
            all->addWidget(label(warning));
            choice_->setAccessibleDescription(warning);
        }
        if (itemised(row)) {
            everything_ = label(say("Note.Everything"));
            all->addWidget(everything_);
            list_ = new QListWidget;
            list_->setObjectName("items." + plain(rowKey));
            list_->setAccessibleName(section + ": " + name + ": " + say("Choice.Chosen"));
            list_->setSelectionMode(QAbstractItemView::SingleSelection);
            list_->setTextElideMode(Qt::ElideNone);
            list_->setMaximumHeight(180);
            all->addWidget(list_);
            empty_ = label(say("Note.NothingFits"));
            all->addWidget(empty_);
            connect(list_, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
                guarded("a tick", [&] { ticked(item); });
            });
        }
        // Only a choice in the popup counts. An index set another way, as an
        // assistive tool may, is put back. That waits for the event loop, since
        // the popup sets the index just before it says activated, and reads it
        // again for that.
        connect(choice_, &QComboBox::activated, this, [this](int index) { guarded("a choice", [&] { chose(index); }); });
        connect(choice_, &QComboBox::currentIndexChanged, this, slot("an index", [this] { refreshSoon(); }));
        refresh();
    }

    void refresh() {
        const Permissions &perms = controller_.permissions();
        if (collection_ != controller_.collection()) {
            collection_ = controller_.collection();
            choice_->hidePopup(); // it was opened on another scene collection
        }
        const Choice now = perms.choice(controller_.collection(), row_);
        const bool editable = itemised(row_) ? controller_.editable() : perms.bound();
        {
            const QSignalBlocker quiet(choice_);
            choice_->setCurrentIndex(choice_->findData(static_cast<int>(now)));
        }
        choice_->setEnabled(editable);
        if (!list_) return;
        everything_->setVisible(now == Choice::All);
        list_->setVisible(now == Choice::Chosen);
        list_->setEnabled(editable);
        if (now == Choice::Chosen) fill();
        empty_->setVisible(now == Choice::Chosen && shown_.empty());
    }

private:
    struct Entry {
        std::string uuid;
        std::string text;
        bool operator==(const Entry &) const = default;
    };

    static std::string describe(const Inventory::Item &item) {
        std::string kind;
        if (item.form == Inventory::Form::Scene) kind = obs_module_text("Kind.Scene");
        else if (item.form == Inventory::Form::Group) kind = obs_module_text("Kind.Group");
        else if (const char *shown = obs_source_get_display_name(item.kind.c_str())) kind = shown;
        else kind = item.kind;
        return wire::cleanName(item.name) + " (" + wire::cleanName(kind) + ")";
    }

    // fill lists the items that fit, and the chosen ones that are not here.
    void fill() {
        const std::set<std::string> chosen = controller_.permissions().chosen(controller_.collection(), row_);
        std::set<std::string> here;
        std::vector<Entry> want;
        if (const ResolvedInventory *inventory = controller_.inventory())
            for (const InventoryItem &item : inventory->items())
                if (fits(row_, item)) {
                    here.insert(item->uuid);
                    want.push_back({item->uuid, describe(*item)});
                }
        std::sort(want.begin(), want.end(), [](const Entry &a, const Entry &b) { return std::tie(a.text, a.uuid) < std::tie(b.text, b.uuid); });
        for (const std::string &uuid : chosen)
            if (!here.contains(uuid)) want.push_back({uuid, obs_module_text("Note.NotHere")});

        const QSignalBlocker quiet(list_);
        if (want != shown_) {
            // The current item is kept by its UUID. With its row kept, a space
            // pressed next would tick whatever had moved there.
            const QListWidgetItem *current = list_->currentItem();
            const QString at = current ? current->data(Qt::UserRole).toString() : QString();
            const int scroll = list_->verticalScrollBar()->value();
            list_->clear();
            QListWidgetItem *again = nullptr;
            for (const Entry &e : want) {
                auto *item = new QListWidgetItem(plain(e.text), list_);
                item->setData(Qt::UserRole, plain(e.uuid));
                item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
                if (!at.isEmpty() && plain(e.uuid) == at) again = item;
            }
            list_->setCurrentItem(again);
            list_->verticalScrollBar()->setValue(scroll);
            shown_ = std::move(want);
        }
        for (int i = 0; i < list_->count(); ++i) {
            QListWidgetItem *item = list_->item(i);
            const bool on = chosen.contains(shown_[static_cast<std::size_t>(i)].uuid);
            item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
        }
    }

    // refreshSoon is for use inside a widget's own signal.
    void refreshSoon() {
        QTimer::singleShot(0, this, slot("a refresh", [this] { refresh(); }));
    }

    void chose(int index) {
        const auto choice = static_cast<Choice>(choice_->itemData(index).toInt());
        // Not into a scene collection that came while the popup was open.
        if (collection_ != controller_.collection() || !controller_.setChoice(row_, choice)) refreshSoon();
    }

    void ticked(QListWidgetItem *item) {
        const bool on = item->checkState() == Qt::Checked;
        const bool here = collection_ == controller_.collection() && controller_.editable();
        if (here && controller_.choose(row_, item->data(Qt::UserRole).toString().toStdString(), on)) return;
        refreshSoon();
        if (!here) return;
        auto *problem = box(window(), say("Charmy"), say("Error.TooMany"));
        problem->setIcon(QMessageBox::Warning);
        problem->open();
    }

    Controller &controller_;
    const Row row_;
    std::string collection_; // the one shown
    QComboBox *choice_ = nullptr;
    QLabel *everything_ = nullptr;
    QListWidget *list_ = nullptr;
    QLabel *empty_ = nullptr;
    std::vector<Entry> shown_;
};

Window::Window(Controller &controller, QWidget *parent) : QDialog(parent), controller_(controller) {
    setObjectName("charmy");
    setWindowTitle(say("Charmy"));
    resize(640, 680);

    auto *all = new QVBoxLayout(this);
    status_ = label({});
    status_->setObjectName("status");
    all->addWidget(status_);
    error_ = label({});
    error_->setObjectName("error");
    all->addWidget(error_);
    saveError_ = label({});
    saveError_->setObjectName("saveError");
    all->addWidget(saveError_);

    auto *top = new QHBoxLayout;
    pause_ = new QPushButton;
    pause_->setObjectName("pause");
    pause_->setAutoDefault(false);
    connect(pause_, &QPushButton::clicked, this,
            slot("Pause", [this] { controller_.setPaused(!controller_.permissions().paused()); }));
    paused_ = label({});
    top->addWidget(pause_);
    top->addWidget(paused_, 1);
    all->addLayout(top);

    tabs_ = new QTabWidget;
    tabs_->addTab(scrolled(connectionPage()), say("Connection"));
    tabs_->addTab(scrolled(rowsPage(false)), say("See"));
    tabs_->addTab(scrolled(rowsPage(true)), say("Change"));
    tabs_->addTab(activityPage(), say("Activity"));
    tabs_->addTab(previewPage(), say("Preview"));
    connect(tabs_, &QTabWidget::currentChanged, this, slot("the tabs", [this] { showActivity(); }));
    all->addWidget(tabs_, 1);

    auto *close = new QPushButton(say("Close"));
    close->setAutoDefault(false);
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    all->addWidget(close, 0, Qt::AlignRight);
}

Window::~Window() = default;

QWidget *Window::connectionPage() {
    auto *page = new QWidget;
    auto *all = new QVBoxLayout(page);
    linked_ = label({});
    linked_->setObjectName("linked");
    all->addWidget(linked_);

    auto *buttons = new QHBoxLayout;
    const auto button = [&](const char *text, const char *name) {
        auto *b = new QPushButton(say(text));
        b->setObjectName(name);
        b->setAutoDefault(false);
        buttons->addWidget(b);
        return b;
    };
    connect_ = button("Connect", "connect");
    cancel_ = button("Cancel", "cancel");
    disconnect_ = button("Disconnect", "disconnect");
    buttons->addStretch(1);
    connect(connect_, &QPushButton::clicked, this, slot("Connect", [this] { controller_.connectPressed(); }));
    connect(cancel_, &QPushButton::clicked, this, slot("Cancel", [this] { controller_.cancelPressed(); }));
    connect(disconnect_, &QPushButton::clicked, this, slot("Disconnect", [this] { controller_.disconnectPressed(); }));
    all->addLayout(buttons);

    codeTitle_ = label(say("Link.Code"));
    code_ = label({});
    code_->setObjectName("code");
    QFont big = code_->font();
    big.setPointSize(big.pointSize() * 2);
    big.setStyleHint(QFont::Monospace);
    code_->setFont(big);
    code_->setAccessibleName(say("Link.Code"));
    code_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    codeNote_ = label({});
    codeNote_->setObjectName("codeNote");
    for (QLabel *l : {codeTitle_, code_, codeNote_}) all->addWidget(l);

    auto *line = new QHBoxLayout;
    auto *title = new QLabel(say("Server.Label"));
    server_ = new QLineEdit;
    server_->setObjectName("server");
    title->setBuddy(server_);
    auto *change = new QPushButton(say("Server.Change"));
    change->setObjectName("changeServer");
    change->setAutoDefault(false);
    connect(change, &QPushButton::clicked, this, slot("Change server", [this] { changeServer(); }));
    connect(server_, &QLineEdit::returnPressed, this, slot("the server address", [this] { changeServer(); }));
    line->addWidget(title);
    line->addWidget(server_, 1);
    line->addWidget(change);
    all->addLayout(line);
    all->addWidget(label(say("Server.Note")));
    all->addWidget(label(say("Note.Hotkey")));
    all->addStretch(1);
    return page;
}

QWidget *Window::rowsPage(bool change) {
    auto *page = new QWidget;
    auto *all = new QVBoxLayout(page);
    auto *locked = label(say("Note.Locked"));
    lockedNotes_.push_back(locked);
    all->addWidget(locked);
    all->addWidget(label(say(change ? "Note.Change" : "Note.See")));
    all->addWidget(label(say("Note.Holders")));
    all->addWidget(label(say("Note.Collection")));
    all->addWidget(label(say("Note.Everything")));
    auto *closed = new Closed(page);
    for (std::size_t i = 0; i < kRowCount; ++i) {
        const Row row = static_cast<Row>(i);
        if (isChange(row) != change) continue;
        auto *widget = new RowWidget(controller_, row, closed);
        rows_.push_back(widget);
        all->addWidget(widget);
        if (row == Row::SwitchScenes) all->addWidget(label(say("Note.Transitions")));
        if (row == Row::Show) all->addWidget(label(say("Note.Show")));
        if (row == Row::Text) all->addWidget(label(say("Note.Text")));
        if (row == Row::Transform) all->addWidget(label(say("Note.Opacity")));
        if (filterRow(row)) all->addWidget(label(say("Note.Filters")));
        if (row == Row::SeeOutputs || row == Row::Studio) all->addWidget(label(say("Note.OnOff")));
    }
    all->addStretch(1);
    return page;
}

QWidget *Window::activityPage() {
    auto *page = new QWidget;
    auto *all = new QVBoxLayout(page);
    all->addWidget(label(say("Activity.Note")));
    activity_ = new QListWidget;
    activity_->setObjectName("activity");
    activity_->setAccessibleName(say("Activity"));
    activity_->setAccessibleDescription(say("Activity.Note"));
    activity_->setSelectionMode(QAbstractItemView::SingleSelection);
    activity_->setTextElideMode(Qt::ElideNone);
    activity_->setWordWrap(true);
    activity_->setResizeMode(QListView::Adjust);
    all->addWidget(activity_, 1);
    noActivity_ = label(say("Activity.Empty"));
    all->addWidget(noActivity_);
    return page;
}

// showActivity only adds at the top and takes off the end, so the line the
// reader is on keeps its place in the view and stays selected. A reader who is
// on no line, at the top, is shown the newest.
void Window::showActivity() {
    if (!activity_->isVisible()) return;
    const Activity &activity = controller_.activity();
    const Activity::Update update = activity.since(shownActivity_);
    noActivity_->setVisible(activity.entries().empty());
    if (update.drop == 0 && update.fresh == 0) return;
    shownActivity_ = activity.added();
    const bool reading = activity_->currentItem() || activity_->verticalScrollBar()->value() > 0;
    const QListWidgetItem *top = reading ? activity_->itemAt(1, 1) : nullptr;

    const int kept = activity_->count() - static_cast<int>(update.drop);
    // Qt would select a neighbor of a line that goes.
    if (activity_->currentRow() >= kept) activity_->setCurrentItem(nullptr);
    while (activity_->count() > kept) {
        const std::unique_ptr<QListWidgetItem> gone(activity_->takeItem(activity_->count() - 1));
        if (gone.get() == top) top = nullptr;
    }
    QStringList lines;
    for (std::size_t i = 0; i < update.fresh; ++i) lines << line(activity.entries()[i]);
    activity_->insertItems(0, lines);
    if (top) activity_->scrollToItem(top, QAbstractItemView::PositionAtTop);
    else if (!reading) activity_->scrollToTop();
}

QWidget *Window::previewPage() {
    auto *page = new QWidget;
    auto *all = new QVBoxLayout(page);
    previewNote_ = label({});
    all->addWidget(previewNote_);
    preview_ = new QPlainTextEdit;
    preview_->setObjectName("preview");
    preview_->setReadOnly(true);
    preview_->setTabChangesFocus(true);
    preview_->setAccessibleName(say("Preview"));
    preview_->setLineWrapMode(QPlainTextEdit::NoWrap);
    all->addWidget(preview_, 1);
    all->addWidget(label(say("Preview.Hello")));
    all->addWidget(label(say("Preview.Events")));
    return page;
}

void Window::refresh() {
    const Permissions &perms = controller_.permissions();
    const Connection::Info info = controller_.info();
    const bool linked = !info.channelId.empty();
    const Controller::Link &link = controller_.link();
    const bool linking = link.phase != Controller::Link::Phase::None;

    const auto show = [](QLabel *l, const QString &text) {
        l->setText(text);
        l->setVisible(!text.isEmpty());
    };
    show(status_, plain(controller_.statusText()));
    show(error_, plain(controller_.errors()));
    show(saveError_, plain(controller_.saveError()));
    pause_->setText(say(perms.paused() ? "Resume" : "Pause"));
    paused_->setText(say(perms.paused() ? "Paused.On" : "Paused.Off"));

    const QString host = plain(controller_.serverHost());
    linked_->setText(linked ? say("Linked").arg(plain(info.login), host) : say("NotLinked"));
    if (shownServer_ != info.server) {
        shownServer_ = info.server;
        server_->setText(plain(info.server));
    }
    connect_->setEnabled(!linking);
    cancel_->setEnabled(linking);
    disconnect_->setEnabled(linked);
    const bool code = link.phase == Controller::Link::Phase::Showing;
    for (QLabel *l : {codeTitle_, code_}) l->setVisible(code);
    code_->setText(code ? plain(link.code) : QString());
    QString note;
    if (code) note = say("Link.Note").arg(plain(link.host));
    else if (link.phase == Controller::Link::Phase::Starting) note = say("Link.Starting");
    else if (link.phase == Controller::Link::Phase::Asking) note = say("Link.Asking");
    if (code && link.otherHost) note += "\n" + say("Link.OtherHost").arg(plain(link.host), host);
    show(codeNote_, note);

    const bool loading = !controller_.inventory() || controller_.inventory()->collection().empty();
    QString locked;
    if (!perms.bound()) locked = say("Note.Locked");
    else if (loading) locked = say("Note.Loading");
    else if (controller_.collection().empty()) locked = say("Note.NoCollection");
    for (QLabel *l : lockedNotes_) show(l, locked);
    for (RowWidget *row : rows_) row->refresh();

    const std::optional<std::string> report = controller_.report();
    if (report) previewNote_->setText(say("Preview.Note"));
    else if (!perms.bound()) previewNote_->setText(say("Preview.Unbound"));
    else if (perms.paused()) previewNote_->setText(say("Preview.Paused"));
    else previewNote_->setText(say(loading ? "Note.Loading" : "Preview.None"));
    const QString text = report ? plain(json::pretty(*report)) : QString();
    if (preview_->toPlainText() != text) {
        const int scroll = preview_->verticalScrollBar()->value();
        preview_->setPlainText(text);
        preview_->verticalScrollBar()->setValue(scroll);
    }
    showActivity();
}

void Window::changeServer() {
    const std::string wanted = server_->text().toStdString();
    const ServerResult parsed = parseServer(wanted);
    if (parsed.server && parsed.server->origin() == controller_.info().server) {
        server_->setText(plain(shownServer_));
        return controller_.serverChosen(wanted); // no change, but an earlier error is over
    }
    if (!parsed.server) return controller_.serverChosen(wanted); // which says what is wrong
    if (serverQuestion_) serverQuestion_->close();
    auto *q = box(this, say("Server.Title"), say("Server.Question").arg(plain(parsed.server->host())));
    auto *yes = q->addButton(say("Server.Change"), QMessageBox::AcceptRole);
    auto *no = q->addButton(say("Cancel"), QMessageBox::RejectRole);
    q->setObjectName("serverQuestion");
    q->setDefaultButton(no);
    q->setEscapeButton(no);
    connect(q, &QDialog::finished, this, slot("the server question", [this, q, yes, wanted] {
        if (q->clickedButton() == yes) controller_.serverChosen(wanted);
    }));
    serverQuestion_ = q;
    q->open();
}

void Window::ask(std::uint64_t link, const Controller::Question &question) {
    closeQuestion();
    QString text = say("Ask.Channel").arg(plain(question.login), plain(question.host));
    if (question.resets) text += "\n\n" + say("Ask.Resets");
    if (question.sameChannel) text += "\n\n" + say("Ask.SameChannel");
    if (!question.pageHost.empty()) text += "\n\n" + say("Link.OtherHost").arg(plain(question.pageHost), plain(question.host));
    auto *q = box(this, say("Ask.Title"), text);
    q->setObjectName("linkQuestion");
    if (question.resets) q->setIcon(QMessageBox::Warning);
    auto *keep = q->addButton(say("Connect"), QMessageBox::AcceptRole);
    auto *discard = q->addButton(say("Discard"), QMessageBox::RejectRole);
    q->setDefaultButton(discard);
    q->setEscapeButton(discard);
    // A click meant for the browser must not land on it.
    keep->setEnabled(false);
    QTimer::singleShot(1500, keep, slot("the question", [keep] { keep->setEnabled(true); }));
    connect(q, &QDialog::finished, this, slot("the question", [this, q, keep, link] {
        if (question_ != q) return; // closed from here
        question_.clear();
        auto answer = Controller::Answer::Discard;
        if (q->closed) answer = Controller::Answer::Closed;
        else if (q->clickedButton() == keep) answer = Controller::Answer::Keep;
        controller_.answerLink(link, answer);
    }));
    question_ = q;
    q->open();
}

void Window::closeQuestion() {
    if (QMessageBox *q = question_) {
        question_.clear();
        q->close();
    }
}

} // namespace charmy
