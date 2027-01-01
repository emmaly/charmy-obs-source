// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/controller.h"

#include "core/file.h"
#include "core/server.h"
#include "plugin/guard.h"
#include "plugin/secret.h"
#include "plugin/window.h"

#include <obs-module.h>
#include <util/config-file.h>

#include <QDesktopServices>
#include <QMainWindow>
#include <QMetaObject>
#include <QUrl>

#include <functional>
#include <set>
#include <utility>

namespace charmy {

namespace {

using std::chrono::steady_clock;

constexpr const char *kHotkey = "charmy.pause";
constexpr std::chrono::milliseconds kTick{1000};
constexpr std::chrono::milliseconds kReportEvery{1000};
constexpr std::chrono::milliseconds kActivityEvery{250};
constexpr std::chrono::milliseconds kRebuildEvery{200}; // for what was raised

struct Bfree {
    void operator()(void *p) const { bfree(p); }
};

std::string currentCollection() {
    const std::unique_ptr<char, Bfree> name(obs_frontend_get_current_scene_collection());
    return name ? name.get() : "";
}

std::set<std::string> collectionNames() {
    const std::unique_ptr<char *, Bfree> names(obs_frontend_get_scene_collections());
    std::set<std::string> out;
    for (char **n = names.get(); n && *n; ++n) out.insert(*n);
    return out;
}

std::string say(const char *key) { return obs_module_text(key); }

// openPage opens a page the connection has checked, and checks it again.
bool openPage(const std::string &url, const std::string &origin) {
    const ServerResult server = parseServer(origin);
    if (!server.server || !linkPageHost(url, server.server->loopback())) return false;
    const QUrl parsed(QString::fromStdString(url), QUrl::StrictMode);
    if (!parsed.isValid() || (parsed.scheme() != "https" && parsed.scheme() != "http")) return false;
    return QDesktopServices::openUrl(parsed);
}

} // namespace

template <class F> void Controller::post(F f) {
    QMetaObject::invokeMethod(
        this,
        [this, f = std::move(f)] {
            if (!over_) guarded("a queued call", f);
        },
        Qt::QueuedConnection);
}

Controller::Controller(std::filesystem::path folder) : folder_(std::move(folder)) {
    loadPermissions();
    std::set<std::string> known;
    for (const auto &c : perms_.collections()) known.insert(c.name);
    collections_ = CollectionTracker(std::move(known));

    timer_.setInterval(kTick);
    connect(&timer_, &QTimer::timeout, this, slot("the timer", [this] { tick(); }));
    activityTimer_.setSingleShot(true);
    activityTimer_.setInterval(kActivityEvery);
    connect(&activityTimer_, &QTimer::timeout, this, slot("the activity list", [this] {
        if (watched()) window_->showActivity();
    }));
    // Last, since nothing after may throw.
    hotkey_ = obs_hotkey_register_frontend(kHotkey, obs_module_text("Hotkey.Pause"), onHotkey, this);
    obs_frontend_add_event_callback(onEvent, this);
    obs_frontend_add_tools_menu_item(
        obs_module_text("Charmy"),
        [](void *self) { guarded("the Tools menu", [self] { static_cast<Controller *>(self)->openWindow(); }); }, this);
}

Controller::~Controller() { shutdown(); }

void Controller::shutdown() noexcept {
    if (std::exchange(over_, true)) return;
    if (events_) events_->stop();
    timer_.stop();
    activityTimer_.stop();
    ready_ = false;
    if (runner_) runner_->stop();
    watch_.stop();
    inventory_.reset();
    if (unsaved_) guarded("the last save", [this] { save(); });
    guarded("closing the window", [this] { delete window_.data(); });
    // The network thread only posts here, so it never waits for this one.
    if (connection_) guarded("ending the connection", [this] { connection_->stop(); });
    obs_hotkey_unregister(hotkey_);
    obs_frontend_remove_event_callback(onEvent, this);
}

bool Controller::watched() const { return window_ && window_->isVisible(); }

void Controller::openWindow() {
    if (over_) return;
    if (!window_) window_ = new Window(*this, static_cast<QMainWindow *>(obs_frontend_get_main_window()));
    window_->show();
    window_->raise();
    window_->activateWindow();
    update();
    window_->refresh();
}

// refresh is never done at once: a change comes from inside a widget's own
// signal, which may not have its list rebuilt under it.
void Controller::refresh() {
    if (refreshing_ || !watched()) return;
    refreshing_ = guarded("queueing a refresh", [this] {
        post([this] {
            refreshing_ = false;
            if (watched()) window_->refresh();
        });
    });
}

std::string Controller::errors() const {
    std::string out;
    for (const std::string *e : {&errors_.permissions, &errors_.connection, &errors_.unrevoked, &errors_.link, &errors_.server}) {
        if (e->empty()) continue;
        if (!out.empty()) out += '\n';
        out += *e;
    }
    return out;
}

// Files

void Controller::loadPermissions() {
    const std::filesystem::path path = folder_ / "permissions.json";
    const FileRead file = readFile(path, kMaxPermissionsBytes);
    if (file.missing) return;
    std::string why = file.error;
    if (why.empty()) {
        LoadResult loaded = Permissions::load(file.bytes);
        why = loaded.error;
        perms_ = std::move(loaded.permissions);
    }
    if (why.empty()) return;
    // The file may have said paused, so nothing goes until a Resume.
    perms_.setPaused(true);
    blog(LOG_WARNING, "[charmy-obs] the permissions could not be read (%s), so everything is off and paused", why.c_str());
    errors_.permissions = say("Error.BadPermissions");
    // A file that another program has open may be a good one, so it stays.
    if (const std::string kept = file.busy ? file.error : keepBadFileAside(path); !kept.empty()) {
        blog(LOG_WARNING, "[charmy-obs] the permissions file could not be moved aside (%s)", kept.c_str());
        errors_.permissions = say("Error.Unreadable");
        saveBlocked_ = true;
        saveError_ = say(file.busy ? "Error.SaveBusy" : "Error.SaveBlocked");
    }
    save(); // the next start finds no bad file, and must be paused too
}

void Controller::save() {
    if (saveBlocked_) return;
    unsaved_ = true; // until it is
    const std::string why = writeFileAtomic(folder_ / "permissions.json", perms_.save());
    if (why.empty()) {
        unsaved_ = false;
        saveError_.clear();
        return;
    }
    if (saveError_.empty()) blog(LOG_WARNING, "[charmy-obs] the permissions could not be saved (%s)", why.c_str());
    saveError_ = say("Error.Save");
}

// OBS

void Controller::onEvent(obs_frontend_event event, void *data) {
    Controller *self = static_cast<Controller *>(data);
    if (self->over_) return;
    if (event == OBS_FRONTEND_EVENT_EXIT) return self->shutdown();
    if (self->events_) self->events_->frontend(event); // before anything else changes
    guarded("an OBS event", [&] { self->handle(event); });
    // Also when that threw: an event the runner missed would leave it wrong
    // about an output.
    if (self->runner_) guarded("an OBS event for commands", [&] { self->runner_->event(event, self->ready_); });
}

void Controller::handle(obs_frontend_event event) {
    if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) return finishedLoading();
    if (!loaded_) return;
    switch (event) {
    // Only for what is told: a change that OBS then gives up has no CHANGED. The
    // next rebuild then finds the collection as it was.
    case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
        changing_ = true;
        Watch::mark();
        if (events_) events_->anew(true); // the outputs are of no collection
        break;
    case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
        ready_ = false;                   // so that nothing of it is read again
        happened(Motion::Event::Cleanup); // first, since the rest may fail
        notReady();
        settle(); // what came before this change
        break;
    case OBS_FRONTEND_EVENT_SCENE_COLLECTION_LIST_CHANGED:
        observeCollections();
        break;
    case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
        observeCollections();
        ready();
        break;
    case OBS_FRONTEND_EVENT_SCENE_COLLECTION_RENAMED:
        apply(collections_.renamed(collectionNames(), currentCollection()));
        Watch::mark();
        break;
    case OBS_FRONTEND_EVENT_PROFILE_CHANGED: loadHotkey(); break;
    case OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED:
    case OBS_FRONTEND_EVENT_TRANSITION_LIST_CHANGED: Watch::mark(); break;
    default: break;
    }
}

