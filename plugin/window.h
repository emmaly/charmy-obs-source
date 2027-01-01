// SPDX-License-Identifier: GPL-2.0-or-later
// Tools > Charmy. All text from outside is shown as plain text.
#pragma once

#include "plugin/controller.h"

#include <QDialog>
#include <QPointer>

#include <cstdint>
#include <memory>
#include <vector>

class QLabel;
class QLineEdit;
class QListWidget;
class QMessageBox;
class QPlainTextEdit;
class QPushButton;
class QTabWidget;
class QWidget;

namespace charmy {

class RowWidget;

class Window final : public QDialog {
public:
    Window(Controller &controller, QWidget *parent);
    ~Window() override;

    void refresh();
    void showActivity(); // nothing while it cannot be seen
    // ask asks whether to keep a link. Discard is the default.
    void ask(std::uint64_t link, const Controller::Question &question);
    void closeQuestion();

private:
    QWidget *connectionPage();
    QWidget *rowsPage(bool change);
    QWidget *activityPage();
    QWidget *previewPage();
    void changeServer();

    Controller &controller_;
    QLabel *status_ = nullptr;
    QLabel *error_ = nullptr;
    QLabel *saveError_ = nullptr;
    QPushButton *pause_ = nullptr;
    QLabel *paused_ = nullptr;
    QTabWidget *tabs_ = nullptr;

    QLabel *linked_ = nullptr;
    QLineEdit *server_ = nullptr;
    std::string shownServer_;
    QPushButton *connect_ = nullptr;
    QPushButton *cancel_ = nullptr;
    QPushButton *disconnect_ = nullptr;
    QLabel *codeTitle_ = nullptr;
    QLabel *code_ = nullptr;
    QLabel *codeNote_ = nullptr;

    std::vector<QLabel *> lockedNotes_;
    std::vector<RowWidget *> rows_;
    QLabel *previewNote_ = nullptr;
    QPlainTextEdit *preview_ = nullptr;
    QListWidget *activity_ = nullptr;
    QLabel *noActivity_ = nullptr;
    std::uint64_t shownActivity_ = 0; // Activity's added, when it was last shown
    QPointer<QMessageBox> question_;
    QPointer<QMessageBox> serverQuestion_;
};

} // namespace charmy
