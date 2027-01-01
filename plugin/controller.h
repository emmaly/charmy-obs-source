// SPDX-License-Identifier: GPL-2.0-or-later
// The plugin between OBS, the window, and the connection. It lives on the UI
// thread, and every method is called there.
#pragma once

#include "core/activity.h"
#include "core/collections.h"
#include "core/permissions.h"
#include "core/report.h"
#include "core/run.h"
#include "plugin/connection.h"
#include "plugin/events.h"
#include "plugin/inventory.h"
#include "plugin/runner.h"

#include <obs-frontend-api.h>

#include <QObject>
#include <QPointer>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace charmy {

class Window;

class Controller final : public QObject {
public:
    struct Link {
        enum class Phase { None, Starting, Showing, Asking };
        std::uint64_t id = 0;
        Phase phase = Phase::None;
        std::string code;
        std::string host;       // of the page
        bool otherHost = false; // the page is not on the server
    };

    explicit Controller(std::filesystem::path folder);
    ~Controller() override;

    void openWindow();
    void shutdown() noexcept; // the first call does it all; nothing runs after

    // For the window.
    const Permissions &permissions() const { return perms_; }
    Connection::Info info() const;
    std::string serverHost() const;
    const std::string &statusText() const { return status_; }
    std::string errors() const; // every one that stands, a line each
    const std::string &saveError() const { return saveError_; }
    const Link &link() const { return link_; }
    const std::string &collection() const { return collectionId_; } // the plugin's ID, or ""
    const ResolvedInventory *inventory() const { return inventory_ ? &*inventory_ : nullptr; }
    const Activity &activity() const { return activity_; }
    // report is exactly what a report sent now would be, or nothing.
    std::optional<std::string> report() const;
    bool editable() const { return perms_.bound() && !collectionId_.empty(); }

    void connectPressed();
    void cancelPressed();
    void disconnectPressed();
    void serverChosen(const std::string &text);
    // What accepting would do, for the question.
    struct Question {
        std::string login;
        std::string host;
        std::string pageHost;     // when it is not the server's
        bool sameChannel = false; // discarding leaves OBS not connected
        bool resets = false;      // every permission will be Off
    };
    enum class Answer { Keep, Discard, Closed }; // Closed is no answer, and discards
    void answerLink(std::uint64_t link, Answer answer);

    bool setChoice(Row row, Choice choice);
    bool choose(Row row, const std::string &uuid, bool on);
    void setPaused(bool on);

private:
    static void onEvent(obs_frontend_event event, void *self);
    static void onHotkey(void *self, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed);
    template <class F> void post(F f); // from any thread

    void handle(obs_frontend_event event);
    void loadPermissions();
    void save();
    void finishedLoading();
    void startConnection();
    void loadHotkey();
    void observeCollections();
    void apply(const std::vector<CollectionTracker::Change> &changes);
    void settle();
    void ready();
    void notReady();
    void tick();
    void update(); // the inventory and the report, when anyone needs them
    void rebuild();
    std::optional<Inventory> collectNow();
    std::optional<Look> look();
    void startEvents();
    void drain(); // of OBS's signals
    void sync();  // after each change of what may be told
    void happened(Motion::Event event);
    void startRunner();
    void sendReport();
    void edited();
    void bind();
    void forgetBinding();
    void askAboutLink(std::uint64_t link, const std::string &channelId, const std::string &login);
    void endLink();
    void refresh(); // the window, soon
    bool watched() const;

    const std::filesystem::path folder_;
    Permissions perms_;
    bool saveBlocked_ = false;
    bool unsaved_ = false;
    unsigned unsavedTicks_ = 0;
    std::string saveError_;
    struct {
        std::string permissions; // reading them
        std::string connection;  // the saved one
        std::string unrevoked;   // one the server may still hold
        std::string link;
        std::string server;
    } errors_;
    Activity activity_;
    std::unique_ptr<Events> events_; // made before the runner, and gone after it
    std::unique_ptr<Runner> runner_; // made before the connection, and gone after it
    std::unique_ptr<Connection> connection_;
    std::string status_;
    Link link_;
    std::string askedChannel_; // whose link is Asking
    bool askedSame_ = false;

    std::uint64_t session_ = 0;
    std::atomic<std::uint64_t> live_{0}; // the network thread's, which knows sooner that one has ended
    std::string lastSent_; // in this session, since the last resume
    bool due_ = false;     // a report may have to go
    std::optional<std::chrono::steady_clock::time_point> sentAt_;

    CollectionTracker collections_;
    Watch watch_;
    bool ready_ = false;  // OBS has a whole scene collection
    bool changing_ = false; // OBS began to change it, and it has not been read since
    std::optional<std::chrono::steady_clock::time_point> rebuiltAt_;
    bool loaded_ = false; // OBS has finished loading
    bool over_ = false;
    bool refreshing_ = false; // a refresh is posted
    std::string collectionId_;
    std::optional<ResolvedInventory> inventory_;

    obs_hotkey_id hotkey_ = OBS_INVALID_HOTKEY_ID;
    QTimer timer_;
    QTimer activityTimer_; // while the list waits to be shown
    QPointer<Window> window_;
};

} // namespace charmy