void Controller::onHotkey(void *data, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
    if (!pressed) return;
    Controller *self = static_cast<Controller *>(data);
    guarded("the hotkey", [self] {
        self->post([self] {
            self->setPaused(!self->perms_.paused());
            // No one may be looking, and it would not outlive a restart.
            if (!self->saveError_.empty()) self->openWindow();
        });
    });
}

// OBS keeps a plugin's hotkeys in the profile, and leaves reading them back to
// the plugin.
void Controller::loadHotkey() {
    const char *saved = config_get_string(obs_frontend_get_profile_config(), "Hotkeys", kHotkey);
    const OBSDataAutoRelease data = saved ? obs_data_create_from_json(saved) : nullptr;
    const OBSDataArrayAutoRelease bindings = data ? obs_data_get_array(data, "bindings") : nullptr;
    obs_hotkey_load(hotkey_, bindings);
}

void Controller::finishedLoading() {
    if (std::exchange(loaded_, true)) return;
    observeCollections();
    settle();
    loadHotkey();
    watch_.start();
    const bool started = guarded("starting the connection", [this] { startConnection(); });
    ready();
    timer_.start();
    if (!started) errors_.connection = say("Error.CannotConnect");
    refresh();
}

void Controller::observeCollections() {
    collections_.observed(collectionNames(), currentCollection());
    post([this] { settle(); });
}

