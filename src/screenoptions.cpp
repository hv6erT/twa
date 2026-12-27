#include "screen.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/clock.hpp"
#include "tal/crypto.hpp"
#include "tal/key.hpp"
#include "tal/secrets.hpp"
#include "tal/style.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "about.hpp"
#include "bookcard.hpp"
#include "comiccard.hpp"
#include "comicsources.hpp"
#include "hearing.hpp"
#include "imdbsource.hpp"
#include "reviewreading.hpp"
#include "said.hpp"
#include "speaking.hpp"

namespace twa {

namespace {

// The ids of the keys that switch the options of the filter, in the order of its switches.
constexpr std::array<std::string_view, 8> switch_ids{"filter-mask", "filter-pattern", "filter-cased", "filter-unmarked", "filter-inverted", "filter-folders", "filter-deep", "filter-conditions"};

}

// F9 (or Options at the foot of the screen): the card of the options on `part`, shown in its pane,
// which becomes active; a new card in the active pane when there is none.
void Screen::show_options(OptionsPart part) {
    const tal::Path folder = active_folder();

    for (Card* one : workspace_->cards())
        if (auto* card = dynamic_cast<OptionsCard*>(one)) {
            card->place(files_, folder);
            card->keep_places(workspace_->places().all());
            card->set_part(part);
            workspace_->pick(*one);

            return;
        }

    if (Pane* pane = workspace_->active()) {
        auto made = std::make_shared<OptionsCard>(options_, part);

        made->place(files_, folder);
        made->keep_places(workspace_->places().all());
        (void)workspace_->add(made, *pane);
    }
}

// "Yes, go on to removing it…" for the `.twa` of the library at `root`: the part of the library in
// the options, on that library, shown for its removal (`OptionsCard::removal`).
void Screen::show_removal(const tal::Path& root) {
    show_options(OptionsPart::library);

    for (Card* one : workspace_->cards())
        if (auto* card = dynamic_cast<OptionsCard*>(one)) {
            card->place(files_, root);
            card->set_removal(true);
        }
}

// The keys of the commands and of the filter's switches checked once they are given out: a key of
// the person's that does not read as one, and one of theirs that another command (another switch)
// has already, give way to the built-in one, which the settings keep from now on; a notice at the
// start names them.
void Screen::check_keys() {
    std::vector<std::string> passed;

    const auto flawed = [this, &passed](std::string_view id) {
        if (!options_->key_flawed(id)) return;

        const std::string road = "keys." + std::string{id};

        passed.push_back(said::settings::flawed(std::string{id}, options_->settings().get(tal::Setting<std::string>{road})));
        options_->reset_key(id);
    };

    for (const std::string& id : commands_.ids()) flawed(id);

    for (const std::string_view id : switch_ids) flawed(id);

    // Among `ids`, whose actions (or keys) `key_of` gives, one of the person's keys that an earlier
    // command has goes back to the built-in one, which `give` sets.
    const auto clashing = [this, &passed](const std::vector<std::string>& ids, auto key_of, auto give) {
        for (std::size_t at = 0; at < ids.size(); ++at) {
            const std::optional<tal::Key> mine = key_of(at);

            if (!mine || !options_->key_changed(ids[at])) continue;

            for (std::size_t other = 0; other < ids.size(); ++other) {
                const std::optional<tal::Key> theirs = key_of(other);

                if (other == at || !theirs || !tal::alike(*theirs, *mine)) continue;

                passed.push_back(said::settings::taken(ids[at], ids[other], tal::to_string(*mine)));
                give(at, options_->builtin_key(ids[at]));
                options_->reset_key(ids[at]);

                break;
            }
        }
    };

    const std::vector<std::string> ids = commands_.ids();

    clashing(ids, [this, &ids](std::size_t at) { return commands_.find(ids[at])->key(); }, [this, &ids](std::size_t at, std::optional<tal::Key> key) { commands_.find(ids[at])->set_key(key); });

    const std::vector<std::string> switches{switch_ids.begin(), switch_ids.end()};

    for (std::size_t at = 0; at < switches.size(); ++at) switch_keys_[at] = options_->key(switches[at]);

    clashing(switches, [this](std::size_t at) { return switch_keys_[at]; }, [this](std::size_t at, std::optional<tal::Key> key) { switch_keys_[at] = key; });

    if (passed.empty()) return;

    std::string joined;

    for (const std::string& one : passed) joined += (joined.empty() ? "" : ", ") + one;

    notices_.push_back(said::settings::keys(joined));
}

// The commands whose keys the options show: those of the main menu in its order, then the others
// as they were added, then the switches of the filter's line.
void Screen::list_commands() {
    std::vector<KeyEntry> made;
    std::vector<std::string> ids = menu_->ids();

    for (const std::string& id : commands_.ids())
        if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);

