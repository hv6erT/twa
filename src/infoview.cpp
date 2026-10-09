#include "twa/infoview.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <exception>
#include <string>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/share.hpp"
#include "talcite/view.hpp"
#include "twa/lang.hpp"
#include "twa/sizes.hpp"
#include "cells.hpp"
#include "promises.hpp"
#include "sheets.hpp"

namespace twa::ui {

namespace {

using Lines = std::vector<std::pair<std::string, std::string>>;

// Czas pełny, w strefie komputera: w Info liczy się dokładność, nie miejsce w kolumnie.
std::string dated(std::chrono::sys_seconds when) {
    if (when == std::chrono::sys_seconds{}) return {};

    const std::time_t at = static_cast<std::time_t>(cells::localized(when).time_since_epoch().count());

    std::tm told{};

#ifdef _WIN32
    if (gmtime_s(&told, &at) != 0) return {};
#else
    if (gmtime_r(&at, &told) == nullptr) return {};
#endif

    char made[32] = {};

    if (std::strftime(made, sizeof made, "%Y-%m-%d %H:%M:%S", &told) == 0) return {};

    return made;
}

// Prawa jak w `ls -l` i ósemkowo, jak w Info MC.
std::string righted(std::filesystem::perms rights) {
    using std::filesystem::perms;

    if (rights == perms::unknown) return {};

    const unsigned bits = static_cast<unsigned>(rights) & 07777u;

    constexpr const char* letters = "rwxrwxrwx";

    std::string made;

    for (int at = 0; at < 9; ++at) made += (bits & (0400u >> at)) != 0 ? letters[at] : '-';

    char octal[8] = {};

    (void)std::snprintf(octal, sizeof octal, "%04o", bits);

    return made + " (" + octal + ")";
}

std::string spaced(const talcite::fs::Space& space) {
    if (space.total == 0) return {};

    const std::uintmax_t percent = space.free / (space.total / 100 == 0 ? 1 : space.total / 100);

    return filled(Lang::instance().get("info", "space"),
                  {spoken(space.free), spoken(space.total), std::to_string(std::min<std::uintmax_t>(percent, 100))});
}

// Rozmiar dokładnie, w bajtach z odstępami tysięcy, a obok zapisem z U5 — chyba że to to samo.
std::string weighed(std::uintmax_t much) {
    const std::string exact = cells::grouped(much) + " B";
    const std::string brief = spoken(much);

    return brief == exact || brief == std::to_string(much) + " B" ? exact : exact + " (" + brief + ")";
}

// Etykiety wyrównane do najszerszej, jak na stronie karty; pusta wartość nie daje wiersza.
std::string laid(const std::vector<Lines>& sections) {
    int widest = 0;

    for (const Lines& lines : sections)
        for (const auto& [label, value] : lines)
            if (!value.empty()) widest = std::max(widest, talcite::measured(label).wide);

    std::string made;

    for (const Lines& lines : sections) {
        std::string part;

        for (const auto& [label, value] : lines) {
            if (value.empty()) continue;

            std::string padded = label;

            padded.append(static_cast<std::size_t>(std::max(0, widest - talcite::measured(label).wide)), ' ');

            part += padded + "  " + value + "\n";
        }

        if (part.empty()) continue;

        if (!made.empty()) made += "\n";

        made += part;
    }

    return made;
}

}

// **Info (U6), jak `Info` w MC** — w miejscu drugiego panelu mówi o tym, co jest pod wskazaniem
// czynnego: plik (nazwa, rozmiar dokładnie i zapisem z U5, czasy, prawa, właściciel, dowiązanie),
// nośnik (wolne i całość, system plików), udział (serwer i nazwa), a dla pozycji półki — to, co
// o niej wie panel: wiersz stanu z soczewką i skład. Część od razu, z wpisu; nośnik i nazwy
// właściciela z puli, dopisywane, gdy dojdą — tak jak MC dopisuje je po `stat`.
InfoView::InfoView()
    : Frame(Lang::instance().get("info", "title")), viewer_(std::make_shared<talcite::ui::Viewer>()) {
    role("twa.panel");
    viewer_->role("twa.viewer");

    children().add(viewer_);
}

InfoView::~InfoView() {
    dropped(volumed_);
    dropped(owned_);
    dropped(grouped_);
}

void InfoView::look(const Pointed& what) {
    const std::filesystem::path was = pointed_.entry ? pointed_.entry->where
                                      : pointed_.place ? pointed_.place->where
                                                       : std::filesystem::path{};

    pointed_ = what;

    const std::filesystem::path now = what.entry ? what.entry->where : what.place ? what.place->where : std::filesystem::path{};

    // Nośnik i właściciel liczą się od nowa tylko przy innym wpisie: panel mówi `PointedEvent`
    // także przy soczewce i ważeniu, a wtedy wystarczy przepisać tekst.
    if (now != was || now.empty()) {
        dropped(volumed_);
        dropped(owned_);
        dropped(grouped_);

        volume_.reset();
        owner_.clear();
        group_.clear();

        if (!now.empty() && !what.upward) {
            volumed_.emplace(talcite::fs::mounted(now)
                                 .then([](std::filesystem::path root) { return talcite::fs::volume(root); })
                                 .here()
                                 .then([this](talcite::fs::Volume got) {
                                     volume_ = std::move(got);

                                     told();
                                 })
                                 .fail([](const std::exception&) {}));
            volumed_->start();

            if (what.entry && what.entry->owner) {
                owned_.emplace(talcite::fs::owner(*what.entry->owner)
                                   .here()
                                   .then([this](std::string got) {
                                       owner_ = std::move(got);

                                       told();
                                   })
                                   .fail([](const std::exception&) {}));
                owned_->start();
            }

            if (what.entry && what.entry->group) {
                grouped_.emplace(talcite::fs::group(*what.entry->group)
                                     .here()
                                     .then([this](std::string got) {
                                         group_ = std::move(got);

                                         told();
                                     })
                                     .fail([](const std::exception&) {}));
                grouped_->start();
            }
        }
    }

    told();
}

void InfoView::told() {
    const Lang& said = Lang::instance();

    std::vector<Lines> sections;

    std::filesystem::path where;

    if (pointed_.entry && !pointed_.upward) {
        const talcite::fs::Entry& one = *pointed_.entry;

        where = one.where;

        Lines lines;

        lines.emplace_back(said.get("info", "file"), talcite::fs::to_string(one.where.filename()));

        if (one.kind == talcite::fs::Kind::file) lines.emplace_back(said.get("info", "size"), weighed(one.size));
        else if (pointed_.item && pointed_.item->size) lines.emplace_back(said.get("info", "size"), weighed(*pointed_.item->size));

        lines.emplace_back(said.get("info", "modified"), dated(one.modified));
        lines.emplace_back(said.get("info", "accessed"), dated(one.accessed));
        lines.emplace_back(said.get("info", "rights"), righted(one.rights));

        std::string owner = owner_.empty() && one.owner ? std::to_string(*one.owner) : owner_;
        const std::string group = group_.empty() && one.group ? std::to_string(*one.group) : group_;

        if (!group.empty()) owner += (owner.empty() ? "" : " / ") + group;

        lines.emplace_back(said.get("info", "owner"), owner);
        lines.emplace_back(said.get("info", "links"), one.links > 1 ? std::to_string(one.links) : std::string{});

        if (one.target) lines.emplace_back(said.get("info", "target"), talcite::fs::to_string(*one.target));

        sections.push_back(std::move(lines));
    } else if (pointed_.place) {
        where = pointed_.place->where;

        sections.push_back(Lines{{said.get("info", "file"), talcite::fs::to_string(where)}});
    }

    if (pointed_.item) {
        Lines lines;

        lines.emplace_back(said.get("info", "item"), pointed_.state);
        lines.emplace_back(said.get("info", "made"), composition(*pointed_.item));

        sections.push_back(std::move(lines));
    }

    if (!where.empty()) {
        Lines lines;

        if (const auto share = talcite::fs::shared(where))
            lines.emplace_back(said.get("info", "share"), talcite::fs::written(talcite::fs::Share{share->server, share->name, {}, {}}));

        if (volume_) {
            std::string named = talcite::fs::to_string(volume_->where);

            if (!volume_->label.empty()) named += " (" + volume_->label + ")";

            lines.emplace_back(said.get("info", "volume"), named);
            lines.emplace_back(said.get("info", "format"), volume_->format);
            lines.emplace_back(said.get("info", "free"), spaced(volume_->space));
        }

        sections.push_back(std::move(lines));
    }

    std::string text = laid(sections);

    if (text == text_) return;

    text_ = std::move(text);

    viewer_->hold(talcite::bytes(text_));
}

void InfoView::enter() {
    if (root() != nullptr) viewer_->focus();
}

}