void Controller::settle() { apply(collections_.settle()); }

void Controller::apply(const std::vector<CollectionTracker::Change> &changes) {
    if (changes.empty()) return;
    for (const auto &c : changes) {
        if (c.to.empty()) perms_.collectionRemoved(c.from);
        else perms_.collectionRenamed(c.from, c.to);
    }
    save();
    refresh();
}

void Controller::ready() {
    ready_ = true;
    Watch::mark(); // for the next tick, when a rename has been told of
}

// notReady lets go of everything about the scene collection.
void Controller::notReady() {
    ready_ = false;
    watch_.forgetScenes();
    inventory_.reset();
    collectionId_.clear();
    sync();
    refresh();
}

void Controller::tick() {
    settle();
    // Not each time, since a save may wait 100 ms on Windows for a file in use.
    if (unsaved_ && ++unsavedTicks_ % 5 == 0) {
        save();
        refresh();
    }
    update();
}

void Controller::update() {
    if (!ready_ || (session_ == 0 && !watched())) return; // the mark stays for later
    if (Watch::take()) rebuild();
    sendReport();
}

// collectNow gives nothing while OBS is between two collections, when its name
// is ahead of its sources.
std::optional<Inventory> Controller::collectNow() {
    const std::string name = currentCollection();
    std::optional<Inventory> now;
    if (!name.empty() && name == collections_.current()) guarded("collecting", [&] { now = collect(name, watch_); });
    return now;
}

// look is for one command, and nothing of it is kept.
std::optional<Look> Controller::look() {
    auto now = collectNow();
    if (!now) return std::nullopt;
    Look out{resolve(std::move(*now)), {}, {}, {}, obs_frontend_preview_program_mode_active()};
    if (const std::string *id = perms_.knownCollection(out.inventory.collection())) out.collection = *id;
    out.program = takeUuid(obs_frontend_get_current_scene());
    if (out.studio) out.preview = takeUuid(obs_frontend_get_current_preview_scene());
    return out;
}