    for (const std::string& id : ids) made.push_back(KeyEntry{id, commands_.find(id)->text(), false});

    const std::array<std::string, 8> names{said::options::switching::mask(),     said::options::switching::pattern(),  said::options::switching::cased(),
                                           said::options::switching::unmarked(), said::options::switching::inverted(), said::options::switching::folders(),
                                           said::options::switching::deep(),     said::options::switching::conditions()};

    for (std::size_t at = 0; at < switch_ids.size(); ++at) made.push_back(KeyEntry{std::string{switch_ids[at]}, names[at], true});

    options_->set_catalogue(std::move(made));
}

// The options changed: every command takes its key, the switches of the filter theirs, the bars
// show them, the journal keeps as many changes as they say, and the trees and this computer show
// the favourites.
void Screen::apply_options() {
    for (const std::string& id : commands_.ids()) commands_.find(id)->set_key(options_->key(id));

    for (std::size_t at = 0; at < switch_ids.size(); ++at) switch_keys_[at] = options_->key(switch_ids[at]);

    const std::optional<tal::Key> menu = commands_.find("menu")->key();

    menu_key_->text = menu ? " " + tal::to_string(*menu) : std::string{};
    top_->show_shortcut(commands_.find("layouts")->key());
    hint_panes();
    journal_->set_most(static_cast<std::size_t>(options_->journal_most()));
    show_listing();
    apply_skin();

    for (Card* one : workspace_->cards())
        if (auto* tree = dynamic_cast<TreeCard*>(one); tree != nullptr && tree->places().favourites() != options_->favourites()) tree->set_favourites(options_->favourites());

    workspace_->set_favourites(options_->favourites());

    if (options_->language() != spoken_) {
        spoken_ = options_->language();
        works_.run(speak_chosen());
    }
}

// Every folder card shows its entries as the options say (`FolderCard::set_listing`), asks the sources
// they turn on, in their order (`consulted`), and asks for logins in the window they choose; it
// shares the libraries whose trash no card asks about and those whose log the queue holds
// (`hold_logs`). The tidying of music asks the sources of music.
void Screen::show_listing() {
    const Listing how = options_->listing();
    const std::vector<std::shared_ptr<Source>> sources = consulted(Subject::films);
    const std::vector<std::shared_ptr<Source>> music = consulted(Subject::music);
    const std::vector<std::shared_ptr<Source>> books = consulted(Subject::books);
    const std::vector<std::shared_ptr<Source>> comics = consulted(Subject::comics);

    for (Card* one : workspace_->cards())
        if (auto* folder = dynamic_cast<FolderCard*>(one)) {
            folder->set_listing(how);
            folder->set_usual(options_->sorting());
            folder->set_reads(Reads{options_->reads(false), options_->reads(true)});
            folder->consult(sources);
            folder->set_login(options_->login());
            folder->spare(spared_);
            folder->hold(held_);
        } else if (auto* album = dynamic_cast<AlbumCard*>(one)) {
            album->consult(music);
        } else if (auto* book = dynamic_cast<BookCard*>(one)) {
            book->consult(books);
        } else if (auto* comic = dynamic_cast<ComicCard*>(one)) {
            comic->consult(comics);
        }
}

