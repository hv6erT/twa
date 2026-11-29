#include "fileactions.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <ctime>
#include <cstdint>
#include <functional>
#include <string>
#include <system_error>
#include <utility>

#include "tal/meta.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "forms.hpp"
#include "photos.hpp"
#include "queue.hpp"
#include "said.hpp"

namespace twa {

namespace {

// The fields of a photo, which carry as a photo holds them.
constexpr std::array<Field, 7> photo_fields{Field::taken, Field::caption, Field::keywords, Field::rating, Field::author, Field::copyright, Field::orientation};

// The words of `text` between commas, without the spaces around them, none empty.
std::vector<std::string> worded(std::string_view text) {
    std::vector<std::string> made;
    std::size_t from = 0;

    while (from <= text.size()) {
        const std::size_t comma = std::min(text.find(',', from), text.size());
        const std::string word{tal::text::trimmed(text.substr(from, comma - from))};

        if (!word.empty()) made.push_back(word);

        from = comma + 1;
    }

    return made;
}

// The fields `what` asks of the photo `one` (a field set to its text, an empty one cleared, the
// keywords added to its own or put in their place, the rating as a digit, the orientation turned
// "left" or "right" from its own), or none for text that says no such value.
std::optional<PhotoMeta> photo_asked(const PropertyAsked& what, const tal::meta::Description& one) {
    PhotoMeta made;
    const auto text = [&](PhotoField field, std::optional<std::string>& into) {
        if (what.text.empty()) made.cleared.push_back(field);
        else into = what.text;
    };

    switch (what.field) {
        case Field::taken: {
            const std::optional<std::chrono::system_clock::time_point> when = stamped(what.text);

            if (!when) return std::nullopt;

            const std::time_t moment = std::chrono::system_clock::to_time_t(*when);
            std::tm local{};
            char iso[32] = {};

#ifdef _WIN32
            (void)localtime_s(&local, &moment);
#else
            (void)localtime_r(&moment, &local);
#endif
            (void)std::strftime(iso, sizeof iso, "%Y-%m-%dT%H:%M:%S", &local);
            made.set.taken = iso;
            break;
        }
        case Field::caption: text(PhotoField::caption, made.set.description); break;
        case Field::author: text(PhotoField::author, made.set.creator); break;
        case Field::copyright: text(PhotoField::copyright, made.set.copyright); break;
        case Field::keywords: {
            std::vector<std::string> words = what.what == PropertyAsked::What::add ? photo_keywords(one) : std::vector<std::string>{};

            for (std::string& word : worded(what.text))
                if (std::find(words.begin(), words.end(), word) == words.end()) words.push_back(std::move(word));

            if (words.empty()) made.cleared.push_back(PhotoField::keywords);
            else made.set.keywords = std::move(words);

            break;
        }
        case Field::rating: {
            if (what.text.size() != 1 || what.text[0] < '0' || what.text[0] > '5') return std::nullopt;

            made.set.rating = what.text[0] - '0';
            break;
        }
        case Field::orientation: {
            if (what.text != "left" && what.text != "right") return std::nullopt;

            made.set.orientation = turned(one.photo ? one.photo->orientation : std::uint8_t{1}, what.text == "right");
            break;
        }
        default: return std::nullopt;
    }

    return made;
}

}

// The commands on files of the screen: the entries chosen in the active card trashed, erased,
// renamed or a folder made, the properties of an Info card set or carried, the journal and the
// queue shown, the questions of the operations of `operations` asked, what went to the clipboard
// (through `clipboard`) and what is pasted from it, the line under the panes (`summary`) saying
// how the queue goes; the changes noted in `journal`, as the options `options` say.
FileActions::FileActions(Workspace& workspace, std::shared_ptr<Operations> operations, std::shared_ptr<Journal> journal, std::shared_ptr<Options> options, tal::Port<tal::Clipboard> clipboard,
                         tal::Label& summary)
    : ScreenPart(workspace), operations_(std::move(operations)), journal_(std::move(journal)), options_(std::move(options)), clipboard_(std::move(clipboard)), summary_(summary) {}

// The entries the commands on files take from the active folder card: the marked ones, or else the
// one under the cursor (never the way up); from a tree, the folder under its cursor; none without
// either.
std::vector<tal::fs::Entry> FileActions::chosen() const {
    if (const TreeCard* tree = tree_card()) return tree->entry() ? std::vector<tal::fs::Entry>{*tree->entry()} : std::vector<tal::fs::Entry>{};

    FolderCard* card = folder_card();

    if (card == nullptr) return {};

    std::vector<tal::fs::Entry> made = card->marked();

    if (made.empty())
        if (const std::optional<tal::fs::Entry> under = card->current()) made.push_back(*under);

    return made;
}

// Del on a place of the network (a share or a server), in this computer or a tree: the screen
// forgets it, after a short question, when it is kept (`PlaceForgetAsked`). Only the entry goes:
// the share, its files and the system's connection stay. A place the system lists by itself is not
// kept and is not forgotten.
void FileActions::forgetting(const std::optional<Place>& place) {
    if (!place || (place->kind != Place::Kind::share && place->kind != Place::Kind::server)) return;

    PlaceForgetAsked forget{place->share};

    told(forget);
}

// Del (or, with `erase`, Shift+Del) for the entries chosen: into the trash, or for good, at once
// or, as the options say, after a confirmation that says what and how much (for good in the class
// "error"), Cancel standing first. Where there is no trash, the operation skips or erases unasked
// when the options say so.
void FileActions::discarded(bool erase) {
    FolderCard* card = folder_card();
    const TreeCard* tree = tree_card();

    if (card != nullptr && card->computer()) {
        forgetting(card->place(card->cursor()));

        return;
    }

    if (tree != nullptr && tree->network_place()) {
        forgetting(tree->network_place());

        return;
    }

    std::vector<tal::fs::Entry> entries = chosen();

    if ((card == nullptr && tree == nullptr) || entries.empty()) return;

    const tal::Port<tal::fs::Files> files = card != nullptr ? card->files() : tree->files();
    const Trashless trashless = options_->trashless();
    const auto discarding = [this, files, erase, trashless](std::vector<tal::fs::Entry> which) {
        const std::shared_ptr<Operation> made = operations_->add(erase ? Operation::Kind::erase : Operation::Kind::trash, files, std::move(which));

        if (trashless != Trashless::ask) made->answered(Question::Concern::trashless, trashless == Trashless::skip ? Answer::skip : Answer::erase);
    };

    if (!(erase ? options_->erase_asks() : options_->trash_asks())) {
        discarding(std::move(entries));

        return;
    }

    auto remove = std::make_shared<tal::Action>(erase ? said::forms::remove() : said::forms::trash());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    const std::string text = erase ? chosen_said(entries) + "\n" + said::forms::erase_said() : chosen_said(entries);
    auto asking = std::make_shared<tal::Message>(erase ? said::forms::erase_title() : said::forms::trash_title(), text, std::vector<std::shared_ptr<tal::Action>>{remove, cancel});

    if (erase) asking->add_class("error");

    hooks_.add(remove->on<tal::Run>([discarding, entries](tal::Run&) { discarding(entries); }));

    if (shown(asking))
        if (tal::Button* kept = button_of(*asking, *cancel)) hooks_.add(standing(*asking, *kept));
}

// F2: the window naming the entry under the cursor (of a folder card, or the folder of a tree)
// anew, the cursor before its extension.
void FileActions::renamed() {
    FolderCard* card = folder_card();
    TreeCard* tree = tree_card();
    const std::optional<tal::fs::Entry> entry = card != nullptr ? card->current() : tree != nullptr ? tree->entry() : std::nullopt;

    if (entry == std::nullopt) return;

    const tal::Path from = entry->where;
    const std::string name{from.name()};
    const tal::Port<tal::fs::Files> files = card != nullptr ? card->files() : tree->files();
    const std::weak_ptr<Card> seen = card != nullptr ? card->weak_from_this() : tree->weak_from_this();
    auto form = std::make_shared<NameForm>(said::forms::rename(), said::forms::change(), name, [this, files, seen, from](NameForm& asking, std::string chosen_name) {
        works_.run(named(std::static_pointer_cast<NameForm>(asking.shared_from_this()), files, seen, from, from.parent() / chosen_name));
    });
    const std::size_t dot = entry->type == tal::fs::Type::folder ? std::string::npos : name.rfind('.');

    form->field().cursor = dot != std::string::npos && dot > 0 ? dot : name.size();

    if (shown(form)) form->focused();
}

// Ctrl+N: the window naming a new folder in the folder of the active folder card, or of the row
// under the cursor of a tree; nothing in this computer.
void FileActions::created() {
    FolderCard* card = folder_card();
    TreeCard* tree = tree_card();
    const std::optional<tal::Path> place = tree != nullptr ? tree->place() : std::nullopt;

    if ((card == nullptr || card->computer()) && !place) return;

    const tal::Path folder = card != nullptr ? card->folder() : *place;
    const tal::Port<tal::fs::Files> files = card != nullptr ? card->files() : tree->files();
    const std::weak_ptr<Card> seen = card != nullptr ? card->weak_from_this() : tree->weak_from_this();
    auto form = std::make_shared<NameForm>(said::forms::folder_new(), said::forms::create(), said::forms::folder_named(), [this, files, seen, folder](NameForm& asking, std::string chosen_name) {
        works_.run(named(std::static_pointer_cast<NameForm>(asking.shared_from_this()), files, seen, std::nullopt, folder / chosen_name));
    });

    if (shown(form)) form->focused();
}

// The window of a name (`form`) asked to rename `from` to `to` (or, without `from`, to make the
// folder `to`) through `files`: done, the window closes; what stood in the way the window says,
// staying.
tal::Task<void> FileActions::named(std::weak_ptr<NameForm> form, tal::Port<tal::fs::Files> files, std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to) {
    tal::Task<std::string> naming = renaming(std::move(files), std::move(card), std::move(from), std::move(to));
    const std::string trouble = co_await std::move(naming);
    const std::shared_ptr<NameForm> window = form.lock();

    if (window == nullptr) co_return;

    if (!trouble.empty()) window->refused(trouble);
    else window->close();
}

// Renames `from` to `to` (or, without `from`, makes the folder `to`) through `files`, unless
// something else stands there. Done, the journal notes it (not a name left as it was) and the
// folder card `card` reads its folder again with the cursor on the new name. What stood in the
// way, or nothing when it was done. A tree `card` is read again, its cursor on the new folder.
tal::Task<std::string> FileActions::renaming(tal::Port<tal::fs::Files> files, std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to) {
    std::string trouble;

    try {
        bool taken = false;

        try {
            tal::Task<tal::fs::Entry> looking = files->look(to);

            (void)co_await std::move(looking);
            taken = !from || !to.same(*from);
        } catch (const tal::Trouble& why) {
            if (why.kind() != tal::Kind::missing) throw;
        }

        if (taken) {
            trouble = said::forms::flaw::taken(std::string{to.name()});
        } else if (from) {
            tal::Task<void> moving = files->move(*from, to, tal::fs::Conflict::fail);

            co_await std::move(moving);
        } else {
            tal::Task<void> making = files->make(to);

            co_await std::move(making);
        }
    } catch (const tal::Trouble& why) {
        trouble = why.what();
    }

    if (!trouble.empty()) co_return trouble;

    if (from) {
        if (!to.same(*from)) journal_->noted(Journal::Act::rename, {Operation::Trace{Operation::Deed::moved, *from, to, {}, {}, {}}});
    } else {
        journal_->noted(Journal::Act::make, {Operation::Trace{Operation::Deed::made, {}, to, {}, {}, {}}});
    }

    if (auto* folder = dynamic_cast<FolderCard*>(card.lock().get())) folder->refresh(std::string{to.name()});

    if (auto* tree = dynamic_cast<TreeCard*>(card.lock().get())) tree->reveal(to);

    co_return std::string{};
}

// A property asked of the Info card in the active pane (`what`): the name, the day of the last
// change or the rights given in its row set (a name taken, or one the disk refuses, goes back to
// the card, `InfoCard::refused`), an attribute turned on for every entry shown, or off when every
// one has it; or the properties picked (the one asked, without any) copied to the clipboard as
// text: a value alone, or several as "name: value" lines.
void FileActions::propertied(const PropertyAsked& what) {
    Pane* pane = workspace_.active();
    auto* info = pane != nullptr ? dynamic_cast<InfoCard*>(pane->card()) : nullptr;

    if (info == nullptr || info->entries().empty()) return;

    const std::vector<tal::fs::Entry> entries = info->entries();
    const tal::Port<tal::fs::Files> files = info->files();
    const std::weak_ptr<InfoCard> held = std::static_pointer_cast<InfoCard>(info->shared_from_this());

    if (what.what == PropertyAsked::What::copy) {
        std::vector<Property> chosen;

        for (const Property& one : info->properties())
            if (info->picked().contains(one.field) || (info->picked().empty() && one.field == what.field)) chosen.push_back(one);

        std::string text;

        for (const Property& one : chosen) text += (text.empty() ? "" : "\n") + (chosen.size() == 1 ? one.value : one.label + ": " + one.value);

        if (text.empty()) return;

        works_.run([](tal::Port<tal::Clipboard> board, std::string text_copied) -> tal::Task<void> {
            tal::Task<bool> copying = board->copy(std::move(text_copied));

            (void)co_await std::move(copying);
        }(clipboard_, std::move(text)));

        return;
    }

    switch (what.field) {
        case Field::name: {
            if (entries.size() != 1 || what.what != PropertyAsked::What::set) return;

            FolderCard* source = info->source();
            const std::weak_ptr<Card> seen = source != nullptr ? source->weak_from_this() : std::weak_ptr<Card>{};

            works_.run([](FileActions& actions, tal::Port<tal::fs::Files> port, std::weak_ptr<Card> card, tal::Path was, std::string name, std::weak_ptr<InfoCard> asked) -> tal::Task<void> {
                const tal::Path to = was.parent() / name;
                tal::Task<std::string> naming = actions.renaming(std::move(port), std::move(card), was, to);
                const std::string trouble = co_await std::move(naming);
                const std::shared_ptr<InfoCard> shown = asked.lock();

                if (shown == nullptr) co_return;

                if (!trouble.empty()) shown->refused(Field::name, name, trouble);
                else if (shown->source() == nullptr) shown->look(to);
            }(*this, files, seen, entries.front().where, what.text, held));

            return;
        }
        case Field::modified: {
            const std::optional<std::chrono::system_clock::time_point> when = stamped(what.text);

            if (what.what != PropertyAsked::What::set || !when) return;

            std::vector<std::pair<tal::Path, Alteration>> changes;

            for (const tal::fs::Entry& one : entries) changes.emplace_back(one.where, Alteration{std::nullopt, *when, std::nullopt});

            works_.run(altered(held, files, std::move(changes)));

            return;
        }
        case Field::rights: {
            unsigned given = 0;
            const auto [end, fault] = std::from_chars(what.text.data(), what.text.data() + what.text.size(), given, 8);

            if (what.what != PropertyAsked::What::set || fault != std::errc{} || end != what.text.data() + what.text.size() || given > 0777U) return;

            std::vector<std::pair<tal::Path, Alteration>> changes;

            for (const tal::fs::Entry& one : entries)
                changes.emplace_back(one.where, Alteration{std::nullopt, std::nullopt, static_cast<std::uint16_t>((one.rights.value_or(0) & ~0777U) | given)});

            works_.run(altered(held, files, std::move(changes)));

            return;
        }
        case Field::readonly:
        case Field::hidden:
        case Field::system: {
            if (what.what != PropertyAsked::What::toggle) return;

            const auto flag = [&what](tal::fs::Attributes& one) -> bool& { return what.field == Field::readonly ? one.readonly : what.field == Field::hidden ? one.hidden : one.system; };
            const bool every = std::all_of(entries.begin(), entries.end(), [&flag](tal::fs::Entry one) { return flag(one.attributes); });
            std::vector<std::pair<tal::Path, Alteration>> changes;

            for (const tal::fs::Entry& one : entries) {
                tal::fs::Attributes made = one.attributes;

                flag(made) = !every;
                changes.emplace_back(one.where, Alteration{made, std::nullopt, std::nullopt});
            }

            works_.run(altered(held, files, std::move(changes)));

            return;
        }
        case Field::taken:
        case Field::caption:
        case Field::keywords:
        case Field::rating:
        case Field::author:
        case Field::copyright:
        case Field::orientation: {
            const std::vector<std::optional<tal::meta::Description>>& described = info->described();
            std::vector<std::pair<tal::Path, Alteration>> changes;

            for (std::size_t at = 0; at < entries.size() && at < described.size(); ++at) {
                if (!described[at] || !described[at]->photo) continue;

                const std::optional<PhotoMeta> meta = photo_asked(what, *described[at]);

                if (meta) changes.emplace_back(entries[at].where, Alteration{std::nullopt, std::nullopt, std::nullopt, *meta});
            }

            if (!changes.empty()) works_.run(altered(held, files, std::move(changes)));

            return;
        }
        default: return;
    }
}

// Alt+P, in an Info card following a folder card or in that folder card: the properties picked in
// the Info that change (the last change, the attributes, the rights, the fields of a photo)
// carried from the entry under the cursor of the folder card onto the others marked there
// (`carrying`). With nothing picked, or nothing to take them, a window that says how it goes.
void FileActions::carried_over() {
    Pane* pane = workspace_.active();
    auto* info = pane != nullptr ? dynamic_cast<InfoCard*>(pane->card()) : nullptr;

    if (const FolderCard* card = folder_card(); info == nullptr && card != nullptr)
        for (Card* one : workspace_.cards())
            if (auto* following = dynamic_cast<InfoCard*>(one); following != nullptr && following->source() == card) info = following;

    FolderCard* source = info != nullptr ? info->source() : nullptr;
    const std::optional<tal::fs::Entry> from = source != nullptr ? source->current() : std::nullopt;
    std::vector<tal::fs::Entry> onto;

    if (source != nullptr && from)
        for (tal::fs::Entry& one : source->marked())
            if (!one.where.same(from->where)) onto.push_back(std::move(one));

    std::vector<Field> fields;

    if (info != nullptr && from) {
        for (const Field one : {Field::modified, Field::readonly, Field::hidden, Field::system, Field::rights})
            if (info->picked().contains(one) && (one != Field::rights || from->rights) && (one == Field::rights || one == Field::modified || !from->rights)) fields.push_back(one);

        for (const Field one : photo_fields)
            if (info->picked().contains(one)) fields.push_back(one);
    }

    if (fields.empty() || onto.empty()) {
        carried_none();

        return;
    }

    const std::size_t number = workspace_.pane_of(*source) != nullptr ? workspace_.pane_of(*source)->number() : 0;

    works_.run(carrying(std::static_pointer_cast<InfoCard>(info->shared_from_this()), info->files(), *from, std::move(onto), std::move(fields), number));
}

// The window that says how carrying goes, when there is nothing to carry or nothing to take it.
void FileActions::carried_none() {
    auto ok = std::make_shared<tal::Action>("OK");

    (void)shown(std::make_shared<tal::Message>(said::info::title(), said::forms::carry_none(), std::vector<std::shared_ptr<tal::Action>>{ok}));
}

// Carries `fields` of `from` onto the entries `onto`, marked in the pane numbered `pane`, after a
// window that says what goes where, Carry and Cancel; one change in the journal. The fields of a
// photo are read from `from` first and carried only when it is a photo: each as it holds it, one
// it lacks cleared on the others.
tal::Task<void> FileActions::carrying(std::weak_ptr<InfoCard> info, tal::Port<tal::fs::Files> files, tal::fs::Entry from, std::vector<tal::fs::Entry> onto, std::vector<Field> fields, std::size_t pane) {
    const auto photographic = [](Field one) { return std::find(photo_fields.begin(), photo_fields.end(), one) != photo_fields.end(); };
    std::optional<tal::meta::Description> model;

    if (std::any_of(fields.begin(), fields.end(), photographic)) {
        try {
            tal::Task<tal::meta::Description> reading = tal::meta::described(from.where, files);

            model = co_await std::move(reading);
        } catch (const tal::Trouble&) {
        }
    }

    if (!model || !model->photo) fields.erase(std::remove_if(fields.begin(), fields.end(), photographic), fields.end());

    if (fields.empty()) {
        carried_none();

        co_return;
    }

    const auto has = [&fields](Field one) { return std::find(fields.begin(), fields.end(), one) != fields.end(); };
    std::string text = said::forms::carry_said(onto.size(), std::to_string(onto.size()), std::to_string(pane)) + "\n";

    for (const Property& one : properties_of({from}, {model}, model ? 1 : 0))
        if (has(one.field)) text += "\n• " + one.label + ": " + one.value;

    std::optional<PhotoMeta> photo;

    if (model && model->photo) {
        PhotoMeta made;
        const auto text_of = [&](Field field, PhotoField which, std::optional<std::string>& into) {
            if (!has(field)) return;

            if (const std::optional<std::string> held = photo_text(*model, which)) into = *held;
            else made.cleared.push_back(which);
        };

        text_of(Field::taken, PhotoField::taken, made.set.taken);
        text_of(Field::caption, PhotoField::caption, made.set.description);
        text_of(Field::author, PhotoField::author, made.set.creator);
        text_of(Field::copyright, PhotoField::copyright, made.set.copyright);

        if (has(Field::keywords)) {
            if (std::vector<std::string> words = photo_keywords(*model); !words.empty()) made.set.keywords = std::move(words);
            else made.cleared.push_back(PhotoField::keywords);
        }

        if (has(Field::rating)) {
            if (const std::optional<std::int64_t> rating = photo_rating(*model)) made.set.rating = *rating;
            else made.cleared.push_back(PhotoField::rating);
        }

        if (has(Field::orientation)) made.set.orientation = model->photo->orientation;

        if (made.set != tal::meta::Edit{} || !made.cleared.empty()) photo = std::move(made);
    }

    auto carry = std::make_shared<tal::Action>(said::forms::carry());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    auto asking = std::make_shared<tal::Message>(said::forms::carry_title(shown_name(from.where)), text, std::vector<std::shared_ptr<tal::Action>>{carry, cancel});

    hooks_.add(carry->on<tal::Run>([this, info, files, from, onto, fields, photo](tal::Run&) {
        std::vector<std::pair<tal::Path, Alteration>> changes;
        const auto chosen = [&fields](Field one) { return std::find(fields.begin(), fields.end(), one) != fields.end(); };

        for (const tal::fs::Entry& one : onto) {
            Alteration made;
            tal::fs::Attributes attributes = one.attributes;

            if (chosen(Field::modified)) made.modified = from.modified;

            if (chosen(Field::rights)) made.rights = from.rights;

            if (chosen(Field::readonly)) attributes.readonly = from.attributes.readonly;

            if (chosen(Field::hidden)) attributes.hidden = from.attributes.hidden;

            if (chosen(Field::system)) attributes.system = from.attributes.system;

            if (chosen(Field::readonly) || chosen(Field::hidden) || chosen(Field::system)) made.attributes = attributes;

            made.photo = photo;
            changes.emplace_back(one.where, made);
        }

        works_.run(altered(info, files, std::move(changes)));
    }));

    (void)shown(asking);
}

// Changes the properties of every entry of `changes` through `files` as its alteration says (the
// fields of a photo written into it first, and left out for an entry that is no photo), the ones it
// had noted first (for a photo also its last change, which writing moves), so that the change goes
// to the journal and can be undone; an entry left with nothing to change is passed over, one that
// cannot be changed is said afterwards, the rest still changed. The Info card `info`, while it
// lives, looks its entries up again.
tal::Task<void> FileActions::altered(std::weak_ptr<InfoCard> info, tal::Port<tal::fs::Files> files, std::vector<std::pair<tal::Path, Alteration>> changes) {
    std::vector<Operation::Trace> traces;
    std::vector<std::string> troubles;

    for (auto& [where, after] : changes) {
        try {
            tal::Task<tal::fs::Entry> looking = files->look(where);
            const tal::fs::Entry before = co_await std::move(looking);
            Alteration was;
            std::optional<tal::meta::Description> held;

            if (after.photo) {
                tal::Task<tal::meta::Description> reading = tal::meta::described(where, files);

                held = co_await std::move(reading);

                if (!held->photo) after.photo.reset();
            }

            if (!after.photo && !changes_entry(after)) continue;

            if (after.attributes) was.attributes = before.attributes;

            if (after.modified) was.modified = before.modified;

            if (after.rights) was.rights = before.rights;

            if (after.photo) {
                tal::Task<void> writing = photo_written(where, *after.photo, files);

                was.photo = photo_before(*held, *after.photo);
                was.modified = before.modified;
                co_await std::move(writing);
            }

            if (changes_entry(after)) {
                tal::Task<void> changing = files->change(where, changing_of(after));

                co_await std::move(changing);
            }

            traces.push_back(Operation::Trace{Operation::Deed::altered, where, {}, {}, was, after});
        } catch (const tal::Trouble& why) {
            troubles.push_back(said::forms::alter_failed(shown_name(where), why.what()));
        }
    }

    if (!traces.empty()) journal_->noted(Journal::Act::alter, std::move(traces));

    if (const std::shared_ptr<InfoCard> card = info.lock()) card->relook();

    if (troubles.empty()) co_return;

    std::string text;

    for (const std::string& one : troubles) text += (text.empty() ? "" : "\n") + one;

    auto ok = std::make_shared<tal::Action>("OK");

    (void)shown(std::make_shared<tal::Message>(said::info::title(), text, std::vector<std::shared_ptr<tal::Action>>{ok}));
}

// Alt+Z: the card of the journal of changes, shown in its pane, which becomes active; a new card in
// the active pane when there is none.
void FileActions::journaled() {
    for (Card* one : workspace_.cards())
        if (dynamic_cast<JournalCard*>(one) != nullptr) {
            workspace_.pick(*one);

            return;
        }

    if (Pane* pane = workspace_.active()) (void)workspace_.add(std::make_shared<JournalCard>(journal_), *pane);
}

// Alt+J: the card of the queue, shown in its pane, which becomes active; a new card in the active
// pane when there is none.
void FileActions::queued() {
    for (Card* one : workspace_.cards())
        if (dynamic_cast<QueueCard*>(one) != nullptr) {
            workspace_.pick(*one);

            return;
        }

    if (Pane* pane = workspace_.active()) (void)workspace_.add(std::make_shared<QueueCard>(operations_), *pane);
}

// Shows the question of `one`, or else of the first operation that asks and was not waved away,
// unless a question is shown already. A question closed unanswered is waved away until it is asked
// anew or recalled from the view of the queue.
void FileActions::asked(std::shared_ptr<Operation> one) {
    if (asking_.lock() != nullptr) return;

    if (const std::shared_ptr<Operation> waived = waived_.lock(); waived != nullptr && waived->stage() != Stage::asking) waived_.reset();

    if (one == nullptr)
        for (const std::shared_ptr<Operation>& other : operations_->all())
            if (other->stage() == Stage::asking && other != waived_.lock()) {
                one = other;

                break;
            }

    if (one == nullptr || one->stage() != Stage::asking || !one->question()) return;

    auto form = std::make_shared<QuestionForm>(one);
    const std::weak_ptr<Operation> asked_of = one;

    asking_ = form;
    hooks_.add(form->on<tal::Closed>([this, asked_of](tal::Closed&) {
        const std::shared_ptr<Operation> still = asked_of.lock();

        asking_.reset();

        if (still != nullptr && still->stage() == Stage::asking) waived_ = still;

        asked();
    }));

    if (shown(form)) form->focused();
}

// The summary at the foot of the screen (in the class "summary"): how many operations are under
// way and how far the first is; while none is, what twa gave the clipboard, plain, or nothing.
void FileActions::summed() {
    std::size_t many = 0;
    const Operation* first = nullptr;

    for (const std::shared_ptr<Operation>& one : operations_->all())
        if (!one->finished()) {
            ++many;

            if (first == nullptr) first = one.get();
        }

    if (first != nullptr) {
        summary_.add_class("summary");
        summary_.text = said::forms::summary(std::to_string(many), twa::progressed(*first).empty() ? twa::staged(first->stage()) : twa::progressed(*first)) + " · " + twa::described(*first);

        return;
    }

    summary_.drop_class("summary");

    if (!handed_) {
        summary_.text = std::string{};

        return;
    }

    const std::size_t held = handed_->paths.size();
    const std::string items = said::clipboard::items(held, std::to_string(held));

    summary_.text = handed_->how == tal::Handing::cut ? said::clipboard::cut(items) : said::clipboard::copied(items);
}

// What twa gave the clipboard, shown: the paths cut in the rows of every folder card, and the foot
// of the screen.
void FileActions::clipped() {
    const std::vector<tal::Path> cut = handed_ && handed_->how == tal::Handing::cut ? handed_->paths : std::vector<tal::Path>{};

    for (Card* one : workspace_.cards())
        if (auto* folder = dynamic_cast<FolderCard*>(one)) folder->cut(cut);

    summed();
}

// Copy or Cut (`how`) for the entries chosen: their paths go to the clipboard, and twa remembers
// what it gave (`clipped` shows it).
void FileActions::handed(tal::Handing how) {
    const std::vector<tal::fs::Entry> entries = chosen();

    if (entries.empty()) return;

    tal::Handed given;

    given.how = how;

    for (const tal::fs::Entry& one : entries) given.paths.push_back(one.where);

    handed_ = given;
    clipped();
    works_.run([](tal::Port<tal::Clipboard> board, tal::Handed what) -> tal::Task<void> {
        tal::Task<bool> giving = board->give(std::move(what));

        (void)co_await std::move(giving);
    }(clipboard_, std::move(given)));
}

// Paste: what the clipboard holds goes into the folder of the active folder card, or of the row
// under the cursor of a tree (`pasting`); nothing in this computer.
void FileActions::pasted() {
    if (const TreeCard* tree = tree_card()) {
        if (const std::optional<tal::Path> into = tree->place()) works_.run(pasting(tree->files(), *into));

        return;
    }

    FolderCard* card = folder_card();

    if (card == nullptr || card->computer()) return;

    works_.run(pasting(card->files(), card->folder()));
}

// What the clipboard holds, put into `to` through `files`: copied, or moved when it was cut, all
// but what lies in `to` already; a path that is gone goes as it is, and the operation meets the
// trouble. What twa gave before is forgotten once the clipboard holds something else, and a cut,
// once pasted, leaves the clipboard empty, as in Explorer.
tal::Task<void> FileActions::pasting(tal::Port<tal::fs::Files> files, tal::Path to) {
    tal::Task<std::optional<tal::Handed>> taking = clipboard_->taken();
    const std::optional<tal::Handed> held = co_await std::move(taking);

    if (handed_ && held != handed_) {
        handed_.reset();
        clipped();
    }

    if (!held) co_return;

    const bool cut = held->how == tal::Handing::cut;
    std::vector<tal::fs::Entry> entries;

    for (const tal::Path& one : held->paths) {
        if (cut && one.parent().same(to)) continue;

        tal::fs::Entry entry;

        entry.where = one;

        try {
            tal::Task<tal::fs::Entry> looking = files->look(one);

            entry = co_await std::move(looking);
        } catch (const tal::Trouble&) {
        }

        entries.push_back(std::move(entry));
    }

    if (entries.empty()) co_return;

    arriving(cut ? Operation::Kind::move : Operation::Kind::copy, files, std::move(entries), to);

    if (!cut) co_return;

    handed_.reset();
    clipped();

    tal::Task<bool> emptying = clipboard_->give(tal::Handed{});

    (void)co_await std::move(emptying);
}

// The question of `one`, recalled from the view of the queue: asked again, though it was waved
// away.
void FileActions::recalled(std::shared_ptr<Operation> one) {
    waived_.reset();
    asked(std::move(one));
}

// The copy or move (`kind`) of `entries` through `files` into `to`, which the screen puts in the
// queue, compared with a library they come into (`ArrivalAsked`).
void FileActions::arriving(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to) {
    ArrivalAsked arrival{kind, std::move(files), std::move(entries), std::move(to)};

    told(arrival);
}

}