void Controller::rebuild() {
    rebuiltAt_ = steady_clock::now();
    auto now = collectNow();
    if (!now) return Watch::mark();
    const std::string name = now->collection;
    inventory_ = resolve(std::move(*now));
    collectionId_.clear();
    if (perms_.bound()) {
        const std::size_t before = perms_.collections().size();
        collectionId_ = perms_.collectionId(name);
        if (perms_.collections().size() != before) save();
    }
    changing_ = false;
    sync();
    due_ = true;
    refresh();
}

// Events

void Controller::startEvents() {
    Events::Host host;
    host.post = [this] { post([this] { drain(); }); };
    host.drain = [this] { drain(); };
    host.now = [this]() -> Watcher::Now {
        const bool connected = !over_ && session_ != 0 && session_ == live_;
        const bool whole = ready_ && !changing_ && inventory_ && !collectionId_.empty();
        return {perms_, connected, whole ? &*inventory_ : nullptr, collectionId_};
    };
    host.send = [this](const wire::Event &event) {
        if (auto frame = wire::event(event)) (void)connection_->sendEvent(session_, std::move(*frame));
    };
    events_ = std::make_unique<Events>(std::move(host));
}

// drain makes a stale inventory anew first, since what was raised may be about
// what is new. It does so at most every kRebuildEvery, and what was raised waits.
void Controller::drain() {
    if (!events_) return;
    if (session_ != 0 && ready_ && !changing_ && inventory_ && Watch::marked()) {
        const auto since = steady_clock::now() - rebuiltAt_.value_or(steady_clock::time_point{});
        if (rebuiltAt_ && since < kRebuildEvery)
            return events_->later(std::chrono::ceil<std::chrono::milliseconds>(kRebuildEvery - since));
        guarded("reading OBS for events", [this] { update(); });
    }
    events_->drain();
}

void Controller::sync() {
    if (events_) events_->sync();
}

void Controller::happened(Motion::Event event) {
    if (runner_) runner_->happened(event);
    if (events_) events_->happened(event);
}

// The connection

void Controller::startRunner() {
    Runner::Host host;
    host.post = [this](std::function<void()> f) { post(std::move(f)); };
    host.send = [this](std::uint64_t session, std::string frame) { (void)connection_->sendResult(session, std::move(frame)); };
    host.over = [this] { return over_ || !ready_; };
    host.holds = [this](std::uint64_t session) { return session != 0 && session == session_ && session == live_; };
    host.permissions = [this]() -> const Permissions & { return perms_; };
    host.look = [this] { return look(); };
    host.generation = [] { return Watch::generation(); };
    host.known = [this] { return inventory(); };
    host.causes = [this]() -> Causes & { return events_->causes(); };
    host.record = [this](Activity::Entry entry) {
        activity_.add(std::move(entry));
        // Only the list, and not for each: the rest of the window is too much
        // to do for a command.
        if (watched() && !activityTimer_.isActive()) activityTimer_.start();
    };
    runner_ = std::make_unique<Runner>(std::move(host));
}