// The sources of `subject` the options turn on, in their order, the first the most
// trusted; a source twa cannot ask (IMDb gives files, not answers) is passed.
std::vector<std::shared_ptr<Source>> Screen::consulted(Subject subject) const {
    std::vector<std::shared_ptr<Source>> made;

    for (const SourceOption& one : options_->sources()) {
        if (!one.on) continue;

        const auto found = std::find_if(every_source_.begin(), every_source_.end(), [&one](const std::shared_ptr<Source>& source) { return source->id() == one.id; });

        if (found != every_source_.end() && (*found)->subject() == subject) made.push_back(*found);
    }

    return made;
}

// The skin to be seen (`Options::shown_skin`) on the screen: its sheet, unless it is there already.
void Screen::apply_skin() {
    tal::Document* in = document();
    const Skin& skin = options_->shown_skin();

    if (in == nullptr || skin.name == skin_shown_) return;

    skin_shown_ = skin.name;
    in->set_sheet(skin.sheet);
}

// Speaks the language chosen, with the languages the options offer, and puts every text of the
// screen in it (`reword`). A choice made, or languages read anew (`again_`), while the dictionary
// is read is spoken after it, by the same task, so that the last one stands.
tal::Task<void> Screen::speak_chosen() {
    if (speaking_) co_return;

    speaking_ = true;

    std::string wanted;

    do {
        wanted = spoken_;
        again_ = false;

        tal::Task<void> speaking = speak(wanted, options_->translations_held());

        co_await std::move(speaking);
    } while (wanted != spoken_ || again_);

    speaking_ = false;
    reword();
}

// Every text of the screen in the language spoken now: the commands' texts, the main menu and the
// palette made again (the letters of the menu given anew), the keys of the options, the panes
// (`Workspace::reword`), the bar over them, the summary at the foot and the state of the menu.
void Screen::reword() {
    for (const auto& [id, text] : wording_) commands_.find(id)->set_text(text());

    tal::Node& over = *menubar_->parent();
    std::size_t at = 0;

    for (tal::Node& one : over.children()) {
        if (&one == menubar_) break;

        ++at;
    }

    menu_.reset();
    (void)over.children().remove(*menubar_);
    menubar_ = &static_cast<tal::MenuBar&>(over.children().insert(at, std::make_shared<tal::MenuBar>()));
    menubar_->folded = said::top::menu();
    menubar_->set_share(tal::Share{1, 0});
    menu_ = std::make_unique<MainMenu>(*menubar_, commands_);
    palette_ = std::make_shared<tal::Palette>(commands_.all(), said::palette());
    list_commands();
    workspace_->reword();
    hint_panes();
    top_->reword();
    actions_->show_sum();
    refresh_commands();
}

// Writes the settings after a change; a file that cannot be written (or one a newer twa wrote)
// stays as it is.
tal::Task<void> Screen::keep_settings() {
    try {
        co_await options_->settings().write();
    } catch (const std::exception&) {
    }
}

// An option asked to be changed in the card of the options: a new key for a command or a switch,
// or another program for a rule; the folders visited most forgotten.
void Screen::change_option(const OptionAsked& what) {
    const tal::Path folder = texts_folder(*options_);

    switch (what.what) {
        case OptionAsked::What::key: record_key(what.id); break;
        case OptionAsked::What::rule: works_.run(ask_rule(what.id)); break;
        case OptionAsked::What::sample:
            if (!folder.empty()) works_.run(save_template(folder));

            break;
        case OptionAsked::What::fill:
            if (!folder.empty()) works_.run(fill_missing(folder, what.id));

            break;
        case OptionAsked::What::secret: ask_key(what.id); break;
        case OptionAsked::What::imdb: ask_imdb(); break;
        case OptionAsked::What::unfound: library_->ask_unfounding(tal::Path::restored(what.id)); break;
        case OptionAsked::What::unvisited: workspace_->forget_visits(); break;
        case OptionAsked::What::editor: choose_editor({}); break;
    }
}

