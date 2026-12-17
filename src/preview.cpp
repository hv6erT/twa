#include "preview.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/image.hpp"
#include "tal/meta.hpp"
#include "tal/pages.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "documents.hpp"
#include "info.hpp"
#include "said.hpp"
#include "sheet.hpp"

namespace twa {

namespace {

// The largest image a preview reads whole.
constexpr std::uint64_t largest = std::uint64_t{64} << 20;

// How much of a file is looked at to tell text from other bytes.
constexpr std::size_t head = 4096;

// Whether `one` is a folder or a link to one.
bool foldered(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// Whether the name `name` says an image twa shows (PNG, JPEG, GIF).
bool pictured(std::string_view name) {
    const std::string lower = tal::text::lowered(tal::Path{name}.extension());

    return lower == "png" || lower == "jpg" || lower == "jpeg" || lower == "gif";
}

// Whether the name `name` says a song or a film, whose cover and description a preview shows.
bool played(std::string_view name) {
    static constexpr std::array<std::string_view, 17> known{"mp3", "flac", "ogg", "oga", "opus", "m4a", "wav", "aac", "wma", "mkv", "mp4", "m4v", "avi", "mov", "webm", "wmv", "mpg"};
    const std::string lower = tal::text::lowered(tal::Path{name}.extension());

    return std::find(known.begin(), known.end(), lower) != known.end();
}

// The name of `one` to show: its own, or the whole path of a root.
std::string named(const tal::fs::Entry& one) { return one.where.name().empty() ? one.where.text() : std::string{one.where.name()}; }

// An entry of `record`'s "path", for a view to look up, or none.
std::optional<tal::Path> path_of(const tal::json::Value& record) {
    if (record.kind() != tal::json::Kind::object) return std::nullopt;

    const tal::json::Value* path = record.find("path");

    if (path == nullptr || path->kind() != tal::json::Kind::string || path->string().empty()) return std::nullopt;

    return tal::Path::restored(path->string());
}

}

// A card previewing `entry`, read through `files`, alone or following a folder card: its views
// show a text through a pager that reads the file in pieces, an image (PNG, JPEG, GIF) up to 64
// MiB, a PDF by its pages drawn by tal's renderer, or their text where it draws none
// (`DocumentView`), a song or a film by its cover and what it is (`MediaView`), and for the rest a
// note of why there is nothing to show (no entry, a folder, an empty file, other bytes than text,
// an image too large, a file that cannot be read). The card tells `Moved` when it shows another
// entry.
PreviewCard::PreviewCard(tal::Port<tal::fs::Files> files, std::optional<tal::fs::Entry> entry)
    : files_(std::move(files)), renderer_(tal::docs::Renderer::builtin()), entry_(std::move(entry)) {}

// Draws documents through `given` from now on, which the views take when they next read.
void PreviewCard::set_renderer(std::shared_ptr<tal::docs::Renderer> given) { renderer_ = std::move(given); }

// Stops the look-up before the rest goes.
PreviewCard::~PreviewCard() { looks_.cancel(); }

// A preview out of its record in a layout: its id, the card it follows, and the file it showed,
// looked up again.
std::shared_ptr<PreviewCard> PreviewCard::restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record) {
    auto made = std::make_shared<PreviewCard>(std::move(files));

    made->take_id(record);
    made->take_followed(record);

    if (const std::optional<tal::Path> path = path_of(record)) made->looks_.run(made->look_up(*path));

    return made;
}

// "Preview" with the arrow to the pane followed; while nothing is followed, the name of the file.
std::string PreviewCard::title() const {
    if (!source_id().empty() || !entry_) return arrowed(said::preview::title());

    return named(*entry_);
}

// The preview as the layout keeps it: its kind and id, the file and the card followed.
tal::json::Value PreviewCard::saved() const {
    tal::json::Value made = recorded();

    if (entry_) made.put("path", std::string{entry_->where.stored()});

    put_followed(made);

    return made;
}

// A view of the card for a pane.
std::shared_ptr<View> PreviewCard::viewed() { return std::make_shared<PreviewView>(std::static_pointer_cast<PreviewCard>(shared_from_this())); }

// Shows `entry`: the title follows, and the views read it.
void PreviewCard::show(std::optional<tal::fs::Entry> entry) {
    entry_ = std::move(entry);
    tell_retitled();

    Moved made;

    tell(made);
}

// Shows the entry at `where`, looked up first; nothing, when it is not there.
tal::Task<void> PreviewCard::look_up(tal::Path where) {
    std::optional<tal::fs::Entry> found;

    try {
        tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(where);

        found = co_await std::move(looking);
    } catch (const tal::Trouble&) {
    }

    if (!source_id().empty() && source() != nullptr) co_return;

    show(std::move(found));
}

// A view of a preview card, in the class "preview-view": what the card shows, read anew whenever it
// shows another entry.
PreviewView::PreviewView(std::shared_ptr<PreviewCard> card) : View(card) {
    add_class("preview-view");
    body_ = &children().add<tal::Column>();
    body_->set_share(tal::Share{1, 0});
    hooks_.add(card->on<Moved>([this](Moved&) { show_again(); }));
    show_again();
}

// Stops the read before the rest goes.
PreviewView::~PreviewView() { loads_.cancel(); }

// The card shown.
PreviewCard& PreviewView::preview() const { return static_cast<PreviewCard&>(card()); }

// The focus goes to what shows the file, when it takes it.
void PreviewView::focus_in() {
    if (body_->children().empty()) return;

    tal::Node& first = *body_->children().begin();

    if (auto* document = dynamic_cast<DocumentView*>(&first)) document->focus_in();
    else first.focus();
}

// Shows the card's entry, giving up what was being read for the one before.
void PreviewView::show_again() {
    const std::optional<tal::fs::Entry>& entry = preview().entry();

    ++generation_;
    loads_.cancel();

    if (!entry) {
        show_note(Showing::nothing, said::preview::nothing());

        return;
    }

    if (foldered(*entry)) {
        show_note(Showing::folder, said::preview::folder(named(*entry)));

        return;
    }

    if (entry->size == 0) {
        show_note(Showing::empty, said::preview::empty(named(*entry)));

        return;
    }

    loads_.run(load(*entry, generation_));
}

// Reads `entry` and shows it, unless another entry came meanwhile (`generation`).
tal::Task<void> PreviewView::load(tal::fs::Entry entry, std::uint64_t generation) {
    const tal::Path where = entry.where;
    const tal::Port<tal::fs::Files> files = preview().files();
    std::string failed;

    if (pictured(where.name())) {
        if (entry.size > largest) {
            show_note(Showing::large, said::preview::large(named(entry), tal::text::size(entry.size)));

            co_return;
        }

        tal::Bytes bytes;

        try {
            tal::Task<std::optional<tal::Bytes>> reading = files->read(where);
            std::optional<tal::Bytes> got = co_await std::move(reading);

            if (got) bytes = std::move(*got);
            else failed = said::preview::gone();
        } catch (const tal::Trouble& one) {
            failed = one.what();
        }

        if (generation != generation_) co_return;

        if (!failed.empty()) {
            show_note(Showing::trouble, said::preview::unreadable(named(entry), failed));

            co_return;
        }

        body_->children().clear();

        tal::Image& image = body_->children().add<tal::Image>();

        image.set_share(tal::Share{1, 0});
        image.hold(std::move(bytes));
        showing_ = Showing::image;

        co_return;
    }

    tal::fs::File file;
    tal::Bytes start;

    try {
        tal::Task<tal::fs::File> opening = files->open(where);

        file = co_await std::move(opening);

        tal::Task<tal::Bytes> reading = file.read(0, head);

        start = co_await std::move(reading);
    } catch (const tal::Trouble& one) {
        failed = one.what();
    }

    if (generation != generation_) co_return;

    if (!failed.empty()) {
        show_note(Showing::trouble, said::preview::unreadable(named(entry), failed));

        co_return;
    }

    const std::shared_ptr<tal::docs::Renderer> renderer = preview().renderer();

    if (renderer != nullptr && renderer->takes(start)) {
        body_->children().clear();

        auto& shown = body_->children().add<DocumentView>(std::make_shared<FileReader>(std::move(file), entry.size), renderer);

        shown.set_share(tal::Share{1, 0});
        showing_ = Showing::document;

        co_return;
    }

    if (played(where.name())) {
        const auto reader = std::make_shared<FileReader>(file, entry.size);
        std::optional<tal::meta::Description> described;

        try {
            tal::Task<tal::meta::Description> reading = tal::meta::described(*reader);

            described = co_await std::move(reading);
        } catch (const tal::Trouble&) {
        }

        if (generation != generation_) co_return;

        std::vector<std::string> lines;

        if (described)
            for (const SheetSection& section : sheet_of(SheetSource{entry, &*described, nullptr, {}, {}}).sections)
                for (const SheetGroup& group : section.groups)
                    for (const SheetRow& one : group.rows)
                        if (section.id != "file" && section.id != "mediainfo" && !one.value.empty()) lines.push_back(one.label + ": " + one.value);

        if (!lines.empty()) {
            body_->children().clear();

            auto& shown = body_->children().add<MediaView>(reader, std::move(lines));

            shown.set_share(tal::Share{1, 0});
            showing_ = Showing::media;

            co_return;
        }
    }

    if (std::find(start.begin(), start.end(), std::byte{0}) != start.end()) {
        show_note(Showing::binary, said::preview::binary(named(entry), tal::text::size(entry.size)));

        co_return;
    }

    body_->children().clear();

    tal::Pager& pager = body_->children().add<tal::Pager>(std::move(file), std::move(start));

    pager.set_share(tal::Share{1, 0});
    showing_ = Showing::text;
}

// A note in place of the file, `said`, of the kind `what`.
void PreviewView::show_note(Showing what, std::string said) {
    body_->children().clear();

    tal::Label& note = body_->children().add<tal::Label>(std::move(said));

    note.wrap = true;
    note.add_class("note");
    showing_ = what;
}

}