void Controller::startConnection() {
    Connection::Config config;
    config.secretFile = folder_ / kSecretFile;
    config.plugin = CHARMY_VERSION;
    config.obs = obs_get_version_string();
    config.supports = builtOperations();
    for (std::string &key : supportedEvents()) config.supports.push_back(std::move(key));
    config.paused = perms_.paused();
    startEvents();
    startRunner();

    Connection::Callbacks on;
    on.status = [this](Connection::State, const std::string &text) {
        post([this, text] {
            status_ = text;
            refresh();
        });
    };
    on.live = [this](std::uint64_t session) {
        live_ = session;
        post([this, session] {
            session_ = session;
            lastSent_.clear();
            due_ = true;
            events_->anew(); // a fresh baseline, and nothing for what changed meanwhile
            update();
        });
    };
    on.closed = [this](std::uint64_t session) {
        std::uint64_t ended = session; // which a failed exchange writes over
        live_.compare_exchange_strong(ended, 0);
        post([this, session] {
            if (session_ == session) session_ = 0;
            happened(Motion::Event::Dropped);
        });
    };
    on.command = [this](std::uint64_t session, const wire::Incoming &in, const Came &came) { runner_->onCommand(session, in, came); };
    on.linkShow = [this](std::uint64_t link, const std::string &code, const std::string &url, const std::string &host) {
        post([this, link, code, url, host] {
            if (link != link_.id || link_.phase != Link::Phase::Starting) return;
            link_.phase = Link::Phase::Showing;
            link_.code = code;
            link_.host = host;
            link_.otherHost = host != serverHost();
            if (!openPage(url, connection_->info().server)) {
                connection_->cancelLink();
                endLink();
                errors_.link = say("Error.Browser");
            }
            refresh();
        });
    };
    on.linkDone = [this](std::uint64_t link, const std::string &channelId, const std::string &login) {
        post([this, link, channelId, login] { askAboutLink(link, channelId, login); });
    };
    on.linkFailed = [this](std::uint64_t link, const std::string &text) {
        post([this, link, text] {
            if (link != link_.id) return;
            endLink();
            errors_.link = text;
            refresh();
        });
    };
    on.unrevoked = [this](const std::string &text) {
        // At stop no window is left to say it.
        blog(LOG_WARNING, "[charmy-obs] %s", text.c_str());
        post([this, text] {
            errors_.unrevoked = text;
            refresh();
        });
    };
    on.refused = [this] {
        post([this] { happened(Motion::Event::Refused); });
    };
    connection_ = std::make_unique<Connection>(std::move(config), std::move(on));
    errors_.connection = connection_->start();
    bind();
}

Connection::Info Controller::info() const {
    if (connection_) return connection_->info();
    return {std::string(kDefaultServer), {}, {}};
}

std::string Controller::serverHost() const {
    const std::string origin = info().server;
    const ServerResult server = parseServer(origin);
    return server.server ? server.server->host() : origin;
}

// bind makes the permissions those of the linked channel.
void Controller::bind() {
    const Connection::Info now = info();
    if (now.channelId.empty()) return forgetBinding();
    const bool other = perms_.server() != now.server || perms_.channel() != now.channelId;
    perms_.bindChannel(now.server, now.channelId);
    if (other) save();
    Watch::mark(); // for the collection's ID
    sync();        // what is no longer allowed goes
}

void Controller::forgetBinding() {
    perms_.unbind();
    collectionId_.clear();
    sync();
}

void Controller::connectPressed() {
    if (!connection_) return;
    errors_.link.clear();
    errors_.unrevoked.clear(); // seen by now
    endLink();
    link_.id = connection_->startLink();
    if (link_.id == 0) errors_.link = status_.empty() ? say("Error.CannotConnect") : status_;
    else link_.phase = Link::Phase::Starting;
    refresh();
}

void Controller::cancelPressed() {
    if (!connection_) return;
    errors_.link.clear();
    endLink();
    connection_->cancelLink();
    refresh();
}

void Controller::disconnectPressed() {
    if (!connection_) return;
    session_ = 0;
    happened(Motion::Event::Disconnected);
    endLink();
    forgetBinding();
    errors_.link.clear();
    errors_.connection = connection_->forget();
    refresh();
}

void Controller::serverChosen(const std::string &text) {
    if (!connection_) return;
    const std::string before = info().server;
    errors_.server = connection_->setServer(text);
    if (errors_.server.empty() && info().server != before) {
        session_ = 0;
        happened(Motion::Event::ServerChanged);
        endLink();
        errors_.link.clear();
        errors_.connection.clear(); // a whole new file was saved
        bind();
    }
    refresh();
}

void Controller::endLink() {
    link_ = {};
    askedChannel_.clear();
    if (window_) window_->closeQuestion();
}