// The window of IMDb's files, to add the crew to files there when `adding`: the server asked how big
// they are (`ask_imdb_sizes`); "Download" (or "Refresh") puts the fetching of them and the making of the
// index in the queue (of IMDb's four files unless adding, title.crew and name.basics as ticked),
// turning IMDb on among the sources, unless a fetching of them is under way already; "Remove files"
// takes the index away (`remove_imdb`).
void Screen::ask_imdb(bool adding) {
    const ImdbState state = options_->imdb();
    auto form = std::make_shared<ImdbForm>(state.date.has_value(), state.crew, state.named, adding && state.date.has_value());
    const std::weak_ptr<ImdbForm> held = form;
    const bool adding_only = adding && state.date.has_value();

    imdb_sizes_.reset();
    crew_size_.reset();
    names_size_.reset();
    hooks_.add(form->on<ImdbFetchAsked>([this, held, adding_only](ImdbFetchAsked& asked) {
        if ((!adding_only && !imdb_sizes_) || imdb_->folder().empty()) return;

        const std::shared_ptr<Operation> going = imdb_fetch_.lock();

        if (going == nullptr || going->finished()) {
            const std::vector<SourceOption> all = options_->sources();

            for (std::size_t at = 0; at < all.size(); ++at)
                if (all[at].id == "imdb" && !all[at].on) (void)options_->switch_source(at);

            const std::chrono::year_month_day day{std::chrono::floor<std::chrono::days>(tal::Port<tal::Clock>{}->calendar())};
            char date[16];
            std::vector<std::string_view> names;
            std::vector<std::uint64_t> sizes;

            (void)std::snprintf(date, sizeof date, "%04d-%02u-%02u", static_cast<int>(day.year()), static_cast<unsigned>(day.month()), static_cast<unsigned>(day.day()));

            if (!adding_only) {
                names.assign(imdb_files.begin(), imdb_files.end());
                sizes = *imdb_sizes_;
            }

            if (asked.crew && crew_size_) {
                names.push_back(imdb_crew_file);
                sizes.push_back(*crew_size_);
            }

            if (asked.crew && asked.names && names_size_) {
                names.push_back(imdb_names_file);
                sizes.push_back(*names_size_);
            }

            if (!names.empty()) {
                imdb_fetch_ = operations_->fetch(files_, std::make_shared<ImdbFetching>(tal::Port<Web>{}, files_, imdb_->folder(), std::move(names), std::move(sizes), date), imdb_->folder());
                follow_imdb_fetch();
            }
        }

        if (const std::shared_ptr<ImdbForm> open = held.lock()) open->close();
    }));
    hooks_.add(form->on<ImdbRemoveAsked>([this, held](ImdbRemoveAsked&) {
        works_.run(remove_imdb());

        if (const std::shared_ptr<ImdbForm> open = held.lock()) open->close();
    }));

    if (open_window(form) != nullptr) works_.run(ask_imdb_sizes(held));
}

// The sizes of IMDb's files asked of its server, said in the window `form` while it is open: its
// four files together, title.crew and name.basics each on its own.
tal::Task<void> Screen::ask_imdb_sizes(std::weak_ptr<ImdbForm> form) {
    const std::optional<std::vector<std::uint64_t>> sizes = co_await imdb_sizes(tal::Port<Web>{}, std::vector<std::string_view>{imdb_files.begin(), imdb_files.end()});
    const std::optional<std::vector<std::uint64_t>> crew = co_await imdb_sizes(tal::Port<Web>{}, std::vector<std::string_view>{imdb_crew_file});
    const std::optional<std::vector<std::uint64_t>> names = co_await imdb_sizes(tal::Port<Web>{}, std::vector<std::string_view>{imdb_names_file});
    const std::shared_ptr<ImdbForm> open = form.lock();

    if (open == nullptr) co_return;

    imdb_sizes_ = sizes;
    crew_size_ = crew ? std::optional<std::uint64_t>{crew->front()} : std::nullopt;
    names_size_ = names ? std::optional<std::uint64_t>{names->front()} : std::nullopt;

    std::optional<std::uint64_t> all;

    if (sizes) {
        all = 0;

        for (const std::uint64_t one : *sizes) *all += one;
    }

    open->take_sizes(all, crew_size_, names_size_);
}

// The index of IMDb and its crew, and what is left of their files, taken away; IMDb answers
// nothing from now on.
tal::Task<void> Screen::remove_imdb() {
    const tal::Path folder = imdb_->folder();

    if (folder.empty()) co_return;

    std::vector<std::string> names{std::string{imdb_index_name}, std::string{imdb_index_name} + ".part", std::string{imdb_crew_name}, std::string{imdb_crew_name} + ".part"};
    std::vector<std::string_view> fetched{imdb_files.begin(), imdb_files.end()};

    fetched.push_back(imdb_crew_file);
    fetched.push_back(imdb_names_file);

    for (const std::string_view one : fetched) {
        names.emplace_back(one);
        names.push_back(std::string{one} + ".part");
        names.push_back(std::string{one} + ".part.tag");
    }

    for (const std::string& one : names) {
        try {
            co_await files_->remove(folder / one);
        } catch (const tal::Trouble&) {
        }
    }

    imdb_->forget_index();
    co_await reread_imdb_date();
}

// The date of IMDb's index read again for the options, and whether its crew is there, with names.
tal::Task<void> Screen::reread_imdb_date() {
    std::optional<std::string> date;
    std::shared_ptr<ImdbCrew> crew;

    if (!imdb_->folder().empty()) {
        date = co_await imdb_dated(files_, imdb_->folder());
        crew = co_await imdb_->crew();
    }

    ImdbState state = options_->imdb();

    state.date = std::move(date);
    state.crew = crew != nullptr;
    state.named = crew != nullptr && crew->named();
    options_->set_imdb(std::move(state));
}

// How the fetching of IMDb's files stands, for the options: its share while it goes; once it is
// done the index opens anew, its date is read, and the reviews held weigh the films of creators
// that waited for its crew (`Suggestions::take_crew`).
void Screen::follow_imdb_fetch() {
    const std::shared_ptr<Operation> going = imdb_fetch_.lock();
    ImdbState state = options_->imdb();

    if (going == nullptr) {
        state.loading.reset();
        options_->set_imdb(std::move(state));

        return;
    }

    if (!going->finished()) {
        state.loading = static_cast<int>(fraction(*going) * 100.0 + 1e-9);
        options_->set_imdb(std::move(state));

        return;
    }

    imdb_fetch_.reset();
    state.loading.reset();
    options_->set_imdb(std::move(state));

    if (going->stage() != Stage::done) return;

    imdb_->forget_index();
    works_.run(reread_imdb_date());

    for (const std::shared_ptr<Operation>& one : operations_->all())
        if (const auto reading = std::dynamic_pointer_cast<IntakeReading>(one->reading()); reading != nullptr && reading->suggestions() != nullptr) reading->suggestions()->take_crew();
}

// The window of the key of the source `source` (TMDB, AcoustID, Comic Vine): a key given is checked
// with the source, then goes to the system's store (`tal::Secrets`) and the window closes, the
// options showing it kept; one the source or the store refuses keeps the window open, saying why.
// "Forget the key" takes it out of the store.
void Screen::ask_key(std::string source) {
    const std::string store{tal::Port<tal::Secrets>{}->store()};
    KeyAbout about{source_named(source), std::string{tmdb_secret}, said::sources::key_label(), said::sources::key_free()};

    if (source == "acoustid") about = KeyAbout{source_named(source), std::string{acoustid_secret}, said::sources::key_label_acoustid(), said::sources::key_free_acoustid()};
    else if (source == "comicvine") about = KeyAbout{source_named(source), std::string{comicvine_secret}, said::sources::key_label_comicvine(), said::sources::key_free_comicvine()};

    auto form = std::make_shared<KeyForm>(store == "file" ? said::sources::file_named() : store, about);
    const std::weak_ptr<KeyForm> held = form;

    hooks_.add(form->on<KeyGiven>([this, held, source](KeyGiven& what) {
        works_.run(keep_key(held, source, std::move(what.key), what.checked));
        tal::crypto::wipe(what.key);
    }));
    hooks_.add(form->on<KeyForgotten>([this, held, source](KeyForgotten&) { works_.run(keep_key(held, source, std::nullopt, false)); }));

    if (open_window(form) != nullptr) form->focus_first();
}