void Controller::askAboutLink(std::uint64_t link, const std::string &channelId, const std::string &login) {
    if (link != link_.id || link_.phase == Link::Phase::None) return connection_->discard(link);
    const Connection::Info now = info();
    link_.phase = Link::Phase::Asking;
    askedChannel_ = channelId;
    askedSame_ = now.channelId == channelId;
    Question q;
    q.login = login;
    q.host = serverHost();
    if (link_.otherHost) q.pageHost = link_.host;
    q.sameChannel = askedSame_;
    q.resets = !perms_.channel().empty() && (perms_.server() != now.server || perms_.channel() != channelId);
    openWindow();
    window_->ask(link, q);
}

void Controller::answerLink(std::uint64_t link, Answer answer) {
    if (link != link_.id || link_.phase != Link::Phase::Asking) return;
    const std::string channelId = std::exchange(askedChannel_, {});
    endLink();
    errors_.link.clear();
    if (answer != Answer::Keep) {
        connection_->discard(link);
        if (answer == Answer::Closed)
            errors_.link = say(askedSame_ || info().channelId.empty() ? "Error.ClosedOff" : "Error.ClosedKept");
        return refresh();
    }
    // The permissions are the new channel's before its first session, and the
    // old channel's again when it was not kept. No edit comes in between,
    // since this is the UI thread.
    Permissions before = perms_;
    perms_.bindChannel(info().server, channelId);
    if (std::string why = connection_->accept(link); !why.empty()) {
        perms_ = std::move(before);
        const Connection::Info now = info();
        if (now.channelId.empty()) perms_.unbind();
        else perms_.bindChannel(now.server, now.channelId);
        connection_->discard(link);
        errors_.link = std::move(why);
        return refresh();
    }
    session_ = 0;
    // The IDs are the old channel's, and the window says "loading" until the
    // next rebuild gives the new one.
    inventory_.reset();
    collectionId_.clear();
    happened(Motion::Event::Linked);
    errors_.connection.clear();
    Watch::mark();
    save();
    update();
    refresh();
}

// Permissions

std::optional<std::string> Controller::report() const {
    if (!inventory_ || collectionId_.empty()) return std::nullopt;
    return buildReport(*inventory_, perms_, collectionId_);
}

// sendReport sends when the bytes differ from the last, at most once a second.
void Controller::sendReport() {
    if (!due_ || session_ == 0 || !ready_ || !connection_) return;
    const auto now = steady_clock::now();
    if (sentAt_ && now - *sentAt_ < kReportEvery) return; // the next tick does it
    auto frame = report();
    if (!frame || *frame == lastSent_) {
        due_ = !frame && !perms_.paused() && perms_.bound();
        return;
    }
    if (!connection_->sendReport(session_, *frame)) return;
    due_ = false;
    sentAt_ = now;
    lastSent_ = std::move(*frame);
}

// edited runs after a change to perms_, which already holds. What moves and is
// no longer allowed stops first, whatever becomes of the rest.
void Controller::edited() {
    if (runner_) runner_->narrowed();
    sync();
    due_ = true;
    save();
    update();
    refresh();
}

bool Controller::setChoice(Row row, Choice choice) {
    if (!perms_.bound() || (itemised(row) && collectionId_.empty())) return false;
    if (!perms_.set(collectionId_, row, choice)) return false;
    edited();
    return true;
}

bool Controller::choose(Row row, const std::string &uuid, bool on) {
    if (!editable() || !perms_.choose(collectionId_, row, uuid, on)) return false;
    edited();
    return true;
}

void Controller::setPaused(bool on) {
    if (perms_.paused() == on) return;
    perms_.setPaused(on);
    if (runner_) runner_->narrowed();
    if (connection_) connection_->setPaused(on);
    if (events_) events_->anew(); // nothing of before a pause or a resume is told after it
    lastSent_.clear(); // a resume sends a fresh report
    if (!on) errors_.permissions.clear(); // which says that it is paused
    edited();
}

} // namespace charmy