// Keeps `key` as the key of the source `source` in the system's store, `checked` with the source
// first (TMDB: the authentication of its API; AcoustID: a lookup it refuses only for a key it does
// not know; Comic Vine: a search), or forgets it without one, a source off for want of it turned
// on; the window `form` closes once that went, or says why it did not: the source refusing the key
// (nothing kept), or not reached (the key may be saved without checking).
tal::Task<void> Screen::keep_key(std::weak_ptr<KeyForm> form, std::string source, std::optional<std::string> key, bool checked) {
    std::string trouble;
    const bool hearing = source == "acoustid";
    const bool drawn = source == "comicvine";
    const std::string secret{hearing ? acoustid_secret : drawn ? comicvine_secret : tmdb_secret};

    if (key && checked) {
        tal::net::Response answer;
        std::string unreached;

        try {
            answer = co_await tal::Port<Web>{}->fetched(hearing ? AcoustidSource::checking(*key) : drawn ? ComicVineSource::checking(*key) : TmdbSource::checking(*key));
        } catch (const tal::Trouble& why) {
            unreached = why.what();
        }

        std::optional<bool> kept;

        if (unreached.empty()) {
            if (hearing) kept = AcoustidSource::accepted(answer);
            else if (drawn) kept = ComicVineSource::accepted(answer);
            else if (answer.status == 200) kept = true;
            else if (answer.status == 401 || answer.status == 403) kept = false;
        }

        if (unreached.empty() && !kept) unreached = "HTTP " + std::to_string(answer.status);

        const std::shared_ptr<KeyForm> window = form.lock();

        if (!unreached.empty() || !*kept) {
            if (window != nullptr && !unreached.empty()) window->say_unreached(said::sources::key_unreached(unreached));
            else if (window != nullptr && hearing) window->refuse(said::sources::key_refused(source_named(source), std::to_string(answer.status), refusal_of(answer)) + " " + said::sources::key_user_acoustid());
            else if (window != nullptr) window->refuse(said::sources::key_refused(source_named(source), std::to_string(answer.status), refusal_of(answer)));

            tal::crypto::wipe(*key);

            co_return;
        }
    }

    try {
        if (key) co_await tal::Port<tal::Secrets>{}->write(secret, std::move(*key));
        else co_await tal::Port<tal::Secrets>{}->remove(secret);
    } catch (const tal::Trouble& why) {
        trouble = why.what();
    }

    if (key) tal::crypto::wipe(*key);

    const std::shared_ptr<KeyForm> window = form.lock();

    if (!trouble.empty()) {
        if (window != nullptr) window->refuse(said::sources::unsaved(trouble));

        co_return;
    }

    if (window != nullptr) window->close();

    // A key was given for a source that was off for want of it.
    if (key && (hearing || drawn)) options_->turn_on(source);

    options_->tell_touched();
}

// What the source says of a key it refuses in `answer`: TMDB's "status_message", AcoustID's
// "error" with its "message", Comic Vine's "error"; or nothing.
std::string Screen::refusal_of(const tal::net::Response& answer) {
    try {
        const tal::json::Value said = tal::json::parsed(tal::text::of(answer.body));
        const tal::json::Value* error = said.kind() == tal::json::Kind::object ? said.find("error") : nullptr;
        const tal::json::Value* message = error != nullptr && error->kind() == tal::json::Kind::object ? error->find("message") : error != nullptr ? error : said.kind() == tal::json::Kind::object ? said.find("status_message") : nullptr;

        if (message != nullptr && message->kind() == tal::json::Kind::string) return message->string();
    } catch (const tal::Trouble&) {
    }

    return {};
}

// Reads the person's languages in `folder` (at once when `first`), then again whenever the folder
// changes (`reread`); while there is no folder yet, the one it would be in is watched until it is
// made. A disk that cannot watch, or a folder of settings that is not there, leaves the languages
// read once.
tal::Task<void> Screen::read_translations(tal::Path folder, bool first) {
    if (first) {
        tal::Task<void> reading = reread(folder);

        co_await std::move(reading);
    }

    while (true) {
        bool there = false;

        try {
            tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(folder);

            there = (co_await std::move(looking)).has_value();
        } catch (const tal::Trouble&) {
        }

        tal::fs::Watch watch;

        try {
            tal::Task<tal::fs::Watch> watching = files_->watch(there ? folder : folder.parent());

            watch = co_await std::move(watching);
        } catch (const tal::Trouble&) {
            co_return;
        }

        if (!watch.held()) co_return;

        texts_watched_ = true;

        while (true) {
            const std::vector<tal::fs::Change> changes = co_await watch.next();

            if (changes.empty()) {
                texts_watched_ = false;

                co_return;
            }

            if (!there && std::none_of(changes.begin(), changes.end(), [&folder](const tal::fs::Change& one) { return one.where.same(folder) || one.where.within(folder); })) continue;

            tal::Task<void> reading = reread(folder);

            co_await std::move(reading);

            if (!there) break;
        }
    }
}

// Reads the person's languages in `folder` anew; when they changed, the options offer them and the
// language chosen is spoken again with them.
tal::Task<void> Screen::reread(tal::Path folder) {
    auto fresh = std::make_shared<Translations>();
    tal::Task<void> reading = fresh->read(files_, folder);

    co_await std::move(reading);

    if (*fresh == options_->translations()) co_return;

    options_->set_translations(std::move(fresh));
    again_ = true;
    works_.run(speak_chosen());
}

// "Save the template": English to translate, written as `template_file` in `folder` (made when it
// is not there, and twa's folder of settings that holds it too), and a window that says where, or
// why not; the folder is watched from then on when it was not yet (`read_translations`).
tal::Task<void> Screen::save_template(tal::Path folder) {
    const tal::Path file = folder / template_file;

    try {
        for (const tal::Path& one : {folder.parent(), folder}) {
            bool there = false;

            try {
                tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(one);

                there = (co_await std::move(looking)).has_value();
            } catch (const tal::Trouble&) {
            }

            if (there) continue;

            tal::Task<void> making = files_->make(one);

            co_await std::move(making);
        }

        tal::Task<void> writing = files_->write(file, tal::bytes(template_text()));

        co_await std::move(writing);
    } catch (const tal::Trouble& why) {
        say_back(said::options::unwritten(file.text(), why.what()));

        co_return;
    }

    say_back(said::options::sampled(file.text()));

    if (!texts_watched_) works_.run(read_translations(folder, true));
}

// "Fill in missing": the file of the person's language `code` in `folder` with the texts it lacks
// in English (`Translations::filled`), and a window that says how many, that none were missing, or
// why it could not be written; nothing for a language not their own.
tal::Task<void> Screen::fill_missing(tal::Path folder, std::string code) {
    const Translation* one = options_->translations().find(code);
    std::size_t added = 0;
    const std::optional<std::string> text = one != nullptr ? options_->translations().filled(code, added) : std::nullopt;

    if (!text) co_return;

    const std::string name = one->file;

    if (added == 0) {
        say_back(said::options::full(name));

        co_return;
    }

    try {
        const tal::Path file = folder / name;
        tal::Task<void> writing = files_->write(file, tal::bytes(*text));

        co_await std::move(writing);
    } catch (const tal::Trouble& why) {
        say_back(said::options::unwritten(name, why.what()));

        co_return;
    }

    say_back(said::options::filled(added, std::to_string(added), name));
}

// A window of the options that says `text`, with OK.
void Screen::say_back(std::string text) {
    auto ok = std::make_shared<tal::Action>("OK");

    (void)open_window(std::make_shared<tal::Message>(said::options::title(), std::move(text), std::vector<std::shared_ptr<tal::Action>>{ok}));
}

// The window that records a new key for `id`, which knows who has which key in its scope (the
// commands, or the switches of the filter's line). Assigning a key another one has takes it from
// that one; the built-in key, when another one has it now, too.
void Screen::record_key(const std::string& id) {
    const std::vector<KeyEntry>& all = options_->catalogue();
    const auto found = std::find_if(all.begin(), all.end(), [&id](const KeyEntry& one) { return one.id == id; });

    if (found == all.end()) return;

    std::vector<Holder> holders;

    for (const KeyEntry& one : all)
        if (one.line == found->line && one.id != id)
            if (const std::optional<tal::Key> key = options_->key(one.id)) holders.push_back(Holder{*key, one.id, one.text});

    auto form = std::make_shared<RecordForm>(found->text, options_->key(id), options_->builtin_key(id), holders);

    hooks_.add(form->on<ShortcutChosen>([this, id, holders](ShortcutChosen& what) {
        std::optional<tal::Key> key = what.key;

        if (what.way == ShortcutChosen::Way::builtin) key = options_->builtin_key(id);

        if (what.way != ShortcutChosen::Way::none && key)
            for (const Holder& one : holders)
                if (tal::alike(one.key, *key)) options_->set_key(one.id, std::nullopt);

        options_->set_key(id, key);
    }));

    (void)open_window(form);
}

// Another program for the rule of `extension`: "Open with" for files of it, the programs the
// system has for them, then "Other program…"; the one taken becomes the rule.
tal::Task<void> Screen::ask_rule(std::string extension) {
    std::vector<tal::Application> programs;

    try {
        programs = co_await desktop_->applications_for("." + extension);
    } catch (const std::exception&) {
        programs.clear();
    }

    auto form = std::make_shared<OpenWithForm>("*." + extension, std::string{}, std::move(programs), false);

    hooks_.add(form->on<ProgramChosen>([this, extension](ProgramChosen& what) { options_->rule(extension, Rule{what.program.name, what.program.id, {}}); }));
    hooks_.add(form->on<ProgramNamed>([this, extension](ProgramNamed&) {
        hooks_.add(open_browsing(files_, home_, false, Browsing::program)->on<BrowseChosen>([this, extension](BrowseChosen& chosen) {
            options_->rule(extension, Rule{std::string{chosen.path.name()}, {}, std::string{chosen.path.stored()}});
        }));
    }));

    (void)open_window(form);
}

// "About": the card of the program in the active pane (`AboutCard`), or the one there is, picked.
void Screen::show_about() {
    Pane* pane = workspace_->active();

    if (pane == nullptr) return;

    for (Card* one : workspace_->cards())
        if (dynamic_cast<AboutCard*>(one) != nullptr) {
            workspace_->pick(*one);

            return;
        }

    (void)workspace_->add(std::make_shared<AboutCard>(clipboard_, options_->settings().where()), *pane);
}

// The whole text of the licence `which` in a card of the active pane.
void Screen::show_licence(Licence which) {
    if (Pane* pane = workspace_->active()) (void)workspace_->add(std::make_shared<LicenceCard>(which), *pane);
}

// The folder of the file of the settings `file` in a folder card of the active pane, the cursor on
// the file.
void Screen::show_settings_file(const tal::Path& file) {
    if (Pane* pane = workspace_->active()) (void)workspace_->add(std::make_shared<FolderCard>(files_, file.parent(), options_->sorting(), std::string{file.name()}), *pane);
}

}
